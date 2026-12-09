#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "odr-platform.h"
#include "odr-render.h"
#include "odr-remote.h"

static volatile sig_atomic_t interrupted;
static void stop(int number) { (void)number; interrupted = 1; }

/* Hand a TV setup choice to odr-wifi exactly like the web API does. */
static bool wifi_request(const char *action, const char *ssid, const char *psk)
{
	static const char next[] = "/run/odr/wifi-request.next", final[] = "/run/odr/wifi-request";
	int fd = open(next, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return false;
	FILE *file = fdopen(fd, "w");
	if (!file) { close(fd); unlink(next); return false; }
	bool ok = fprintf(file, "%s\n%s\n%s\n", action, ssid, psk) > 0;
	if (fclose(file) || !ok) { unlink(next); return false; }
	return rename(next, final) == 0;
}

/* The web interface can send one button at a time. The TV stays the owner of
 * its own focus and confirmation; a remote click is never a bulk action. */
static int remote_request(void)
{
	char request[24];
	int fd = open("/run/odr/remote-request", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t length = read(fd, request, sizeof(request) - 1);
	close(fd);
	unlink("/run/odr/remote-request");
	if (length <= 0) return -1;
	request[length] = 0;
	request[strcspn(request, "\r\n")] = 0;
	if (!strcmp(request, "up")) return ODR_UP;
	if (!strcmp(request, "down")) return ODR_DOWN;
	if (!strcmp(request, "left")) return ODR_LEFT;
	if (!strcmp(request, "right")) return ODR_RIGHT;
	if (!strcmp(request, "ok")) return ODR_OK;
	if (!strcmp(request, "back")) return ODR_BACK;
	if (!strcmp(request, "info")) return ODR_INFO;
	return -1;
}

static bool enigma_running(void)
{
	DIR *dir = opendir("/proc");
	if (!dir) return true;
	struct dirent *entry;
	bool found = false;
	while ((entry = readdir(dir))) {
		if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
		char path[300], name[64];
		snprintf(path, sizeof(path), "/proc/%s/comm", entry->d_name);
		FILE *file = fopen(path, "r");
		if (!file) continue;
		if (fgets(name, sizeof(name), file) && !strcmp(name, "enigma2\n")) found = true;
		fclose(file);
		if (found) break;
	}
	closedir(dir);
	return found;
}

static int transfer(int fd, unsigned char *data, size_t size, off_t offset, bool writing)
{
	size_t done = 0;
	while (done < size) {
		ssize_t count = writing ? pwrite(fd, data + done, size - done, offset + (off_t)done) : pread(fd, data + done, size - done, offset + (off_t)done);
		if (count < 0 && errno == EINTR) continue;
		if (count <= 0) return -1;
		done += (size_t)count;
	}
	return 0;
}

static bool channel(struct fb_bitfield field, unsigned int bits)
{
	return field.length <= 8 && field.offset <= bits && field.length <= bits - field.offset && !field.msb_right;
}

int odr_fb_open(struct odr_fb *fb)
{
	memset(fb, 0, sizeof(*fb)); fb->fd = fb->tty = -1; fb->tty_mode = -1;
	if (enigma_running()) { fprintf(stderr, "Enigma2 is running. Stop it explicitly before the HDMI test; no takeover performed.\n"); return -1; }
	fb->fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (fb->fd < 0 || ioctl(fb->fd, FBIOGET_VSCREENINFO, &fb->var) || ioctl(fb->fd, FBIOGET_FSCREENINFO, &fb->fix)) goto fail;
	const struct fb_var_screeninfo *v = &fb->var;
	if (fb->fix.type != FB_TYPE_PACKED_PIXELS || fb->fix.visual != FB_VISUAL_TRUECOLOR || (v->bits_per_pixel != 16 && v->bits_per_pixel != 32) ||
	    v->xres < 640 || v->yres < 360 || v->xres > 3840 || v->yres > 2160 || v->nonstd ||
	    !channel(v->red, v->bits_per_pixel) || !channel(v->green, v->bits_per_pixel) || !channel(v->blue, v->bits_per_pixel) || !channel(v->transp, v->bits_per_pixel) ||
	    !v->red.length || !v->green.length || !v->blue.length ||
	    (unsigned long long)(v->xoffset + (unsigned long long)v->xres) * (v->bits_per_pixel / 8) > fb->fix.line_length ||
	    (unsigned long long)(v->yoffset + (unsigned long long)v->yres) * fb->fix.line_length > fb->fix.smem_len) {
		fprintf(stderr, "Unsupported framebuffer geometry/format\n"); goto fail;
	}
	fb->size = (size_t)fb->fix.line_length * v->yres;
	fb->saved = malloc(fb->size); fb->frame = calloc(1, fb->size);
	if (!fb->saved || !fb->frame || transfer(fb->fd, fb->saved, fb->size, (off_t)v->yoffset * fb->fix.line_length, false)) goto fail;
	fb->saved_valid = true;
	fb->tty = open("/dev/tty0", O_RDWR | O_CLOEXEC);
	if (fb->tty >= 0) {
		if (ioctl(fb->tty, KDGETMODE, &fb->tty_mode)) goto fail;
		if (ioctl(fb->tty, KDSETMODE, KD_GRAPHICS)) goto fail;
	}
	return 0;
fail:
	perror("ODR framebuffer"); odr_fb_close(fb); return -1;
}

static uint32_t component(unsigned int value, struct fb_bitfield field)
{
	if (!field.length) return 0;
	return ((value * ((1U << field.length) - 1) + 127) / 255) << field.offset;
}

int odr_fb_present(struct odr_fb *fb, const uint32_t *canvas)
{
	struct fb_var_screeninfo now;
	if (ioctl(fb->fd, FBIOGET_VSCREENINFO, &now) || memcmp(&now, &fb->var, sizeof(now))) { fprintf(stderr, "Framebuffer mode changed; ending test\n"); return -1; }
	unsigned int width = fb->var.xres, height = fb->var.yres;
	unsigned int draw_width = width, draw_height = width * ODR_HEIGHT / ODR_WIDTH;
	if (draw_height > height) { draw_height = height; draw_width = height * ODR_WIDTH / ODR_HEIGHT; }
	unsigned int left = (width - draw_width) / 2, top = (height - draw_height) / 2;
	unsigned int bytes = fb->var.bits_per_pixel / 8;
	for (unsigned int y = 0; y < height; y++) for (unsigned int x = 0; x < width; x++) {
		uint32_t color = 0;
		if (x >= left && x < left + draw_width && y >= top && y < top + draw_height) color = canvas[((y - top) * ODR_HEIGHT / draw_height) * ODR_WIDTH + (x - left) * ODR_WIDTH / draw_width];
		uint32_t encoded = component((color >> 16) & 255, fb->var.red) | component((color >> 8) & 255, fb->var.green) | component(color & 255, fb->var.blue) | component(255, fb->var.transp);
		size_t offset = (size_t)y * fb->fix.line_length + (x + fb->var.xoffset) * bytes;
		memcpy(fb->frame + offset, &encoded, bytes);
	}
	return transfer(fb->fd, fb->frame, fb->size, (off_t)fb->var.yoffset * fb->fix.line_length, true);
}

void odr_fb_close(struct odr_fb *fb)
{
	if (fb->fd >= 0 && fb->saved && fb->saved_valid) {
		struct fb_var_screeninfo now;
		/* Do not restore old bytes over another application's new video mode. */
		if (!ioctl(fb->fd, FBIOGET_VSCREENINFO, &now) && !memcmp(&now, &fb->var, sizeof(now)))
			if (transfer(fb->fd, fb->saved, fb->size, (off_t)fb->var.yoffset * fb->fix.line_length, true)) perror("Restore framebuffer");
	}
	if (fb->tty >= 0) { if (fb->tty_mode >= 0 && ioctl(fb->tty, KDSETMODE, fb->tty_mode)) perror("Restore tty mode"); close(fb->tty); }
	if (fb->fd >= 0) close(fb->fd);
	free(fb->saved); free(fb->frame); fb->saved = fb->frame = NULL; fb->fd = fb->tty = -1;
}

static int translate(unsigned int code)
{
	switch (code) {
	case KEY_UP: return ODR_UP;
	case KEY_DOWN: return ODR_DOWN;
	case KEY_LEFT: return ODR_LEFT;
	case KEY_RIGHT: return ODR_RIGHT;
	case KEY_OK: case KEY_ENTER: return ODR_OK;
	case KEY_BACK: case KEY_BACKSPACE: return ODR_BACK;
	case KEY_EXIT: case KEY_ESC: case KEY_RED: return ODR_EXIT;
	case KEY_INFO: case KEY_HELP: case KEY_BLUE: return ODR_INFO;
	case KEY_0: case KEY_NUMERIC_0: return ODR_DIGIT_0;
	default:
		if (code >= KEY_1 && code <= KEY_9) return ODR_DIGIT_1 + (int)(code - KEY_1);
		if (code >= KEY_NUMERIC_1 && code <= KEY_NUMERIC_9) return ODR_DIGIT_1 + (int)(code - KEY_NUMERIC_1);
		return -1;
	}
}

static int input_open(const char *path, char *name, size_t size)
{
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	unsigned char keys[(KEY_MAX + 8) / 8] = {0};
	if (fd < 0) return -1;
	if (ioctl(fd, EVIOCGNAME(size), name) < 0) snprintf(name, size, "Unknown input");
	name[size - 1] = 0;
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0 || !(keys[KEY_UP / 8] & (1U << (KEY_UP % 8))) || !(keys[KEY_DOWN / 8] & (1U << (KEY_DOWN % 8)))) { close(fd); return -1; }
	return fd;
}

int odr_list_inputs(void)
{
	int count = 0;
	for (int i = 0; i < 64; i++) {
		char path[64], name[128];
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = input_open(path, name, sizeof(name));
		if (fd >= 0) { printf("%s: %s\n", path, name); close(fd); count++; }
	}
	return count ? 0 : 1;
}

int odr_monitor_inputs(unsigned int seconds)
{
	struct pollfd inputs[64];
	nfds_t count = 0;
	unsigned int active = 0;
	int result = 1;
	if (!seconds || seconds > 300) return 64;
	setvbuf(stdout, NULL, _IOLBF, 0);
	/* Include inputs the UI rejects, so missing capabilities are visible too.
	 * No EVIOCGRAB: this must not take keys away from the running UI or E2. */
	for (int i = 0; i < 64; i++) {
		char path[64], name[128];
		unsigned char keys[(KEY_MAX + 8) / 8] = {0};
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) < 0) snprintf(name, sizeof(name), "Unknown input");
		name[sizeof(name) - 1] = 0;
		bool usable = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 &&
			(keys[KEY_UP / 8] & (1U << (KEY_UP % 8))) && (keys[KEY_DOWN / 8] & (1U << (KEY_DOWN % 8)));
		printf("source=%zu path=%s ui=%s name=%s\n", (size_t)count, path, usable ? "yes" : "no", name);
		inputs[count++] = (struct pollfd){.fd = fd, .events = POLLIN};
	}
	active = (unsigned int)count;
	if (!count) { fputs("No readable input devices found.\n", stderr); return 1; }
	struct sigaction action = {.sa_handler = stop}, old_int, old_term;
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGINT, &action, &old_int)) goto done;
	if (sigaction(SIGTERM, &action, &old_term)) { sigaction(SIGINT, &old_int, NULL); goto done; }
	interrupted = 0;
	struct timespec start, now;
	if (clock_gettime(CLOCK_MONOTONIC, &start)) goto signals;
	printf("Monitoring all input devices for %u seconds; no display takeover or key grab.\n", seconds);
	unsigned int events = 0;
	result = 0;
	while (!interrupted && active) {
		if (clock_gettime(CLOCK_MONOTONIC, &now)) { result = 1; break; }
		int64_t elapsed = (int64_t)(now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000;
		int64_t remaining = (int64_t)seconds * 1000 - elapsed;
		if (remaining <= 0) break;
		int ready = poll(inputs, count, remaining > 1000 ? 1000 : (int)remaining);
		if (ready < 0) { if (errno == EINTR) continue; perror("Input monitor poll"); result = 1; break; }
		for (nfds_t i = 0; i < count; i++) {
			if (inputs[i].fd < 0 || !inputs[i].revents) continue;
			struct input_event event;
			ssize_t size;
			while ((size = read(inputs[i].fd, &event, sizeof(event))) == (ssize_t)sizeof(event)) {
				if (event.type != EV_KEY && event.type != EV_MSC && !(event.type == EV_SYN && event.code == SYN_DROPPED)) continue;
				printf("source=%zu time=%lld.%06ld type=%u code=%u value=%d ui_key=%d\n", (size_t)i,
					(long long)event.time.tv_sec, (long)event.time.tv_usec, event.type, event.code, event.value,
					event.type == EV_KEY ? translate(event.code) : -1);
				events++;
			}
			if ((inputs[i].revents & (POLLERR | POLLHUP | POLLNVAL)) || size == 0 ||
			    (size < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) || size > 0) {
				printf("source=%zu disconnected or unreadable\n", (size_t)i);
				close(inputs[i].fd); inputs[i].fd = -1; active--; result = 1;
			}
		}
	}
	printf("Input monitor finished: %u key/scan/drop events.\n", events);
signals:
	sigaction(SIGTERM, &old_term, NULL); sigaction(SIGINT, &old_int, NULL);
done:
	for (nfds_t i = 0; i < count; i++) if (inputs[i].fd >= 0) close(inputs[i].fd);
	return result;
}

int odr_display_loop(struct odr_state *s, const char *input_path)
{
	struct pollfd inputs[64];
	char input_names[64][128];
	struct odr_remote remote = {0};
	nfds_t count = 0;
	struct odr_fb fb;
	uint32_t *canvas = calloc(ODR_WIDTH * ODR_HEIGHT, sizeof(*canvas));
	if (!canvas) return 1;
	if (input_path) { int fd = input_open(input_path, input_names[0], sizeof(input_names[0])); if (fd >= 0) inputs[count++] = (struct pollfd){.fd = fd, .events = POLLIN}; }
	else for (int i = 0; i < 64; i++) { char path[64]; snprintf(path, sizeof(path), "/dev/input/event%d", i); int fd = input_open(path, input_names[count], sizeof(input_names[0])); if (fd >= 0) inputs[count++] = (struct pollfd){.fd = fd, .events = POLLIN}; }
	/* Keep every usable input. Driver presence does not prove key delivery:
	 * Loader124's kernel can expose idle Dream devices while aml_keypad works.
	 * odr_remote_event handles duplicate presses across IR/Bluetooth sources. */
	for (nfds_t i = 0; i < count; i++) fprintf(stderr, "RCU input: %s\n", input_names[i]);
	int result = 1;
	if (!count) { fprintf(stderr, "No usable remote/keyboard input found; no display takeover\n"); goto done; }
	struct sigaction action = {.sa_handler = stop}, old_int, old_term;
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGINT, &action, &old_int)) goto done;
	if (sigaction(SIGTERM, &action, &old_term)) { sigaction(SIGINT, &old_int, NULL); goto done; }
	interrupted = 0;
	if (odr_fb_open(&fb)) goto signals;
	bool dirty = true;
	pid_t boot_child = -1;
	pid_t network_child = -1;
	struct timespec refreshed;
	clock_gettime(CLOCK_MONOTONIC, &refreshed);
	result = 0;
	while (!interrupted && !s->quit) {
		int web_key = remote_request();
		if (web_key >= 0) { odr_key(s, (enum odr_key)web_key); dirty = true; }
		if (s->service_requested) {
			pid_t child=fork();int status=0;
			if(!child){execl("/usr/sbin/odr-gpt","odr-gpt","--unlock",s->service_digits,(char *)NULL);_exit(126);}
			bool ok=child>0 && waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status);
			memset(s->service_digits,0,sizeof(s->service_digits));s->service_requested=false;s->modal=true;
			snprintf(s->message,sizeof(s->message),"%s",ok?"Service mode unlocked. Open GPT recovery in your browser.":"Service mode unavailable or incorrect code.");
			dirty=true;
		}
		if (s->wifi_scan_requested || s->wifi_connect_requested || s->wifi_hotspot_requested) {
			const char *action = s->wifi_connect_requested ? "connect" : s->wifi_scan_requested ? "scan" : "ap";
			const char *ssid = s->wifi_connect_requested ? s->wifi_selected_ssid : "";
			const char *psk = s->wifi_connect_requested ? s->wifi_password : "";
			bool ok = wifi_request(action, ssid, psk);
			s->wifi_scan_requested = s->wifi_connect_requested = s->wifi_hotspot_requested = false;
			if (!ok) {
				s->wifi_step = ODR_WIFI_LIST;
				snprintf(s->wifi_hint, sizeof(s->wifi_hint), "The Wi-Fi service is not reachable.");
			}
			if (!strcmp(action, "connect") || !ok) {
				memset(s->wifi_password, 0, sizeof(s->wifi_password));
				s->wifi_password_length = 0;
			}
			dirty = true;
		}
		if (s->rescue && s->network_requested && !s->busy) {
			s->network_requested = false;
			network_child = fork();
			if (!network_child) {
				int log = open("/run/odr-network-ui.log", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
				if (log < 0) _exit(125);
				dup2(log, STDOUT_FILENO); dup2(log, STDERR_FILENO); close(log);
				const char *modes[] = {"auto", "100", "1000"};
				if (s->network_selected > 2) _exit(125);
				execl("/usr/sbin/odr-network", "odr-network", "--set", modes[s->network_selected], (char *)NULL);
				perror("odr-network"); _exit(126);
			}
			s->busy = network_child > 0;
			if (network_child < 0) snprintf(s->message, sizeof(s->message), "Could not launch the Ethernet settings helper.");
			dirty = true;
		}
		if (network_child > 0) {
			int status;
			if (waitpid(network_child, &status, WNOHANG) == network_child) {
				network_child = -1; s->busy = false;
				snprintf(s->message, sizeof(s->message), WIFEXITED(status) && !WEXITSTATUS(status) ? "Ethernet settings applied. Waiting for a network address." : "Could not apply settings. Finish any running operation and retry.");
				dirty = true;
			}
		}
		if (s->rescue && s->boot_requested && !s->busy && s->count && s->selected < s->count) {
			s->boot_requested = false;
			boot_child = fork();
			if (!boot_child) {
				int log = open("/run/odr-slot.log", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
				if (log < 0) _exit(125);
				dup2(log, STDOUT_FILENO); dup2(log, STDERR_FILENO); close(log);
				execl("/usr/sbin/odr-boot-slot", "odr-boot-slot", "--boot", s->slots[s->selected].device, (char *)NULL);
				perror("odr-boot-slot"); _exit(126);
			}
			s->busy = boot_child > 0;
			if (boot_child < 0) snprintf(s->message, sizeof(s->message), "Could not launch the slot boot helper.");
			dirty = true;
		}
		if (boot_child > 0) {
			int status;
			pid_t result = waitpid(boot_child, &status, WNOHANG);
			if (result == boot_child) {
				boot_child = -1;
				if (WIFEXITED(status) && WEXITSTATUS(status) == 0) snprintf(s->message, sizeof(s->message), "Slot selected. Waiting for restart ...");
				else {
					s->busy = false;
					snprintf(s->message, sizeof(s->message), "Slot boot failed. See the web diagnostics for details.");
				}
				dirty = true;
			}
		}
		struct timespec current;
		if (!s->demo && !clock_gettime(CLOCK_MONOTONIC, &current) && current.tv_sec - refreshed.tv_sec >= 2) {
			struct odr_state before = *s;
			odr_refresh(s, ""); refreshed = current;
			if (memcmp(&before, s, sizeof(*s))) dirty = true;
		}
		if (dirty) { if (odr_render(s, canvas) || odr_fb_present(&fb, canvas)) { result = 1; break; } dirty = false; }
		int ready = poll(inputs, count, 250);
		if (ready < 0) { if (errno == EINTR) continue; result = 1; break; }
		for (nfds_t i = 0; i < count; i++) {
			if (inputs[i].revents & (POLLERR | POLLHUP | POLLNVAL)) { s->quit = true; result = 1; break; }
			if (!(inputs[i].revents & POLLIN)) continue;
			struct input_event event;
			/* Bound each input batch; a held key cannot starve signals or drawing. */
			for (int n = 0; n < 64; n++) {
				ssize_t bytes = read(inputs[i].fd, &event, sizeof(event));
				if (bytes != sizeof(event)) break;
				if (event.type == EV_SYN && event.code == SYN_DROPPED) { memset(&remote, 0, sizeof(remote)); continue; }
				if (event.type == EV_KEY) {
					int key = translate(event.code);
					struct timespec now;
					if (clock_gettime(CLOCK_MONOTONIC, &now)) continue;
					uint64_t ms = (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
					if (odr_remote_event(&remote, (int)i, key, event.value, ms)) { odr_key(s, (enum odr_key)key); dirty = true; }
				}
			}
		}
	}
	odr_fb_close(&fb);
signals:
	sigaction(SIGINT, &old_int, NULL); sigaction(SIGTERM, &old_term, NULL);
done:
	for (nfds_t i = 0; i < count; i++) close(inputs[i].fd);
	free(canvas);
	return result;
}
