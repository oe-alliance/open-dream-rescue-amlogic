/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <linux/fs.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/magic.h>
#include "device-model.h"
#include "odr-state.h"
#include "ota.h"
#include "image-store.h"
#include "progress.h"
#include "firmware.h"
#include "firmware-boot.h"
#include "firmware-media.h"
#include "backup-name.h"
#include "layout-check.h"
#include "service-mode.h"
#include "slot-storage.h"
#include "rescue-update.h"
#include "sha256.h"

static char job_id[33], job_action[32];
static char wifi_ssid[33], wifi_psk[64];
static char menu_text[65537];
static char restore_slot[64], restore_kind[16];
static struct odr_image uploaded_image;

static void json(const char *s)
{
	putchar('"');
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p == '"' || *p == '\\') printf("\\%c", *p);
		else if (*p < 32) printf("\\u%04x", *p);
		else putchar(*p);
	}
	putchar('"');
}

static bool line(const char *file, char *value, size_t size)
{
	value[0] = 0;
	FILE *f = fopen(file, "r"); if (!f) return false;
	bool ok = fgets(value, size, f) != NULL; fclose(f);
	value[strcspn(value, "\r\n")] = 0; return ok;
}

static void header(const char *status)
{
	printf("Status: %s\r\nContent-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n", status);
}

static int error(const char *status, const char *message)
{
	header(status); fputs("{\"error\":", stdout); json(message); puts("}"); return 0;
}

static bool standalone(void)
{
	char init[256]; struct statfs fs;
	ssize_t n = readlink("/proc/1/exe", init, sizeof(init) - 1); if (n < 0) return false;
	init[n] = 0;
	return !geteuid() && !access("/etc/odr-rescue", R_OK) && !strcmp(init, "/bin/busybox") &&
	       !statfs("/", &fs) && (fs.f_type == TMPFS_MAGIC || fs.f_type == RAMFS_MAGIC);
}

static void firmware_response(bool rescue);
static void firmware_ready_response(void);
static int firmware_worker(const char *action,const char *target,const char *cid);
static void backup_file(const char *query);
static bool field(const char *body, const char *key, char *out, size_t size);
static bool field_text(const char *body, const char *key, char *out, size_t size);
static bool field_menu(const char *body, const char *key, char *out, size_t size);

static int run(char *const args[], bool quiet)
{
	pid_t pid = fork(); if (pid < 0) return -1;
	if (!pid) {
		if (quiet) { int fd = open("/dev/null", O_RDWR); if (fd < 0) _exit(126); dup2(fd, 1); dup2(fd, 2); close(fd); }
		execv(args[0], args); _exit(127);
	}
	int status; while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool read_file(const char *path, char *buffer, size_t capacity, size_t *length, bool nofollow)
{
	*length = 0;
	int flags = O_RDONLY | O_CLOEXEC | (nofollow ? O_NOFOLLOW : 0);
	int fd = open(path, flags);
	if (fd < 0) return false;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (uint64_t)st.st_size >= capacity) { close(fd); return false; }
	size_t used = 0;
	for (;;) {
		ssize_t n = read(fd, buffer + used, capacity - 1 - used);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		used += (size_t)n;
		if (used >= capacity - 1) { close(fd); return false; }
	}
	close(fd);
	buffer[used] = 0;
	*length = used;
	return true;
}

struct menu_entry { char title[128]; unsigned int partition; bool recovery; };
struct menu_info {
	bool available, valid;
	char error[160];
	unsigned int count, default_entry, timeout;
	struct menu_entry entries[128];
};

static const char *trimmed(const char *line, size_t *length)
{
	while (*length && (line[*length - 1] == '\r' || line[*length - 1] == ' ' || line[*length - 1] == '\t')) (*length)--;
	while (*length && (*line == ' ' || *line == '\t')) { line++; (*length)--; }
	return line;
}

static void menu_read(struct menu_info *menu)
{
	memset(menu, 0, sizeof(*menu));
	menu->timeout = 5;
	char data[65537];
	size_t length;
	if (!read_file("/data/bootconfig.txt", data, sizeof(data), &length, true)) return;
	menu->available = true;
	const char *at = data, *end = data + length;
	unsigned int section = 0, commands = 0;
	bool in_section = false, have_default = false, have_timeout = false;
	while (at < end) {
		const char *begin = at;
		const char *newline = memchr(at, '\n', (size_t)(end - at));
		at = newline ? newline + 1 : end;
		size_t line_length = (size_t)((newline ? newline : end) - begin);
		const char *line = trimmed(begin, &line_length);
		if (!line_length || *line == '#' || *line == ';') continue;
		if (*line == '[') {
			if (in_section && commands != 1) { snprintf(menu->error, sizeof(menu->error), "Entry %u has %u commands.", section, commands); menu->valid = false; return; }
			if (line_length < 3 || line[line_length - 1] != ']' || line_length - 2 >= sizeof(menu->entries[0].title)) { snprintf(menu->error, sizeof(menu->error), "A menu title is invalid."); menu->valid = false; return; }
			if (section >= 128) { snprintf(menu->error, sizeof(menu->error), "The menu has too many entries."); menu->valid = false; return; }
			memcpy(menu->entries[section].title, line + 1, line_length - 2);
			menu->entries[section].title[line_length - 2] = 0;
			section++; commands = 0; in_section = true;
			continue;
		}
		if (!in_section) {
			if (!strncmp(line, "default=", 8)) {
				if (have_default) { snprintf(menu->error, sizeof(menu->error), "Duplicate default setting."); menu->valid = false; return; }
				char *number_end; unsigned long value = strtoul(line + 8, &number_end, 10);
				if (*number_end || value > 127) { snprintf(menu->error, sizeof(menu->error), "The default entry is invalid."); menu->valid = false; return; }
				menu->default_entry = (unsigned int)value; have_default = true;
			} else if (!strncmp(line, "timeout=", 8)) {
				if (have_timeout) { snprintf(menu->error, sizeof(menu->error), "Duplicate timeout setting."); menu->valid = false; return; }
				char *number_end; unsigned long value = strtoul(line + 8, &number_end, 10);
				if (*number_end || value > 60) { snprintf(menu->error, sizeof(menu->error), "The menu timeout is invalid."); menu->valid = false; return; }
				menu->timeout = (unsigned int)value; have_timeout = true;
			} else if (!memchr(line, '=', line_length)) {
				snprintf(menu->error, sizeof(menu->error), "A menu setting is malformed."); menu->valid = false; return;
			}
			continue;
		}
		if (!strncmp(line, "cmd=", 4)) {
			if (++commands > 1) { snprintf(menu->error, sizeof(menu->error), "Entry %u has more than one command.", section); menu->valid = false; return; }
			char command[1025];
			if (line_length - 4 >= sizeof(command)) { snprintf(menu->error, sizeof(menu->error), "A boot command is too long."); menu->valid = false; return; }
			memcpy(command, line + 4, line_length - 4); command[line_length - 4] = 0;
			unsigned int partition;
			if (sscanf(command, "ext4load mmc 1:%u", &partition) == 1) menu->entries[section - 1].partition = partition;
			else if (strstr(command, "imgread kernel recovery")) menu->entries[section - 1].recovery = true;
		} else if (!memchr(line, '=', line_length)) {
			snprintf(menu->error, sizeof(menu->error), "An entry line is malformed."); menu->valid = false; return;
		}
	}
	if (in_section && commands != 1) { snprintf(menu->error, sizeof(menu->error), "Entry %u has %u commands.", section, commands); menu->valid = false; return; }
	if (!section) { snprintf(menu->error, sizeof(menu->error), "The boot menu is empty."); menu->valid = false; return; }
	if (menu->default_entry >= section) { snprintf(menu->error, sizeof(menu->error), "The default entry does not exist."); menu->valid = false; return; }
	menu->count = section;
	menu->valid = true;
}

static void menu_json(const struct menu_info *menu, bool editable)
{
	printf("{\"available\":%s,\"valid\":%s,\"editable\":%s,\"source\":\"/data/bootconfig.txt\"",
	       menu->available ? "true" : "false", menu->valid ? "true" : "false", editable ? "true" : "false");
	fputs(",\"error\":", stdout); json(menu->error);
	printf(",\"count\":%u,\"default\":%u,\"timeout\":%u,\"entries\":[", menu->count, menu->default_entry, menu->timeout);
	for (unsigned int i = 0; i < menu->count; i++) {
		if (i) putchar(',');
		fputs("{\"title\":", stdout); json(menu->entries[i].title);
		printf(",\"partition\":%u,\"recovery\":%s,\"default\":%s}", menu->entries[i].partition,
		       menu->entries[i].recovery ? "true" : "false", i == menu->default_entry ? "true" : "false");
	}
	puts("]}");
}

static void health_json(void)
{
	double uptime = 0, load[3] = {0};
	FILE *file = fopen("/proc/uptime", "r");
	if (file) { if (fscanf(file, "%lf", &uptime) != 1) uptime = 0; fclose(file); }
	file = fopen("/proc/loadavg", "r");
	if (file) { if (fscanf(file, "%lf %lf %lf", &load[0], &load[1], &load[2]) != 3) load[0] = load[1] = load[2] = 0; fclose(file); }
	struct statvfs root = {0};
	unsigned long long total = 0, free_bytes = 0;
	if (!statvfs("/", &root)) { total = (unsigned long long)root.f_blocks * root.f_frsize; free_bytes = (unsigned long long)root.f_bavail * root.f_frsize; }
	int millidegrees = 0;
	bool temperature = false;
	file = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
	if (file) { if (fscanf(file, "%d", &millidegrees) == 1 && millidegrees > -50000 && millidegrees < 200000) temperature = true; fclose(file); }
	printf("{\"uptimeSeconds\":%.0f,\"load\":[%.2f,%.2f,%.2f],\"temperatureC\":", uptime, load[0], load[1], load[2]);
	if (temperature) printf("%.1f", millidegrees / 1000.0); else fputs("null", stdout);
	printf(",\"root\":{\"totalBytes\":%llu,\"availableBytes\":%llu}}", total, free_bytes);
}

static void wifi_scan_json(void)
{
	FILE *file = fopen("/run/odr/wifi-scan", "r");
	char row[512];
	bool first = true;
	putchar('[');
	while (file && fgets(row, sizeof(row), file)) {
		row[strcspn(row, "\r\n")] = 0;
		char *signal = row, *security = strchr(signal, '\t'); if (!security) continue; *security++ = 0;
		char *supported = strchr(security, '\t'); if (!supported) continue; *supported++ = 0;
		char *ssid = strchr(supported, '\t'); if (!ssid) continue; *ssid++ = 0;
		char extra; long value;
		if (sscanf(signal, "%ld%c", &value, &extra) != 1 || value < -120 || value > 0) continue;
		if ((strcmp(supported, "0") && strcmp(supported, "1")) || !*ssid || strlen(ssid) > 32 || strlen(security) > 11) continue;
		bool printable = true;
		for (const char *p = ssid; *p; p++) if ((unsigned char)*p < 32 || (unsigned char)*p > 126) printable = false;
		for (const char *p = security; *p; p++) if ((unsigned char)*p < 32 || (unsigned char)*p > 126) printable = false;
		if (!printable) continue;
		if (!first) putchar(',');
		first = false;
		printf("{\"ssid\":"); json(ssid); printf(",\"signal\":%ld,\"security\":", value); json(security);
		printf(",\"supported\":%s}", *supported == '1' ? "true" : "false");
	}
	if (file) fclose(file);
	putchar(']');
}

static bool copy_stream(FILE *source, const char *output, uint64_t limit, char *error, size_t error_size)
{
	int fd = open(output, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return false;
	char buffer[16384];
	uint64_t written = 0;
	bool ok = true;
	for (;;) {
		size_t n = fread(buffer, 1, sizeof(buffer), source);
		if (written + n > limit) { snprintf(error, error_size, "A support file exceeded its size limit."); ok = false; break; }
		for (size_t done = 0; done < n;) {
			ssize_t count = write(fd, buffer + done, n - done);
			if (count < 0 && errno == EINTR) continue;
			if (count <= 0) { ok = false; break; }
			done += (size_t)count;
		}
		written += n;
		if (!ok || n < sizeof(buffer)) break;
	}
	if (ok && ferror(source)) ok = false;
	if (ok && fsync(fd)) ok = false;
	if (close(fd)) ok = false;
	return ok;
}

static bool copy_regular(const char *source, const char *directory, const char *name, char *error, size_t error_size)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/%s", directory, name);
	int fd = open(source, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return true; /* optional log */
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > 4 * 1024 * 1024) { close(fd); return true; }
	FILE *file = fdopen(fd, "r");
	if (!file) { close(fd); return true; }
	bool ok = copy_stream(file, path, 4 * 1024 * 1024, error, error_size);
	fclose(file);
	return ok;
}

static bool copy_proc(const char *source, const char *directory, const char *name, char *error, size_t error_size)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/%s", directory, name);
	FILE *input = fopen(source, "r");
	if (!input) return true;
	bool ok = copy_stream(input, path, 1024 * 1024, error, error_size);
	fclose(input);
	return ok;
}

/* Never put the hotspot passphrase into a bundle that may be shared. */
static bool copy_wifi_status(const char *source, const char *directory, char *error, size_t error_size)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/odr-wifi-status.txt", directory);
	FILE *input = fopen(source, "r");
	if (!input) return true;
	char lines[6][256];
	unsigned int count = 0;
	while (count < 6 && fgets(lines[count], sizeof(lines[count]), input)) {
		lines[count][strcspn(lines[count], "\r\n")] = 0;
		if (count == 2) snprintf(lines[count], sizeof(lines[count]), "[redacted]");
		count++;
	}
	fclose(input);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return false;
	char output[1024];
	size_t used = 0;
	for (unsigned int i = 0; i < count; i++) {
		int n = snprintf(output + used, sizeof(output) - used, "%s\n", lines[i]);
		if (n < 0 || (size_t)n >= sizeof(output) - used) { close(fd); return false; }
		used += (size_t)n;
	}
	bool ok = write(fd, output, used) == (ssize_t)used;
	if (fsync(fd)) ok = false;
	if (close(fd)) ok = false;
	if (!ok) { snprintf(error, error_size, "Cannot write the redacted Wi-Fi state."); unlink(path); }
	return ok;
}

static bool capture(const char *output, char *const args[], char *error, size_t error_size)
{
	int fd = open(output, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return false;
	pid_t pid = fork();
	if (pid < 0) { close(fd); unlink(output); snprintf(error, error_size, "A support command could not be started."); return false; }
	if (!pid) {
		if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) _exit(126);
		close(fd);
		execvp(args[0], args);
		_exit(127);
	}
	close(fd);
	int status;
	while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) { snprintf(error, error_size, "A support command could not be waited for."); return false; }
	return true;
}

static void remove_tree(const char *path)
{
	char *remove[] = {"/bin/rm", "-rf", (char *)path, NULL};
	run(remove, true);
}

static bool support_create(char id[33], uint64_t *bytes, char sha[65], char *error, size_t error_size)
{
	unsigned char random[16];
	if (getrandom(random, sizeof(random), 0) != sizeof(random)) { snprintf(error, error_size, "Cannot create a support bundle identity."); return false; }
	for (size_t i = 0; i < sizeof(random); i++) snprintf(id + i * 2, 3, "%02x", random[i]);
	char old[33], bundle[96], staging[96];
	if (line("/run/odr/support.ready", old, sizeof(old)) && strlen(old) == 32 && strspn(old, "0123456789abcdef") == 32) {
		snprintf(bundle, sizeof(bundle), "/run/odr/support-%s.tar.gz", old);
		unlink(bundle);
		snprintf(staging, sizeof(staging), "/run/odr/support-%s", old);
		remove_tree(staging);
	}
	unlink("/run/odr/support.ready");
	snprintf(staging, sizeof(staging), "/run/odr/support-%s", id);
	snprintf(bundle, sizeof(bundle), "/run/odr/support-%s.tar.gz", id);
	remove_tree(staging);
	if (mkdir(staging, 0700)) { snprintf(error, error_size, "Cannot prepare the support bundle."); return false; }
	bool ok = true;
	char manifest[512], path[512], model[64] = "unknown", profile[32] = "unknown";
	line("/run/odr/model", model, sizeof(model));
	line("/run/odr/boot-profile", profile, sizeof(profile));
	struct utsname system;
	if (uname(&system)) memset(&system, 0, sizeof(system));
	snprintf(manifest, sizeof(manifest),
	         "ODR support bundle\nVersion: %s\nModel: %s\nProfile: %s\nKernel: %s %s %s\nBuilt: %s\n",
	         ODR_VERSION, model, profile, system.sysname, system.release, system.machine, __DATE__);
	snprintf(path, sizeof(path), "%s/manifest.txt", staging);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) ok = false;
	else {
		bool written = write(fd, manifest, strlen(manifest)) == (ssize_t)strlen(manifest);
		if (fsync(fd)) written = false;
		if (close(fd)) written = false;
		ok = written;
	}
	if (!ok) { snprintf(error, error_size, "Cannot write the support manifest."); remove_tree(staging); return false; }
	const struct { const char *source, *name; bool proc; } files[] = {
		{"/proc/version", "proc-version.txt", true}, {"/proc/cmdline", "proc-cmdline.txt", true},
		{"/proc/meminfo", "proc-meminfo.txt", true}, {"/proc/cpuinfo", "proc-cpuinfo.txt", true},
		{"/proc/mounts", "proc-mounts.txt", true}, {"/proc/modules", "proc-modules.txt", true},
		{"/proc/uptime", "proc-uptime.txt", true}, {"/proc/net/route", "proc-route.txt", true},
		{"/proc/net/dev", "proc-net-dev.txt", true}, {"/run/odr/boot-profile", "odr-boot-profile.txt", false},
		{"/run/odr/wifi-scan", "odr-wifi-scan.txt", false}, {"/data/bootconfig.txt", "bootconfig.txt", false},
		{"/run/odr/wifi-mode", "odr-wifi-mode.txt", false}, {"/run/odr/link-mode", "odr-link-mode.txt", false},
		{"/run/odr/link-fallback", "odr-link-fallback.txt", false}, {"/run/odr/model", "odr-model.txt", false},
		{"/run/odr/sd-model", "odr-sd-model.txt", false}, {"/etc/odr-access", "etc-odr-access.txt", false},
		{"/etc/resolv.conf", "etc-resolv.conf.txt", false}, {"/run/odr-boot.log", "log-boot.txt", false},
		{"/run/odr-network.log", "log-network.txt", false}, {"/run/odr-wifi.log", "log-wifi.txt", false},
		{"/run/odr-inputs.log", "log-inputs.txt", false}, {"/run/odr-ui.log", "log-ui.txt", false},
		{"/run/odr-slot.log", "log-slot.txt", false}, {"/run/lighttpd-error.log", "log-lighttpd.txt", false},
		{"/run/messages", "log-messages.txt", false},
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]) && ok; i++)
		ok = files[i].proc ? copy_proc(files[i].source, staging, files[i].name, error, error_size)
		                   : copy_regular(files[i].source, staging, files[i].name, error, error_size);
	if (ok) ok = copy_wifi_status("/run/odr/wifi-status", staging, error, error_size);
	char output[512];
	snprintf(output, sizeof(output), "%s/network-addresses.txt", staging);
	char *addresses[] = {"ip", "-4", "addr", "show", NULL};
	if (ok) ok = capture(output, addresses, error, error_size);
	snprintf(output, sizeof(output), "%s/network-routes.txt", staging);
	char *routes[] = {"ip", "route", "show", NULL};
	if (ok) ok = capture(output, routes, error, error_size);
	snprintf(output, sizeof(output), "%s/kernel-messages.txt", staging);
	char *messages[] = {"dmesg", NULL};
	if (ok) ok = capture(output, messages, error, error_size);
	if (!ok) { remove_tree(staging); return false; }
	char *tar[] = {"/bin/tar", "-czf", bundle, "-C", staging, ".", NULL};
	if (run(tar, true)) { snprintf(error, error_size, "Cannot create the support archive."); remove_tree(staging); return false; }
	remove_tree(staging);
	int file = open(bundle, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	ok = file >= 0 && !fstat(file, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && odr_sha256_fd(file, 0, (uint64_t)st.st_size, sha);
	if (file >= 0) close(file);
	if (!ok) { snprintf(error, error_size, "The support archive could not be verified."); return false; }
	*bytes = (uint64_t)st.st_size;
	FILE *ready = fopen("/run/odr/support.ready", "w");
	bool kept = ready && fprintf(ready, "%s\n", id) > 0;
	if (ready && fclose(ready)) kept = false;
	if (!kept) { unlink("/run/odr/support.ready"); snprintf(error, error_size, "Cannot retain the support archive."); return false; }
	return true;
}

static void support_response(void)
{
	char id[33], sha[65], message[256] = "Cannot create a support bundle.";
	uint64_t bytes = 0;
	if (!support_create(id, &bytes, sha, message, sizeof(message))) { error("500 Internal Server Error", message); return; }
	header("200 OK"); fputs("{\"support\":{\"id\":", stdout); json(id);
	printf(",\"bytes\":%llu,\"sha256\":", (unsigned long long)bytes); json(sha);
	puts("}}");
}

static void menu_response(void)
{
	char data[65537];
	size_t length;
	if (!read_file("/data/bootconfig.txt", data, sizeof(data), &length, true)) { error("404 Not Found", "No internal boot menu snapshot is available"); return; }
	header("200 OK"); fputs("{\"text\":", stdout); json(data); puts("}");
}

static void library_response(void)
{
	const char *path = "/run/odr/library.json";
	unlink(path);
	char *args[] = {"/usr/sbin/odr-library", "--list", (char *)path, NULL};
	if (run(args, true)) { error("503 Service Unavailable", "The image library is unavailable."); return; }
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 1024 * 1024) {
		if (fd >= 0) close(fd);
		unlink(path);
		error("503 Service Unavailable", "The image library could not be read."); return;
	}
	header("200 OK");
	char buffer[16384];
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) break;
	}
	close(fd);
	unlink(path);
}

static void backup_library_response(void)
{
	const char *path = "/run/odr/backups.json";
	unlink(path);
	char *args[] = {"/usr/sbin/odr-library", "--backup-list", (char *)path, NULL};
	if (run(args, true)) { error("503 Service Unavailable", "The backup library is unavailable."); return; }
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 1024 * 1024) {
		if (fd >= 0) close(fd);
		unlink(path);
		error("503 Service Unavailable", "The backup library could not be read."); return;
	}
	header("200 OK");
	char buffer[16384];
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) break;
	}
	close(fd);
	unlink(path);
}

static void history_response(void)
{
	const char *path = "/run/odr/history.json";
	unlink(path);
	char *args[] = {"/usr/sbin/odr-history", "--list", (char *)path, NULL};
	if (run(args, true)) { error("503 Service Unavailable", "Operation history is unavailable."); return; }
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 1024 * 1024) {
		if (fd >= 0) close(fd);
		unlink(path);
		error("503 Service Unavailable", "Operation history could not be read."); return;
	}
	header("200 OK");
	char buffer[16384];
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) break;
	}
	close(fd);
	unlink(path);
}

static int backup_library_file(const char *query)
{
	char id[33];
	if (!field(query, "id", id, sizeof(id)) || strlen(id) != 32 || strspn(id, "0123456789abcdef") != 32) {
		error("404 Not Found", "No saved backup is available for this request"); return 0;
	}
	const char *path = "/run/odr/backup-export.tar.gz";
	unlink(path);
	char *args[] = {"/usr/sbin/odr-library", "--backup-export", id, (char *)path, NULL};
	if (run(args, true)) { error("503 Service Unavailable", "The saved backup could not be exported."); return 0; }
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) {
		if (fd >= 0) close(fd);
		unlink(path);
		error("404 Not Found", "The saved backup is no longer available"); return 0;
	}
	char name[80];
	snprintf(name, sizeof(name), "odr-backup-%s.tar.gz", id);
	printf("Status: 200 OK\r\nContent-Type: application/gzip\r\nContent-Length: %llu\r\nContent-Disposition: attachment; filename=\"%s\"\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n",
	       (unsigned long long)st.st_size, name);
	char buffer[65536];
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) break;
	}
	close(fd);
	unlink(path);
	char meta[160];
	snprintf(meta, sizeof(meta), "%s.meta", path);
	unlink(meta);
	return 0;
}

static int support_file(const char *query)
{
	char id[33], current[33];
	if (!field(query, "id", id, sizeof(id)) || strlen(id) != 32 || strspn(id, "0123456789abcdef") != 32 ||
	    !line("/run/odr/support.ready", current, sizeof(current)) || strcmp(id, current)) {
		error("404 Not Found", "No support bundle is available for this request"); return 0;
	}
	char path[96];
	snprintf(path, sizeof(path), "/run/odr/support-%s.tar.gz", id);
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) {
		if (fd >= 0) close(fd);
		error("404 Not Found", "The support bundle is no longer available"); return 0;
	}
	char name[64];
	snprintf(name, sizeof(name), "odr-support-%s.tar.gz", id);
	printf("Status: 200 OK\r\nContent-Type: application/gzip\r\nContent-Length: %llu\r\nContent-Disposition: attachment; filename=\"%s\"\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n",
	       (unsigned long long)st.st_size, name);
	char buffer[65536];
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) break;
	}
	close(fd);
	return 0;
}

static int screenshot_response(void)
{
	char path[] = "/run/odr/screenshot-XXXXXX";
	int temporary = mkstemp(path);
	if (temporary < 0) return error("503 Service Unavailable", "Cannot prepare a framebuffer snapshot");
	close(temporary);
	unlink(path);
	char *args[] = {"/usr/sbin/odr-screenshot", path, NULL};
	if (run(args, true)) { unlink(path); return error("503 Service Unavailable", "The TV framebuffer is not available"); }
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) {
		if (fd >= 0) close(fd);
		unlink(path);
		return error("503 Service Unavailable", "The TV snapshot could not be read");
	}
	printf("Status: 200 OK\r\nContent-Type: image/bmp\r\nContent-Length: %llu\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n", (unsigned long long)st.st_size);
	char buffer[65536];
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		if (fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) break;
	}
	close(fd);
	unlink(path);
	return 0;
}

static int remote_send(const char *target)
{
	const char *allowed[] = {"up", "down", "left", "right", "ok", "back", "info"};
	bool valid = false;
	for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) if (!strcmp(target, allowed[i])) valid = true;
	if (!valid) { puts("Select a supported remote button."); return 1; }
	FILE *file = fopen("/run/odr/remote-request.next", "w");
	if (!file) { puts("The TV interface is not running."); return 1; }
	bool ok = fprintf(file, "%s\n", target) > 0;
	if (fclose(file) || !ok) { unlink("/run/odr/remote-request.next"); puts("Cannot send the remote button."); return 1; }
	if (rename("/run/odr/remote-request.next", "/run/odr/remote-request")) { puts("Cannot send the remote button."); return 1; }
	printf("Remote button '%s' sent to the TV.\n", target);
	return 0;
}

static int network_test(const char *target)
{
	if (!strcmp(target, "gateway")) {
		FILE *file = fopen("/proc/net/route", "r");
		char row[512], gateway[INET_ADDRSTRLEN] = "";
		if (file) {
			if (!fgets(row, sizeof(row), file)) { fclose(file); file = NULL; }
		}
		while (file && fgets(row, sizeof(row), file)) {
			char interface[32]; unsigned long destination, address, flags;
			if (sscanf(row, "%31s %lx %lx %lx", interface, &destination, &address, &flags) == 4 && !destination) {
				struct in_addr value = {.s_addr = (uint32_t)address};
				if (inet_ntop(AF_INET, &value, gateway, sizeof(gateway))) break;
			}
		}
		if (file) fclose(file);
		if (!gateway[0]) { puts("No IPv4 default gateway is available."); return 1; }
		printf("Default gateway: %s\n", gateway);
		char command[160];
		snprintf(command, sizeof(command), "ping -c 3 -W 2 -q %s", gateway);
		char *args[] = {"/bin/sh", "-c", command, NULL};
		int result = run(args, false);
		puts(result ? "Gateway did not answer. Check the Ethernet link or Wi-Fi association." : "Gateway answered.");
		return result ? 1 : 0;
	}
	if (!strcmp(target, "internet")) {
		puts("Testing DNS, TLS and Internet access through https://raw.githubusercontent.com/ ...");
		char *args[] = {"/usr/bin/curl", "-fsS", "--max-time", "15", "-o", "/dev/null", "-w", "HTTP %{http_code} in %{time_total}s\n", "https://raw.githubusercontent.com/oe-alliance/bootmenu/master/README.md", NULL};
		int result = run(args, false);
		puts(result ? "Internet test failed. The hotspot has no uplink; connect the receiver to home Wi-Fi first." : "Internet test passed.");
		return result ? 1 : 0;
	}
	puts("Select a supported network test.");
	return 1;
}


static bool token(char value[65])
{
	mkdir("/run/odr", 0700);
	int fd = open("/run/odr/api.token", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0 || flock(fd, LOCK_EX)) { if (fd >= 0) close(fd); return false; }
	ssize_t n = read(fd, value, 64);
	bool ok = n == 64;
	if (!ok) {
		unsigned char random[32];
		ok = getrandom(random, sizeof(random), 0) == sizeof(random);
		if (ok) { for (size_t i = 0; i < sizeof(random); i++) snprintf(value + i * 2, 3, "%02x", random[i]);
			ok = lseek(fd, 0, SEEK_SET) == 0 && write(fd, value, 64) == 64 && !ftruncate(fd, 64); }
	}
	close(fd); value[64] = 0; return ok;
}

static void networks(void)
{
	DIR *dir = opendir("/sys/class/net"); struct dirent *entry; bool first = true;
	fputs("[", stdout);
	struct ifaddrs *addresses = NULL; getifaddrs(&addresses);
	while (dir && (entry = readdir(dir))) {
		if (entry->d_name[0] == '.' || !strcmp(entry->d_name, "lo")) continue;
		char path[512], mac[64], state[32];
		snprintf(path, sizeof(path), "/sys/class/net/%s/address", entry->d_name);
		if (!line(path, mac, sizeof(mac)) || strlen(mac) != 17) continue;
		snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", entry->d_name); line(path, state, sizeof(state));
		snprintf(path, sizeof(path), "/sys/class/net/%s/wireless", entry->d_name); bool wifi = access(path, F_OK) == 0;
		if (!first) putchar(',');
		first = false;
		fputs("{\"name\":", stdout); json(entry->d_name); fputs(",\"mac\":", stdout); json(mac);
		fputs(",\"state\":", stdout); json(state); printf(",\"wireless\":%s,\"addresses\":[", wifi ? "true" : "false");
		bool address_first = true;
		for (struct ifaddrs *it = addresses; it; it = it->ifa_next) {
			if (!it->ifa_addr || strcmp(it->ifa_name, entry->d_name)) continue;
			int family = it->ifa_addr->sa_family; const void *source = NULL; char address[INET6_ADDRSTRLEN];
			if (family == AF_INET) source = &((struct sockaddr_in *)it->ifa_addr)->sin_addr;
			if (family == AF_INET6) source = &((struct sockaddr_in6 *)it->ifa_addr)->sin6_addr;
			if (!source || !inet_ntop(family, source, address, sizeof(address))) continue;
			if (!address_first) putchar(',');
			address_first = false; json(address);
		}
		fputs("]}", stdout);
	}
	if (addresses) freeifaddrs(addresses);
	if (dir) closedir(dir);
	putchar(']');
}

static void storage(void)
{
	DIR *dir = opendir("/sys/class/block"); struct dirent *entry; bool first = true;
	fputs("[", stdout);
	while (dir && (entry = readdir(dir))) {
		unsigned int index; char extra, path[256], type[16], size[64], cid[64], name[64];
		if (sscanf(entry->d_name, "mmcblk%u%c", &index, &extra) != 1) continue;
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/type", index);
		if (!line(path, type, sizeof(type)) || (strcmp(type, "MMC") && strcmp(type, "SD"))) continue;
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/size", index); line(path, size, sizeof(size));
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/cid", index); line(path, cid, sizeof(cid));
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/name", index); line(path, name, sizeof(name));
		if (!first) putchar(',');
		first = false;
		printf("{\"id\":\"mmcblk%u\",\"type\":", index); json(type);
		fputs(",\"name\":", stdout); json(name); fputs(",\"cid\":", stdout); json(cid);
		printf(",\"bytes\":%llu}", strtoull(size, NULL, 10) * 512ULL);
	}
	if (dir) closedir(dir);
	putchar(']');
}

static void device_identity(void)
{
	const char *keys[]={"serial","printedSerial","productionDate","mid","mac"};
	char values[5][128]={{0}},row[256];unsigned int seen=0;bool valid=true;
	FILE *file=fopen("/run/odr/device-identity","r");
	while(file && fgets(row,sizeof(row),file)) {
		if(!strchr(row,'\n')){valid=false;break;}
		row[strcspn(row,"\r\n")]=0;char *equal=strchr(row,'=');
		if(!equal){valid=false;break;}*equal++=0;
		for(size_t i=0;i<5;i++)if(!strcmp(row,keys[i])) {
			if(strlen(equal)>=sizeof(values[i]) || (seen&(1U<<i))){valid=false;break;}
			for(const unsigned char *p=(const unsigned char *)equal;*p;p++)if(*p<32 || *p>126)valid=false;
			snprintf(values[i],sizeof(values[i]),"%s",equal);seen|=1U<<i;
		}
		if(!valid)break;
	}
	if(file){if(ferror(file))valid=false;fclose(file);}
	valid=valid && seen==31 && *values[0] && *values[3];
	printf("{\"available\":%s",valid?"true":"false");
	for(size_t i=0;i<5;i++){putchar(',');json(keys[i]);putchar(':');json(valid?values[i]:"");}
	putchar('}');
}

static const char *firmware_state(const char *model, const char *fp, bool *current, bool *supported, char sha[65], const char **blocker)
{
	struct odr_boot_media media;
	const char *reason=odr_boot_media_open(&media,model,NULL);
	*supported=!reason && !odr_boot_media_blocker(&media);
	*current=!reason && odr_boot_media_current(&media);
	if(*current)snprintf(sha,65,"%s",media.boot_id.sha256);
	const char *label=reason?reason:odr_boot_media_label(&media);
	*blocker=reason?reason:odr_gpt_firmware_blocker(&media,model,fp);
	odr_boot_media_close(&media);
	return label;
}

static void overview(void)
{
	struct odr_state state; odr_inventory(&state, "");
	char model[16], csrf[65], fp[64]; bool known = odr_device_model(model), ready = standalone();
	if (!token(csrf)) { error("500 Internal Server Error", "Cannot create session token"); return; }
	line("/proc/stb/fp/fp_version", fp, sizeof(fp));
	header("200 OK"); fputs("{\"model\":", stdout);
	char model_id[32]; snprintf(model_id, sizeof(model_id), "dream%s", known ? model : "unknown"); json(model_id);
	fputs(",\"modelLabel\":", stdout); json(known ? (!strcmp(model, "one") ? "Dreambox One" : "Dreambox Two") : "Unknown device");
	printf(",\"mode\":\"rescue\",\"readOnly\":%s,\"version\":\"" ODR_VERSION "\",\"layout\":", ready && known ? "false" : "true");
	enum rescue_layout display_layout=state.sd_recovery?state.sd_layout:state.info.layout;
	json(display_layout == RESCUE_LAYOUT_GPT ? "gpt" : display_layout == RESCUE_LAYOUT_LEGACY ? "legacy" : "unknown");
	if(state.sd_recovery){fputs(",\"emmcStatus\":",stdout);json(state.emmc_status);}
	char profile[32];line("/run/odr/boot-profile",profile,sizeof(profile));
	fputs(",\"bootProfile\":",stdout);json(state.sd_recovery?"sd-recovery":!strcmp(profile,"unknown")?"unknown":"internal");
	fputs(",\"address\":", stdout); json(state.url);
	fputs(",\"token\":", stdout); json(csrf);
	const char *enabled=ready && known?"true":"false";
	bool gpt=ready && known && state.info.layout==RESCUE_LAYOUT_GPT;
	char *legacy_check[]={"/usr/sbin/odr-boot-slot","--internal-legacy",NULL};
	bool flash=gpt || (ready&&known&&state.info.layout==RESCUE_LAYOUT_LEGACY&&state.count==1&&run(legacy_check,true)==0);
	bool migration=ready&&known&&state.sd_recovery&&state.sd_layout==RESCUE_LAYOUT_LEGACY&&!strcmp(state.emmc_status,"available")&&!access("/usr/sbin/odr-gpt",X_OK);
	bool bootloader_current=false,bootloader_supported=false;char bootloader_sha256[65]="";
	const char *fw_blocker="Cannot identify this receiver or its internal eMMC.";
	const char *bootloader=ready && known?firmware_state(model,fp,&bootloader_current,&bootloader_supported,bootloader_sha256,&fw_blocker):fw_blocker;
	migration=migration && !fw_blocker;
	bool reverse=ready && known && state.sd_recovery && state.sd_layout==RESCUE_LAYOUT_GPT && odr_service_active(NULL);
	bool menu_editable=ready && known && !state.sd_recovery && state.info.layout==RESCUE_LAYOUT_GPT;
	bool screenshot=ready && !access("/dev/fb0",R_OK);
	bool remote=ready && !access("/run/odr",W_OK);
	bool shutdown=ready && state.sd_recovery;
	bool library=ready && !state.sd_recovery && !access("/usr/sbin/odr-library",X_OK);
	bool backup_library=ready && !state.sd_recovery && !access("/usr/sbin/odr-library",X_OK) && !access("/usr/sbin/odr-restore",X_OK);
	bool history=ready && !state.sd_recovery && !access("/usr/sbin/odr-history",X_OK);
	printf(",\"capabilities\":{\"boot\":%s,\"sd\":%s,\"upload\":%s,\"ota\":%s,\"flash\":%s,\"firmware\":%s,\"backup\":%s,\"migration\":%s,\"legacyRestore\":%s,\"support\":%s,\"screenshot\":%s,\"remote\":%s,\"networkTest\":%s,\"menuEdit\":%s,\"shutdown\":%s,\"library\":%s,\"backupLibrary\":%s,\"history\":%s},\"uploadLimit\":%llu,",enabled,enabled,enabled,enabled,flash?"true":"false",enabled,gpt?"true":"false",migration?"true":"false",reverse?"true":"false",enabled,screenshot?"true":"false",remote?"true":"false",enabled,menu_editable?"true":"false",shutdown?"true":"false",library?"true":"false",backup_library?"true":"false",history?"true":"false",(unsigned long long)odr_image_limit());
	fputs("\"firmware\":{\"bootloader\":", stdout); json(bootloader);
	printf(",\"bootloaderCurrent\":%s",bootloader_current?"true":"false");
	printf(",\"bootloaderSupported\":%s",bootloader_supported?"true":"false");
	fputs(",\"bootloaderSha256\":",stdout);json(bootloader_sha256);
	fputs(",\"frontprocessor\":", stdout); json(*fp ? fp : "Unknown");
	fputs("},\"ethernet\":{\"mode\":",stdout);json(state.link_mode);
	printf(",\"speed\":%u,\"duplex\":",state.link_speed);json(state.link_duplex);
	fputs(",\"fallback\":",stdout);json(state.link_fallback);
	fputs("},\"wifi\":{\"state\":",stdout);json(state.wifi.state);
	fputs(",\"ssid\":",stdout);json(state.wifi.ssid);
	fputs(",\"password\":",stdout);json(state.wifi.password);
	fputs(",\"address\":",stdout);json(state.wifi.address);
	fputs(",\"message\":",stdout);json(state.wifi.message);
	fputs(",\"mode\":",stdout);json(state.wifi.mode);
	fputs("},\"wifiScan\":",stdout);wifi_scan_json();
	fputs(",\"health\":",stdout);health_json();
	struct menu_info menu;menu_read(&menu);
	fputs(",\"bootMenu\":",stdout);menu_json(&menu,menu_editable);
	printf(",\"migration\":{\"maxSlots\":%u,\"firmwareBlocker\":",migration?5U:0U);json(fw_blocker?fw_blocker:"");
	fputs("},\"sd\":{\"present\":false},\"hardware\":{\"network\":",stdout); networks();
	fputs(",\"storage\":", stdout); storage();
	fputs(",\"identity\":",stdout);device_identity();
	unsigned long long total = 0, available = 0; char row[256]; FILE *mem = fopen("/proc/meminfo", "r");
	while (mem && fgets(row, sizeof(row), mem)) { sscanf(row, "MemTotal: %llu kB", &total); sscanf(row, "MemAvailable: %llu kB", &available); }
	if (mem) fclose(mem);
	printf(",\"memory\":{\"totalBytes\":%llu,\"availableBytes\":%llu}},\"slots\":[", total * 1024, available * 1024);
	for (size_t i = 0; i < state.count; i++) {
		struct odr_slot *slot = &state.slots[i];
		char *check[] = {"/usr/sbin/odr-boot-slot", "--check-slot", slot->device, NULL};
		bool bootable = known && ready && run(check, true) == 0;
		if (i) putchar(',');
		fputs("{\"id\":", stdout); json(slot->device); fputs(",\"targetId\":", stdout); json(slot->device);
		printf(",\"number\":%u,\"name\":", slot->number); json(slot->label);
		printf(",\"size\":\"%.1f GiB\",\"active\":%s,\"bootable\":%s,\"readOnly\":%s}", (double)slot->sectors / 2097152.0, slot->active ? "true" : "false", bootable ? "true" : "false",flash && !slot->active?"false":"true");
	}
	puts("]}");
}

static int storage_check(void)
{
	char profile[24];if(!standalone()||!line("/run/odr/boot-profile",profile,sizeof(profile))||strcmp(profile,"sd-recovery"))
		return error("403 Forbidden","Start the receiver from its Recovery SD.");
	struct odr_state s;odr_inventory(&s,"");
	if(!s.sd_disk[0])return error("409 Conflict","Internal eMMC is not available or is ambiguous.");
	char path[64];snprintf(path,sizeof(path),"/dev/%s",s.sd_disk);
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);uint64_t size;int sector;struct stat st;
	const char *result="unreadable";
	if(fd>=0&&!fstat(fd,&st)&&S_ISBLK(st.st_mode)&&!ioctl(fd,BLKGETSIZE64,&size)&&!ioctl(fd,BLKSSZGET,&sector)&&sector==512)
		result=odr_check_layout(fd,size/512,s.sd_layout==RESCUE_LAYOUT_LEGACY);
	if(fd>=0)close(fd);
	header("200 OK");fputs("{\"result\":",stdout);json(result);puts("}");return 0;
}

static bool field(const char *body, const char *key, char *out, size_t size)
{
	bool found = false; size_t key_length = strlen(key);
	for (const char *p = body; *p; ) {
		const char *end = strchr(p, '&'); if (!end) end = p + strlen(p);
		if ((size_t)(end - p) > key_length && !memcmp(p, key, key_length) && p[key_length] == '=') {
			if (found || (size_t)(end - p - key_length - 1) >= size) return false;
			memcpy(out, p + key_length + 1, (size_t)(end - p - key_length - 1)); out[end - p - key_length - 1] = 0; found = true;
			/* API identifiers are restricted ASCII; encoded paths/commands are never accepted. */
			if (strspn(out, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != strlen(out)) return false;
		}
		p = *end ? end + 1 : end;
	}
	return found;
}

static int hex_digit(char value)
{
	if (value >= '0' && value <= '9') return value - '0';
	if (value >= 'a' && value <= 'f') return value - 'a' + 10;
	if (value >= 'A' && value <= 'F') return value - 'A' + 10;
	return -1;
}

/* Wi-Fi names and passphrases are ordinary printable text, not identifiers.
 * They arrive form-encoded and are decoded here; control characters are
 * rejected so the line-based request file and the shell stay unambiguous. */
static bool field_text(const char *body, const char *key, char *out, size_t size)
{
	bool found = false; size_t key_length = strlen(key);
	for (const char *p = body; *p; ) {
		const char *end = strchr(p, '&'); if (!end) end = p + strlen(p);
		if ((size_t)(end - p) > key_length && !memcmp(p, key, key_length) && p[key_length] == '=') {
			if (found) return false;
			size_t length = 0;
			for (const char *value = p + key_length + 1; value < end; value++) {
				unsigned char character = (unsigned char)*value;
				if (character == '+') character = ' ';
				else if (character == '%') {
					if (end - value < 3) return false;
					int high = hex_digit(value[1]), low = hex_digit(value[2]);
					if (high < 0 || low < 0) return false;
					character = (unsigned char)(high * 16 + low);
					value += 2;
				}
				if (character < 0x20 || character > 0x7e || length + 1 >= size) return false;
				out[length++] = (char)character;
			}
			out[length] = 0; found = true;
		}
		p = *end ? end + 1 : end;
	}
	return found;
}

/* A boot menu is a small line-oriented text document. Newlines are the only
 * control characters accepted; the validator in odr-menu-edit decides what
 * the U-Boot configuration may contain. */
static bool field_menu(const char *body, const char *key, char *out, size_t size)
{
	bool found = false; size_t key_length = strlen(key);
	for (const char *p = body; *p; ) {
		const char *end = strchr(p, '&'); if (!end) end = p + strlen(p);
		if ((size_t)(end - p) > key_length && !memcmp(p, key, key_length) && p[key_length] == '=') {
			if (found) return false;
			size_t length = 0;
			for (const char *value = p + key_length + 1; value < end; value++) {
				unsigned char character = (unsigned char)*value;
				if (character == '+') character = ' ';
				else if (character == '%') {
					if (end - value < 3) return false;
					int high = hex_digit(value[1]), low = hex_digit(value[2]);
					if (high < 0 || low < 0) return false;
					character = (unsigned char)(high * 16 + low);
					value += 2;
				}
				if ((character < 0x20 && character != '\n') || character > 0x7e || length + 1 >= size) return false;
				out[length++] = (char)character;
			}
			out[length] = 0; found = true;
		}
		p = *end ? end + 1 : end;
	}
	return found;
}

static void job_state(const char *state)
{
	FILE *file = fopen("/run/odr/job.state.tmp", "w");
	if (!file) return;
	fprintf(file, "%s %s %s\n", state, job_action, job_id); fclose(file);
	rename("/run/odr/job.state.tmp", "/run/odr/job.state");
}

static void status(void)
{
	char value[128], state[32] = "idle", action[32] = "", id[33] = "";
	if (line("/run/odr/job.state", value, sizeof(value))) sscanf(value, "%31s %31s %32s", state, action, id);
	if(!strcmp(state,"running")&&!strcmp(action,"boot")&&!access("/run/odr/reboot-pending",F_OK))strcpy(state,"rebooting");
	if(!strcmp(state,"running") || !strcmp(state,"uploading")) {
		int lock=open("/run/odr/api.lock",O_RDWR|O_CLOEXEC|O_NOFOLLOW);
		if(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB))snprintf(state,sizeof(state),"failed");
		if(lock>=0)close(lock);
	}
	header("200 OK"); fputs("{\"state\":", stdout); json(state);
	fputs(",\"id\":", stdout); json(id); fputs(",\"action\":", stdout); json(action);
	char target_id[33],target[64];FILE *destination=fopen("/run/odr/job.target","r");
	if(destination && fscanf(destination,"%32s %63s",target_id,target)==2 && !strcmp(target_id,id) && strspn(target,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==strlen(target)) {
		fputs(",\"target\":",stdout);json(target);
	}
	if(destination)fclose(destination);
	char progress_id[33],phase[24];unsigned long long done,total,elapsed;
	FILE *progress=fopen("/run/odr/job.progress","r");
	if(progress && fscanf(progress,"%32s %23s %llu %llu %llu",progress_id,phase,&done,&total,&elapsed)==5 && !strcmp(progress_id,id) && strspn(phase,"abcdefghijklmnopqrstuvwxyz")==strlen(phase)) {
		fputs(",\"progress\":{\"phase\":",stdout);json(phase);
		printf(",\"doneBytes\":%llu,\"totalBytes\":%llu,\"elapsedMs\":%llu}",done,total,elapsed);
	}
	if(progress)fclose(progress);
	fputs(",\"log\":", stdout);
	char log[16385] = ""; FILE *file = fopen("/run/odr/job.log", "r");
	if (file) { if (!fseek(file, 0, SEEK_END)) { long n = ftell(file); fseek(file, n > 16384 ? n - 16384 : 0, SEEK_SET); size_t count = fread(log, 1, sizeof(log) - 1, file); log[count] = 0; } fclose(file); }
	json(log); puts("}");
}

static int catalogue(const char *model,bool refresh,struct odr_ota_entry entries[ODR_OTA_MAX],char message[256])
{
	char cached[128];snprintf(cached,sizeof(cached),"/run/odr/catalog-%s",model);
	if(refresh) {
		char base[1024],url[2048],directory[]="/run/odr/catalog-XXXXXX",download[128];
		if(!line("/etc/odr-ota-base",base,sizeof(base)))snprintf(base,sizeof(base),"https://raw.githubusercontent.com/oe-alliance/bootmenu/master");
		snprintf(url,sizeof(url),"%s/dream%s/images",base,model);
		if(!mkdtemp(directory)){snprintf(message,256,"Cannot prepare catalogue download");return -1;}
		snprintf(download,sizeof(download),"%s/download",directory);
		bool ok=odr_http_download(url,download,65536,message,256);
		if(ok && rename(download,cached)){snprintf(message,256,"Cannot retain OTA catalogue");ok=false;}
		unlink(download);rmdir(directory);if(!ok)return -1;
	}
	FILE *file=fopen(cached,"r");if(!file){snprintf(message,256,"Reload the OTA catalogue before selecting an image");return -1;}
	char *data=malloc(65537);if(!data){fclose(file);return -1;}
	size_t size=fread(data,1,65537,file);bool ok=!ferror(file);fclose(file);
	int count=ok?odr_ota_parse(data,size,entries,message,256):-1;free(data);return count;
}

static void catalogue_response(void)
{
	char model[16],message[256]="Cannot read the OTA catalogue";struct odr_ota_entry entries[ODR_OTA_MAX];
	if(!odr_device_model(model)){error("409 Conflict","Cannot identify the receiver model");return;}
	mkdir("/run/odr",0700);int count=catalogue(model,true,entries,message);
	if(count<0){error("502 Bad Gateway",message);return;}
	header("200 OK");fputs("{\"entries\":[",stdout);
	for(int i=0;i<count;i++) {
		if(i)putchar(',');
		fputs("{\"id\":",stdout);json(entries[i].id);fputs(",\"name\":",stdout);json(entries[i].name);putchar('}');
	}
	puts("]}");
}

static void image_response(void)
{
	struct odr_image image;
	header("200 OK");
	if(!odr_image_current(&image)){puts("{\"image\":null}");return;}
	fputs("{\"image\":{\"state\":\"ready\",\"id\":",stdout);json(image.id);fputs(",\"name\":",stdout);json(image.name);
	fputs(",\"profile\":",stdout);json(image.profile);printf(",\"models\":[\"dream%s\"],\"expandedBytes\":%llu}}\n",image.model,(unsigned long long)image.expanded);
}

static bool recovery_device(char path[128])
{
	char profile[32];
	if (!line("/run/odr/boot-profile", profile, sizeof(profile)) || strcmp(profile, "internal")) return false;
	DIR *dir = opendir("/sys/class/block"); struct dirent *entry; bool found = false, duplicate = false;
	while (dir && (entry = readdir(dir))) {
		unsigned int index, part; char extra, file[256], value[256];
		if (sscanf(entry->d_name, "mmcblk%up%u%c", &index, &part, &extra) != 2) continue;
		snprintf(file, sizeof(file), "/sys/class/block/mmcblk%u/device/type", index);
		if (!line(file, value, sizeof(value)) || strcmp(value, "MMC")) continue;
		snprintf(file, sizeof(file), "/sys/class/block/mmcblk%up%u/uevent", index, part);
		FILE *f = fopen(file, "r");
		while (f && fgets(value, sizeof(value), f)) if (!strcmp(value, "PARTNAME=recovery\n")) {
			if (found) duplicate = true;
			found = true; snprintf(path, 128, "/dev/mmcblk%up%u", index, part);
		}
		if (f) fclose(f);
	}
	if (!dir) return false;
	closedir(dir);
	if (found) return !duplicate;
	/* Dream MPT exposes named nodes, not GPT partition labels. Use the
	 * same read-only layout and device-identity check as the Legacy flasher. */
	char *verify[] = {"/usr/sbin/odr-boot-slot", "--internal-legacy", NULL};
	if (run(verify, true)) return false;
	strcpy(path, "/dev/recovery");
	return true;
}

static int firmware_catalogue(const char *model,bool refresh,bool rescue,struct odr_firmware entries[ODR_FIRMWARE_MAX],char message[256])
{
	const char *catalog=rescue?"rescue":"firmware";
	char cached[128];snprintf(cached,sizeof(cached),"/run/odr/%s-catalog-%s",catalog,model);
	if(refresh) {
		char base[1024],url[2048],directory[]="/run/odr/fw-catalog-XXXXXX",download[128];
		if(!line("/etc/odr-ota-base",base,sizeof(base)))snprintf(base,sizeof(base),"https://raw.githubusercontent.com/oe-alliance/bootmenu/master");
		snprintf(url,sizeof(url),"%s/dream%s/%s",base,model,catalog);
		if(!mkdtemp(directory)){snprintf(message,256,"Cannot prepare firmware catalogue download");return -1;}
		snprintf(download,sizeof(download),"%s/download",directory);
		bool ok=odr_http_download(url,download,16384,message,256);
		if(ok && rename(download,cached)){snprintf(message,256,"Cannot retain firmware catalogue");ok=false;}
		unlink(download);rmdir(directory);if(!ok)return -1;
	}
	FILE *file=fopen(cached,"r");
	if(!file){snprintf(message,256,"Reload the firmware catalogue before selecting an update");return -1;}
	char text[16385];size_t size=fread(text,1,sizeof(text),file);bool ok=!ferror(file);fclose(file);
	return ok?(rescue?odr_recovery_parse:odr_firmware_parse)(text,size,entries,message,256):-1;
}

static void firmware_json(const struct odr_firmware *entry)
{
	fputs("{\"id\":",stdout);json(entry->id);fputs(",\"type\":",stdout);json(entry->type);
	fputs(",\"version\":",stdout);json(entry->version);fputs(",\"sha256\":",stdout);json(entry->sha256);
	printf(",\"bytes\":%llu}",(unsigned long long)entry->bytes);
}

static void firmware_response(bool rescue)
{
	char model[16],message[256]="Cannot read firmware catalogue";struct odr_firmware entries[ODR_FIRMWARE_MAX];
	if(!standalone() || !odr_device_model(model)){error("403 Forbidden","Firmware downloads require a known receiver in rescue mode");return;}
	int count=firmware_catalogue(model,true,rescue,entries,message);
	if(count<0){error("502 Bad Gateway",message);return;}
	header("200 OK");fputs("{\"entries\":[",stdout);
	for(int i=0;i<count;i++){if(i)putchar(',');firmware_json(&entries[i]);}
	putchar(']');
	if(rescue){
		int fd=odr_rescue_open(NULL,false);
		printf(",\"internalAvailable\":%s,\"installed\":%s",fd<0?"false":"true",odr_rescue_same(fd,&entries[0])?"true":"false");
		if(fd>=0)close(fd);
	}
	puts("}");
}

static bool firmware_ready(struct odr_firmware *entry,char model[16])
{
	memset(entry,0,sizeof(*entry));FILE *file=fopen("/run/odr/firmware.ready","r");
	unsigned long long bytes=0;
	bool ok=file && fscanf(file,"%40s %15s %23s %31s %llu %64s",entry->id,model,entry->type,entry->version,&bytes,entry->sha256)==6;
	if(file)fclose(file);
	entry->bytes=bytes;
	return ok && strlen(entry->id)==40 && strspn(entry->id,"0123456789abcdef")==40 &&
	       (!strcmp(model,"one") || !strcmp(model,"two")) &&
	       (!strcmp(entry->type,"bootloader") || !strcmp(entry->type,"frontprocessor") || !strcmp(entry->type,"rescue")) &&
	       bytes>=1024 && bytes<=(!strcmp(entry->type,"rescue")?32U:4U)*1024*1024 && strlen(entry->sha256)==64 && strspn(entry->sha256,"0123456789abcdef")==64 &&
	       odr_firmware_checksum("/run/odr/firmware.bin",entry);
}

static void firmware_ready_response(void)
{
	struct odr_firmware entry;char model[16],actual[16];
	if(!firmware_ready(&entry,model) || !odr_device_model(actual) || strcmp(model,actual)){error("404 Not Found","No checked firmware is ready");return;}
	header("200 OK");fputs("{\"firmware\":",stdout);firmware_json(&entry);puts("}");
}

static int firmware_worker(const char *action,const char *target,const char *cid)
{
	char model[16],message[256]="Firmware operation failed";
	if(!odr_device_model(model))return 1;
	bool rescue=!strncmp(action,"rescue-",7);
	if(!strcmp(action,"firmware-download") || !strcmp(action,"rescue-download")) {
		struct odr_firmware entries[ODR_FIRMWARE_MAX];int count=firmware_catalogue(model,false,rescue,entries,message);
		if(count<0){puts(message);return 1;}
		const struct odr_firmware *entry=NULL;
		for(int i=0;i<count;i++)if(!strcmp(entries[i].id,target))entry=&entries[i];
		if(!entry){puts("The selected firmware is no longer in the catalogue. Reload it.");return 1;}
		char directory[]="/run/odr/fw-download-XXXXXX",file[128];
		if(!mkdtemp(directory))return 1;
		snprintf(file,sizeof(file),"%s/payload",directory);
		if(!strcmp(entry->type,"bootloader"))printf("Downloading original Dreambox U-Boot for Dreambox %s...\n",model);
		else printf("Downloading %s %s for Dreambox %s...\n",entry->type,entry->version,model);
		bool ok=odr_http_download(entry->url,file,entry->bytes,message,sizeof(message));
		if(ok) {
			struct odr_progress progress;odr_progress_begin(&progress,"firmwarecheck",0);
			ok=odr_firmware_checksum(file,entry);
			if(!ok)snprintf(message,sizeof(message),"Firmware size or SHA-256 does not match the catalogue");
		}
		if(ok && rescue){
			ok=odr_rescue_image(file,model,"/usr/share/odr/vendor",entry);
			if(!ok)snprintf(message,sizeof(message),"Not a compatible internal ODR boot image for this receiver");
		}
		if(ok && !rescue) {
			bool boot=!strcmp(entry->type,"bootloader");
			char *check[]={boot?"/usr/sbin/odr-firmware-boot":"/usr/sbin/odr-nrf52",boot?"--check-image":"--check",file,model,NULL};
			ok=run(check,false)==0;
			if(!ok)snprintf(message,sizeof(message),"Firmware is not supported for this receiver by this rescue version");
		}
		if(ok && rename(file,"/run/odr/firmware.bin"))ok=false;
		if(ok) {
			FILE *meta=fopen("/run/odr/firmware.ready.tmp","w");
			ok=meta && fprintf(meta,"%s %s %s %s %llu %s\n",entry->id,model,entry->type,entry->version,(unsigned long long)entry->bytes,entry->sha256)>0;
			if(meta && fclose(meta))ok=false;
			if(ok && rename("/run/odr/firmware.ready.tmp","/run/odr/firmware.ready"))ok=false;
		}
		unlink(file);rmdir(directory);
		puts(ok?"Firmware downloaded and checked. Review the result in the web interface.":message);
		return ok?0:1;
	}
	struct odr_firmware entry;char pending_model[16];
	if(!firmware_ready(&entry,pending_model) || strcmp(entry.id,target) || strcmp(model,pending_model) || rescue!=(!strcmp(entry.type,"rescue"))) {
		puts("The checked firmware is missing, changed or belongs to another receiver.");return 1;
	}
	if(rescue){
		int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
		if(lock<0 || flock(lock,LOCK_EX|LOCK_NB) || !access("/run/odr/reboot-pending",F_OK)){if(lock>=0)close(lock);puts("Another operation is active.");return 1;}
		const char *file="/run/odr/firmware.bin";
		struct odr_firmware current[ODR_FIRMWARE_MAX];
		bool ok=firmware_catalogue(model,false,true,current,message)==1 && !strcmp(current[0].id,entry.id) &&
		        odr_rescue_image(file,model,"/usr/share/odr/vendor",&entry);
		int source=ok?open(file,O_RDONLY|O_CLOEXEC|O_NOFOLLOW):-1;
		int out=source>=0?odr_rescue_open(cid,true):-1;
		ok=out>=0 && odr_rescue_replace(out,source,entry.bytes,entry.sha256);
		if(out>=0)close(out);
		if(source>=0)close(source);
		close(lock);
		puts(ok?"Internal ODR verified. The installed build will run the next time you start internal rescue.":"Cannot update internal ODR. Check the eMMC, layout and downloaded image.");
		return ok?0:1;
	}
	struct odr_progress progress;odr_progress_begin(&progress,"firmwarewrite",0);
	bool boot=!strcmp(entry.type,"bootloader");
	char *args[]={boot?"/usr/sbin/odr-firmware-boot":"/usr/sbin/odr-nrf52",boot?"--update":"--program","/run/odr/firmware.bin",boot?(char *)cid:model,"--confirmed",NULL};
	return run(args,false);
}

static bool recovery_download(const char *model,const char *directory,const char *output)
{
	char base[1024],url[2048],catalogue[256],payload[256],text[16385],message[256];
	if(!line("/etc/odr-ota-base",base,sizeof(base)))return false;
	snprintf(url,sizeof(url),"%s/dream%s/rescue",base,model);
	snprintf(catalogue,sizeof(catalogue),"%s/catalogue",directory);
	snprintf(payload,sizeof(payload),"%s/download.bootimg",directory);
	puts("Loading the ODR recovery catalogue...");
	bool ok=odr_http_download(url,catalogue,16384,message,sizeof(message));
	struct odr_firmware entries[ODR_FIRMWARE_MAX];
	if(ok) {
		FILE *file=fopen(catalogue,"r");size_t size=file?fread(text,1,sizeof(text),file):0;
		ok=file && !ferror(file) && odr_recovery_parse(text,size,entries,message,sizeof(message))==1;
		if(file)fclose(file);
	}
	if(ok){puts("Downloading and checking ODR for the Recovery SD...");ok=odr_http_download(entries[0].url,payload,entries[0].bytes,message,sizeof(message)) && odr_firmware_checksum(payload,&entries[0]);}
	if(ok){char *prepare[]={"/usr/sbin/odr-sd-card","--prepare-recovery",payload,(char *)model,(char *)output,NULL};ok=!run(prepare,false);}
	if(!ok)puts("No compatible ODR recovery payload could be loaded. Check the model-specific rescue catalogue and download.");
	unlink(catalogue);unlink(payload);return ok;
}

/* The SD initramfs stays in RAM when the card is removed. Only offer the
 * warm reboot after this session completed a migration on the same eMMC. */
static bool restart_ready(void)
{
	char cid[65],current[65],profile[24];
	return line("/run/odr/boot-profile",profile,sizeof(profile)) && !strcmp(profile,"sd-recovery") &&
	       line("/run/odr/migrated-cid",cid,sizeof(cid)) && strlen(cid)==32 &&
	       line("/sys/block/mmcblk0/device/cid",current,sizeof(current)) && !strcmp(cid,current);
}

static const char *restart_blocker(void)
{
	if(!restart_ready())return "Restart is available after a completed conversion from this Recovery SD.";
	char card[32];
	if(!line("/run/odr/recovery-card",card,sizeof(card)) || strcmp(card,"mmcblk1"))
		return "Cannot identify the Recovery SD reader.";
	if(!access("/sys/class/block/mmcblk1",F_OK) || errno!=ENOENT)
		return "Remove the Recovery SD, wait a moment, then try again.";
	return NULL;
}

static int wifi_apply(const char *target)
{
	unlink("/run/odr/wifi-result");
	FILE *file = fopen("/run/odr/wifi-request.next", "w");
	if (!file) { puts("The Wi-Fi service is not running."); return 1; }
	bool written = fprintf(file, "%s\n%s\n%s\n", target, wifi_ssid, wifi_psk) > 0;
	if (fclose(file) || !written) { unlink("/run/odr/wifi-request.next"); puts("Cannot send the Wi-Fi request."); return 1; }
	if (rename("/run/odr/wifi-request.next", "/run/odr/wifi-request")) { puts("Cannot send the Wi-Fi request."); return 1; }
	/* Association and DHCP may take 45 seconds; a failed attempt restores the
	 * hotspot, so allow for both before giving up. */
	for (int attempt = 0; attempt < 90; attempt++) {
		usleep(1000000);
		FILE *result = fopen("/run/odr/wifi-result", "r");
		if (!result) continue;
		char state[8] = "", message[200] = "";
		bool ok = fgets(state, sizeof(state), result) != NULL && fgets(message, sizeof(message), result) != NULL;
		fclose(result);
		unlink("/run/odr/wifi-result");
		if (!ok) { puts("The Wi-Fi service returned an invalid answer."); return 1; }
		state[strcspn(state, "\r\n")] = 0; message[strcspn(message, "\r\n")] = 0;
		puts(message);
		return strcmp(state, "ok") ? 1 : 0;
	}
	puts("The Wi-Fi service did not answer in time.");
	return 1;
}

static void worker(const char *action, const char *target, const char *cid, const char *kind)
{
	int result = 1;
	if (!strcmp(action, "remote")) {
		result = remote_send(target);
	} else if (!strcmp(action, "shutdown")) {
		char profile[32];
		if (!line("/run/odr/boot-profile", profile, sizeof(profile)) || strcmp(profile, "sd-recovery")) {
			puts("Shutdown is available only from the Recovery SD.");
		} else {
			puts("Powering off. Wait for the receiver to stop, then remove the Recovery SD.");
			sync();
			char *args[] = {"/sbin/poweroff", NULL};
			result = run(args, false);
		}
	} else if (!strcmp(action, "network-test")) {
		result = network_test(target);
	} else if (!strncmp(action, "library-", 8)) {
		char source[128];
		if (!strcmp(action, "library-save")) {
			snprintf(source, sizeof(source), "/run/odr/image-%s", target);
			char *args[] = {"/usr/sbin/odr-library", "--save", source, NULL};
			result = run(args, false);
		} else if (!strcmp(action, "library-use")) {
			char *args[] = {"/usr/sbin/odr-library", "--use", (char *)target, NULL};
			result = run(args, false);
		} else if (!strcmp(action, "library-delete")) {
			char *args[] = {"/usr/sbin/odr-library", "--delete", (char *)target, NULL};
			result = run(args, false);
		} else puts("Unknown image library action.");
	} else if (!strcmp(action, "backup-library-delete")) {
		char *args[] = {"/usr/sbin/odr-library", "--backup-delete", (char *)target, NULL};
		result = run(args, false);
	} else if (!strcmp(action, "backup-restore")) {
		const char *archive = "/run/odr/restore.tar.gz";
		unlink(archive);
		char *export[] = {"/usr/sbin/odr-library", "--backup-export", (char *)target, (char *)archive, NULL};
		if (run(export, false)) { puts("The saved backup could not be exported."); result = 1; }
		else {
			char *restore[] = {"/usr/sbin/odr-restore", "--restore", (char *)archive, restore_slot, (char *)cid, restore_kind, "--confirmed", NULL};
			result = run(restore, false);
		}
		unlink(archive);
		char meta[128];
		snprintf(meta, sizeof(meta), "%s.meta", archive);
		unlink(meta);
	} else if (!strcmp(action, "menu-save")) {
		const char *path = "/run/odr/menu-edit.input";
		int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
		size_t length = strlen(menu_text);
		bool written = fd >= 0 && write(fd, menu_text, length) == (ssize_t)length;
		if (fd >= 0 && close(fd)) written = false;
		if (!written) { puts("Cannot stage the edited boot menu."); }
		else {
			char *args[] = {"/usr/sbin/odr-menu-edit", "--apply", (char *)cid, (char *)path, NULL};
			result = run(args, false);
		}
		unlink(path);
	} else if (!strcmp(action, "wifi")) {
		result = wifi_apply(target);
	} else if (!strcmp(action, "network")) {
		puts("Applying Ethernet settings. The connection may briefly drop..."); sleep(2);
		char *args[] = {"/usr/sbin/odr-network", "--set", (char *)target, NULL};
		result = run(args, false);
	} else if (!strcmp(action,"boot") && (!strcmp(target,"internal-rescue") || !strcmp(target,"normal-restart"))) {
		bool normal=!strcmp(target,"normal-restart");
		int lock=open("/run/odr/job.lock",O_CREAT|O_RDWR|O_NOFOLLOW|O_CLOEXEC,0600);
		const char *why=normal?NULL:restart_blocker();
		if(why)puts(why);
		else if(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB)){
			int pending=open("/run/odr/reboot-pending",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
			if(pending>=0){
				close(pending);sync();
				char *args[]={normal?"/sbin/reboot":"/usr/sbin/to-the-rescue",NULL};result=run(args,false);
				if(result)unlink("/run/odr/reboot-pending");
			}
		}
		if(lock>=0)close(lock);
	} else if (!strcmp(action, "boot")) {
		puts("Starting the selected image. Checking its boot target and kernel...");
		char *args[] = {"/usr/sbin/odr-boot-slot", "--boot", (char *)target, NULL};
		result = run(args, false);
	} else if (!strcmp(action, "sd")) {
		char model[16], source[128], directory[] = "/run/odr/sd-XXXXXX", rescue[256], image[256];
		bool staged=!access("/run/odr/recovery.bootimg",R_OK),online=!strcmp(kind,"recovery-online");
		if (odr_device_model(model) && mkdtemp(directory)) {
			snprintf(rescue, sizeof(rescue), "%s/rescue.bootimg", directory);
			snprintf(image, sizeof(image), "%s/card.img", directory);
			char installed[256];snprintf(installed,sizeof(installed),"%s/installed.bootimg",directory);
			char *extract[] = {"/usr/sbin/odr-sd-card", "--extract-rescue", source, installed, model, NULL};
			char *prepare[]={"/usr/sbin/odr-sd-card","--prepare-recovery","/run/odr/recovery.bootimg",model,rescue,NULL};
			char *build[] = {"/usr/sbin/odr-sd-card", "--image", model, "recovery", rescue, "/usr/share/odr/vendor", image, NULL};
			char *write[] = {"/usr/sbin/odr-sd-card", "--write", image, (char *)target, (char *)cid, NULL};
			puts("Preparing the model-specific Recovery SD with ODR...");
			bool prepared=!online && staged && !run(prepare,false);
			if(!prepared && !online && recovery_device(source)) {
				unlink(rescue);
				prepare[2]=installed;
				prepared=!run(extract,false) && !run(prepare,false);
			}
			if(!prepared){unlink(rescue);prepared=recovery_download(model,directory,rescue);}
			if(prepared && !run(build,false))result=run(write,false);
			unlink(installed);unlink(rescue); unlink(image); rmdir(directory);
		}
	} else if(!strcmp(action,"legacy-check") || !strcmp(action,"restore-legacy")){
		bool check=!strcmp(action,"legacy-check");
		char *args[]={"/usr/sbin/odr-gpt",check?"--check-legacy":"--restore-legacy",(char *)cid,NULL};
		unlink("/run/odr/legacy-checked");result=run(args,false);
		if(!result){
			FILE *marker=fopen(check?"/run/odr/legacy-checked":"/run/odr/migrated-cid","w");
			if(!marker)result=1;
			else{if(fprintf(marker,"%s\n",cid)<0)result=1;if(fclose(marker))result=1;}
			if(!check)unlink("/run/odr/legacy-service");
		}
	} else if(!strcmp(action,"migrate")) {
		char *args[]={"/usr/sbin/odr-gpt","--apply",(char *)cid,(char *)kind,NULL};
		result=run(args,false);
		if(!result){FILE *marker=fopen("/run/odr/migrated-cid","w");if(marker){fprintf(marker,"%s\n",cid);fclose(marker);}}
	} else if(!strcmp(action,"menu-preview") || !strcmp(action,"menu-repair")) {
		char *args[]={"/usr/sbin/odr-boot-slot",!strcmp(action,"menu-preview")?"--preview-menu":"--repair-menu",(char *)cid,NULL};result=run(args,false);
	} else if(!strncmp(action,"system-",7)) {
		char number[]={kind[0],0};
		char *args[]={"/usr/sbin/odr-system-sd",(char *)action+7,(char *)target,(char *)cid,number,(char *)kind+2,NULL};
		result=run(args,false);
	} else if(!strcmp(action,"slot-image")) {
		char model[16],path[192],limit[32];struct odr_image im={0};
		if(odr_device_model(model) && odr_image_begin(&im,"Copy of installed image")){
			snprintf(path,sizeof(path),"%s/input",im.directory);snprintf(limit,sizeof(limit),"%llu",(unsigned long long)odr_image_limit());
			char *args[]={"/usr/sbin/odr-backup","--slot",(char *)target,"image",path,limit,NULL};
			if(!run(args,false) && odr_image_prepare(&im,model))result=0;
			if(result)odr_image_discard(&im);
		}
	} else if(!strcmp(action,"backup")) {
		char directory[128],output[160],limit[32],name_path[160],name[ODR_BACKUP_NAME_SIZE],model[16];
		struct odr_state inventory;odr_inventory(&inventory,"");const struct odr_slot *slot=NULL;
		for(size_t i=0;i<inventory.count;i++)if(!strcmp(inventory.slots[i].device,target))slot=&inventory.slots[i];
		if(!slot || !odr_device_model(model) || !odr_backup_name(name,model,slot->number,slot->label,kind,time(NULL))) {
			puts("Cannot identify the backup model and slot");job_state("failed");return;
		}
		char previous[33];
		if(line("/run/odr/backup.ready",previous,sizeof(previous)) && strlen(previous)==32 && strspn(previous,"0123456789abcdef")==32) {
			snprintf(directory,sizeof(directory),"/run/odr/backup-%s",previous);
			snprintf(output,sizeof(output),"%s/backup.tar.gz",directory);unlink(output);rmdir(directory);
			snprintf(name_path,sizeof(name_path),"%s/name",directory);unlink(name_path);rmdir(directory);
		}
		unlink("/run/odr/backup.ready");
		snprintf(directory,sizeof(directory),"/run/odr/backup-%s",job_id);
		snprintf(output,sizeof(output),"%s/backup.tar.gz",directory);
		snprintf(limit,sizeof(limit),"%llu",(unsigned long long)odr_image_limit());
		if(!mkdir(directory,0700)) {
			char *args[]={"/usr/sbin/odr-backup","--slot",(char *)target,(char *)kind,output,limit,NULL};
			result=run(args,false);
			if(result){unlink(output);rmdir(directory);}
			else {
				snprintf(name_path,sizeof(name_path),"%s/name",directory);FILE *named=fopen(name_path,"wx");
				if(named){fprintf(named,"%s\n",name);fclose(named);}
				FILE *ready=fopen("/run/odr/backup.ready","w");
				if(!ready || fprintf(ready,"%s\n",job_id)<0)result=1;
				if(ready && fclose(ready))result=1;
				if(!result)puts("Backup ready. Download it to your computer before restarting the receiver.");
				if(!result){
					char *save[]={"/usr/sbin/odr-library","--backup-save",directory,(char *)kind,(char *)target,NULL};
					if(run(save,false))puts("Warning: the backup was created but could not be saved to the backup library.");
				}
			}
		}
	} else if(!strcmp(action,"rescue-download") || !strcmp(action,"rescue-update") || !strcmp(action,"firmware-download") || !strcmp(action,"firmware-update")) {
		result=firmware_worker(action,target,cid);
	} else if(!strcmp(action,"prepare")) {
		char model[16];puts("Checking the uploaded archive, model and kernel...");
		if(odr_device_model(model) && odr_image_prepare(&uploaded_image,model))result=0;
		if(result)odr_image_discard(&uploaded_image);
	} else if(!strcmp(action,"download")) {
		char model[16],message[256]="Cannot identify an OTA image";struct odr_ota_entry entries[ODR_OTA_MAX];struct odr_image image={0};
		int count=odr_device_model(model)?catalogue(model,false,entries,message):-1;
		for(int i=0;i<count;i++)if(!strcmp(entries[i].id,target)) {
			if(odr_image_begin(&image,entries[i].name)) {
				char input[256];snprintf(input,sizeof(input),"%s/input",image.directory);
				printf("Downloading %s for Dreambox %s over HTTPS...\n",entries[i].name,model);
				if(odr_http_download(entries[i].url,input,odr_image_limit(),message,sizeof(message))) {
					puts("Download complete. Checking archive contents, model and kernel...");
					if(odr_image_prepare(&image,model))result=0;
				}
			}
			break;
		}
		if(result){puts(message);odr_image_discard(&image);}
	}
	else if(!strcmp(action,"flash")) {
		char *args[]={"/usr/sbin/odr-image-install","--flash",(char *)kind,(char *)target,(char *)cid,"--confirmed",NULL};
		result=run(args,false);
	}
	if (result) puts("The operation failed. Review the details above before trying again.");
	else puts("Operation completed.");
	const char *final_state = result ? "failed" : !strcmp(action, "boot") ? "rebooting" : "complete";
	if (strcmp(action, "remote") && strcmp(action, "network-test")) {
		const char *history_target = !strcmp(action, "backup-restore") ? restore_slot : target;
		char *history[] = {"/usr/sbin/odr-history", "--save", job_id, (char *)action, (char *)final_state, (char *)history_target, NULL};
		run(history, true);
	}
	job_state(final_state);
}

static void backup_file(const char *query)
{
	char id[33],current[33];
	if(!field(query,"id",id,sizeof(id)) || strlen(id)!=32 || strspn(id,"0123456789abcdef")!=32 ||
	   !line("/run/odr/backup.ready",current,sizeof(current)) || strcmp(id,current)) {error("404 Not Found","No completed backup is available for this operation");return;}
	char path[160];snprintf(path,sizeof(path),"/run/odr/backup-%s/backup.tar.gz",id);
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);struct stat st;
	if(fd<0 || fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<=0) {if(fd>=0)close(fd);error("404 Not Found","The backup is no longer available");return;}
	char name[ODR_BACKUP_NAME_SIZE];snprintf(path,sizeof(path),"/run/odr/backup-%s/name",id);
	if(!line(path,name,sizeof(name)) || !*name || strspn(name,"abcdefghijklmnopqrstuvwxyz0123456789.-Z")!=strlen(name))snprintf(name,sizeof(name),"odr-backup-%s.tar.gz",id);
	printf("Status: 200 OK\r\nContent-Type: application/gzip\r\nContent-Length: %llu\r\nContent-Disposition: attachment; filename=\"%s\"\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n",(unsigned long long)st.st_size,name);
	char buffer[65536];
	for(;;){ssize_t n=read(fd,buffer,sizeof(buffer));if(n<0 && errno==EINTR)continue;if(n<=0)break;if(fwrite(buffer,1,(size_t)n,stdout)!=(size_t)n)break;}
	close(fd);
}

int main(void)
{
	const char *method = getenv("REQUEST_METHOD"), *query = getenv("QUERY_STRING");
	if (!method) method = "GET";
	if (!query) query = "";
	char action[32] = "overview";
	if (*query && !field(query, "action", action, sizeof(action))) return error("400 Bad Request", "Invalid action");
	if (!strcmp(method, "GET")) {
		if (!strcmp(action,"storage-check")) return storage_check();
		if (!strcmp(action, "overview")) { overview(); return 0; }
		if (!strcmp(action, "status")) { status(); return 0; }
		if (!strcmp(action, "catalog")) { catalogue_response(); return 0; }
		if (!strcmp(action, "image")) { image_response(); return 0; }
		if (!strcmp(action, "firmware-catalog") || !strcmp(action,"rescue-catalog")) { firmware_response(!strcmp(action,"rescue-catalog")); return 0; }
		if (!strcmp(action, "firmware-ready")) { firmware_ready_response(); return 0; }
		if (!strcmp(action, "support")) { support_response(); return 0; }
		if (!strcmp(action, "support-file")) { support_file(query); return 0; }
		if (!strcmp(action, "menu")) { menu_response(); return 0; }
		if (!strcmp(action, "library")) { library_response(); return 0; }
		if (!strcmp(action, "backup-library")) { backup_library_response(); return 0; }
		if (!strcmp(action, "backup-library-file")) { backup_library_file(query); return 0; }
		if (!strcmp(action, "history")) { history_response(); return 0; }
		if (!strcmp(action, "screenshot")) return screenshot_response();
		if (!strcmp(action, "backup-file")) { backup_file(query); return 0; }
		return error("405 Method Not Allowed", "This action requires confirmation");
	}
	if (strcmp(method, "POST")) return error("405 Method Not Allowed", "Method not supported");
	char csrf[65]; const char *received = getenv("HTTP_X_ODR_TOKEN"), *type = getenv("CONTENT_TYPE"), *length = getenv("CONTENT_LENGTH");
	if (!standalone() || !token(csrf) || !received || strcmp(received, csrf)) return error("403 Forbidden", "The rescue session is invalid. Reload this page.");
	if (!type || !length || !*length || strlen(length)>12 || strspn(length, "0123456789") != strlen(length)) return error("400 Bad Request", "Invalid request format");
	unsigned long long count=strtoull(length,NULL,10);char body[65537];bool upload=!strcmp(action,"upload");
	char target[64]="",cid[64]="",kind[32]="",confirmed[16],slot[64]="",backup_kind[16]="";
	if(upload) {
		if(strcmp(type,"application/octet-stream") || !count || count>768ULL*1024*1024)return error("413 Content Too Large","Unsupported upload type or size");
		snprintf(action,sizeof(action),"prepare");
	} else {
		if(strcmp(type,"application/x-www-form-urlencoded") || !count || count>=sizeof(body) || fread(body,1,(size_t)count,stdin)!=count || memchr(body,0,(size_t)count))return error("400 Bad Request","Invalid request body");
		body[count]=0;
		if(!field(body,"action",action,sizeof(action)) || !field(body,"target",target,sizeof(target)) || !field(body,"confirmed",confirmed,sizeof(confirmed)) || strcmp(confirmed,"yes"))return error("400 Bad Request","Select a destination and confirm the action");
		bool system=!strcmp(action,"system-create") || !strcmp(action,"system-install") || !strcmp(action,"system-select");
		if(system){
			char num[4],im[12]="-",erase[12];bool choose=!strcmp(action,"system-select");
			if(!field(body,"cid",cid,sizeof(cid)) || strlen(cid)!=32 || strspn(cid,"0123456789abcdef")!=32 || !field(body,"number",num,sizeof(num)) || strlen(num)!=1 || num[0]<'1' || num[0]>'8' || (!choose && (!field(body,"image",im,sizeof(im)) || strlen(im)!=6 || strspn(im,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")!=6 || !field(body,"erase",erase,sizeof(erase)) || strcmp(erase,"yes"))))return error("400 Bad Request","Confirm the SD target, checked image and slot");
			snprintf(kind,sizeof(kind),"%s:%s",num,im);
		}
		bool menu=!strcmp(action,"menu-preview") || !strcmp(action,"menu-repair");
		if(menu && (strcmp(target,"mmcblk0") || !field(body,"cid",cid,sizeof(cid)) || strlen(cid)!=32 || strspn(cid,"0123456789abcdef")!=32))return error("400 Bad Request","Select the internal GPT device");
		bool menu_edit=!strcmp(action,"menu-save");
		if(menu_edit && (strcmp(target,"mmcblk0") || !field(body,"cid",cid,sizeof(cid)) || strlen(cid)!=32 || strspn(cid,"0123456789abcdef")!=32))return error("400 Bad Request","Select the internal GPT device");
		if(menu_edit && (!field_menu(body,"text",menu_text,sizeof(menu_text)) || !menu_text[0]))return error("400 Bad Request","Enter a boot menu to save");
		if(!menu && !menu_edit && !system && strcmp(action,"slot-image") && strcmp(action,"boot") && strcmp(action,"sd") && strcmp(action,"download") && strcmp(action,"flash") && strcmp(action,"firmware-download") && strcmp(action,"firmware-update") && strcmp(action,"rescue-download") && strcmp(action,"rescue-update") && strcmp(action,"backup") && strcmp(action,"network") && strcmp(action,"wifi") && strcmp(action,"migrate") && strcmp(action,"legacy-check") && strcmp(action,"restore-legacy") && strcmp(action,"remote") && strcmp(action,"network-test") && strcmp(action,"shutdown") && strcmp(action,"library-save") && strcmp(action,"library-use") && strcmp(action,"library-delete") && strcmp(action,"backup-library-delete") && strcmp(action,"backup-restore"))return error("400 Bad Request","Unknown action");
		if(!strcmp(action,"legacy-check") || !strcmp(action,"restore-legacy")){
			char checked[64],erase[16];
			if(strcmp(target,"mmcblk0") || !field(body,"cid",cid,sizeof(cid)) || !odr_service_active(cid))return error("403 Forbidden","Service mode is not active for this Recovery SD and receiver");
			if(!strcmp(action,"restore-legacy") && (!line("/run/odr/legacy-checked",checked,sizeof(checked)) || strcmp(checked,cid) ||
			   !field(body,"erase",erase,sizeof(erase)) || strcmp(erase,"MBR")))return error("409 Conflict","Check the receiver and explicitly confirm Legacy restoration first");
		}
		if(!strcmp(action,"boot") && !strcmp(target,"internal-rescue")){
			const char *why=restart_blocker();if(why)return error("409 Conflict",why);
		}
		if(!strcmp(action,"migrate")){
			char erase[12],profile[32];
			if(!line("/run/odr/boot-profile",profile,sizeof(profile))||strcmp(profile,"sd-recovery"))return error("403 Forbidden","Boot the dedicated Recovery SD first");
			if(strcmp(target,"mmcblk0")||!field(body,"cid",cid,sizeof(cid))||strlen(cid)!=32||strspn(cid,"0123456789abcdef")!=32||
			   !field(body,"slots",kind,sizeof(kind))||strlen(kind)!=1||kind[0]<'1'||kind[0]>'5'||
			   !field(body,"erase",erase,sizeof(erase))||strcmp(erase,"all"))return error("400 Bad Request","Confirm replacement of the internal layout, images and data");
			struct odr_boot_media media;char model[16],fp[32]="";
			if(!odr_device_model(model))return error("409 Conflict","Cannot identify this receiver.");
			const char *why=odr_boot_media_open(&media,model,cid);
			line("/proc/stb/fp/fp_version",fp,sizeof(fp));
			if(!why)why=odr_gpt_firmware_blocker(&media,model,fp);
			odr_boot_media_close(&media);
			if(why)return error("409 Conflict",why);
		}
		if(!strcmp(action,"network") && strcmp(target,"auto") && strcmp(target,"100") && strcmp(target,"1000"))return error("400 Bad Request","Select a supported Ethernet mode");
		if(!strcmp(action,"wifi")){
			if(strcmp(target,"connect") && strcmp(target,"ap") && strcmp(target,"forget"))return error("400 Bad Request","Select a supported Wi-Fi action");
			if(!strcmp(target,"connect") && (!field_text(body,"ssid",wifi_ssid,sizeof(wifi_ssid)) ||
			   !field_text(body,"psk",wifi_psk,sizeof(wifi_psk)) || !wifi_ssid[0] || strlen(wifi_psk)<8))
				return error("400 Bad Request","Enter the network name (1-32 characters) and password (8-63 characters)");
		}
		if(!strcmp(action,"remote") && strcmp(target,"up") && strcmp(target,"down") && strcmp(target,"left") &&
		   strcmp(target,"right") && strcmp(target,"ok") && strcmp(target,"back") && strcmp(target,"info"))
			return error("400 Bad Request","Select a supported remote button");
		if(!strcmp(action,"shutdown") && strcmp(target,"poweroff"))
			return error("400 Bad Request","Confirm shutdown");
		if(!strcmp(action,"network-test") && strcmp(target,"gateway") && strcmp(target,"internet"))
			return error("400 Bad Request","Select a supported network test");
		if((!strcmp(action,"library-save") || !strcmp(action,"library-use") || !strcmp(action,"library-delete")) &&
		   (strlen(target)!=6 || strspn(target,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")!=6))
			return error("400 Bad Request","Select a saved image");
		if(!strcmp(action,"backup-library-delete") && (strlen(target)!=32 || strspn(target,"0123456789abcdef")!=32))
			return error("400 Bad Request","Select a saved backup");
		if(!strcmp(action,"backup-restore")){
			unsigned int index,part;char extra;
			if(strlen(target)!=32 || strspn(target,"0123456789abcdef")!=32 ||
			   !field(body,"cid",cid,sizeof(cid)) || strlen(cid)!=32 || strspn(cid,"0123456789abcdef")!=32 ||
			   !field(body,"slot",slot,sizeof(slot)) || sscanf(slot,"mmcblk%up%u%c",&index,&part,&extra)!=2 || index!=0 || part<5 || part>128 ||
			   !field(body,"backup-kind",backup_kind,sizeof(backup_kind)) || (strcmp(backup_kind,"image") && strcmp(backup_kind,"settings")))
				return error("400 Bad Request","Select the saved backup, destination slot and backup type");
		}
		if(!strcmp(action,"sd") && (!field(body,"cid",cid,sizeof(cid)) || !field(body,"kind",kind,sizeof(kind)) || (strcmp(kind,"recovery") && strcmp(kind,"recovery-online"))))return error("400 Bad Request","Select a recovery card type and card identity");
		if(!strcmp(action,"flash") && (!field(body,"cid",cid,sizeof(cid)) || !field(body,"image",kind,sizeof(kind))))return error("400 Bad Request","Select a checked image and receiver storage identity");
		if((!strcmp(action,"firmware-update") || !strcmp(action,"rescue-update")) && (!field(body,"cid",cid,sizeof(cid)) || strlen(cid)!=32 || strspn(cid,"0123456789abcdef")!=32))return error("400 Bad Request","Confirm receiver storage identity");
		if(!strcmp(action,"backup") && (!field(body,"kind",kind,sizeof(kind)) || (strcmp(kind,"image") && strcmp(kind,"settings"))))return error("400 Bad Request","Select an image or settings backup");
	}
	int lock = open("/run/odr/api.lock", O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) return error("409 Conflict", "A recovery operation is already running");
	if (!access("/run/odr/reboot-pending", F_OK)) { close(lock); return error("409 Conflict", "The box is restarting"); }
	if (!strcmp(action,"network")) {
		char inherited[32];snprintf(inherited,sizeof(inherited),"%d",lock);
		if(setenv("ODR_API_LOCK_FD",inherited,1)){close(lock);return error("500 Internal Server Error","Cannot retain network operation lock");}
	}
	unsigned char random[16];
	if (getrandom(random, sizeof(random), 0) != sizeof(random)) { close(lock); return error("500 Internal Server Error", "Cannot create operation identity"); }
	for (size_t i = 0; i < sizeof(random); i++) snprintf(job_id + 2 * i, 3, "%02x", random[i]);
	snprintf(restore_slot, sizeof(restore_slot), "%s", slot);
	snprintf(restore_kind, sizeof(restore_kind), "%s", backup_kind);
	if(setenv("ODR_JOB_ID",job_id,1)){close(lock);return error("500 Internal Server Error","Cannot prepare operation progress");}
	int destination=open("/run/odr/job.target",O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);
	if(destination<0){close(lock);return error("500 Internal Server Error","Cannot retain operation destination");}
	int saved=dprintf(destination,"%s %s\n",job_id,target);
	if(close(destination) || saved<0){close(lock);return error("500 Internal Server Error","Cannot retain operation destination");}
	snprintf(job_action, sizeof(job_action), "%s", action);
	int input = open("/dev/null", O_RDONLY), log = open("/run/odr/job.log", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
	if (input < 0 || log < 0) {
		if (input >= 0) close(input);
		if (log >= 0) close(log);
		close(lock); return error("500 Internal Server Error", "Cannot prepare the operation log");
	}
	if(upload) {
		job_state("uploading");char message[256]="Cannot receive the uploaded image";
		if(!odr_image_begin(&uploaded_image,"Uploaded image") || !odr_image_receive(&uploaded_image,count,message,sizeof(message))) {
			dprintf(log,"%s\n",message);odr_image_discard(&uploaded_image);job_state("failed");close(input);close(log);close(lock);return error("400 Bad Request",message);
		}
	}
	job_state("running"); fflush(NULL);
	pid_t child = fork();
	if (child < 0) { close(input); close(log); close(lock); job_state("failed"); return error("500 Internal Server Error", "Cannot start the operation"); }
	if (!child) {
		setsid();
		if (dup2(input, 0) < 0 || dup2(log, 1) < 0 || dup2(log, 2) < 0) { job_state("failed"); _exit(1); }
		close(input); close(log);
		setvbuf(stdout, NULL, _IOLBF, 0);
		worker(action, target, cid, kind); close(lock); _exit(0);
	}
	close(input); close(log); close(lock); header("202 Accepted");
	fputs("{\"state\":\"running\",\"id\":", stdout); json(job_id); fputs(",\"action\":", stdout); json(action); fputs(",\"target\":",stdout);json(target);puts("}"); return 0;
}
