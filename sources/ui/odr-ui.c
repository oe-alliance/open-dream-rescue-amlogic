#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "odr-state.h"
#include "odr-render.h"
#include "odr-platform.h"

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--list-inputs")) return odr_list_inputs();
	if (argc >= 2 && !strcmp(argv[1], "--monitor-inputs")) {
		unsigned long seconds = 60;
		if (argc > 3) goto invalid;
		if (argc == 3) {
			if (!*argv[2] || strlen(argv[2]) > 3 || strspn(argv[2], "0123456789") != strlen(argv[2])) goto invalid;
			seconds = strtoul(argv[2], NULL, 10);
			if (!seconds || seconds > 300) goto invalid;
		}
		return odr_monitor_inputs((unsigned int)seconds);
	}
	const char *output = NULL, *root = "", *keys = "", *input = NULL, *interface = NULL;
	bool demo = false, display = false, rescue = false;
	unsigned int web_port = 80;
	enum odr_page page = ODR_HOME;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--help")) {
			puts("ODR native UI " ODR_VERSION "\n"
			     "  recovery-ui-odr --preview NEW_FILE.ppm [--demo | --root FIXTURE]\n"
			     "                  [--page home|slots|install|maintenance|diagnostics|network]\n"
			     "                  [--keys down,right,6,ok,back]\n"
			     "  recovery-ui-odr --test-display [--demo] [--input /dev/input/eventN]\n"
			     "  recovery-ui-odr --rescue  (standalone ODR, explicit confirmed slot start)\n"
			     "  recovery-ui-odr --list-inputs  (read-only, no display takeover)\n"
			     "  recovery-ui-odr --monitor-inputs [SECONDS]  (read-only, default 60, max 300)\n"
			     "  --web-port PORT overrides the displayed HTTP port (default 80).\n"
			     "  --interface NAME selects the network interface for the web address.\n"
			     "--preview renders the actual native UI without accessing display/input devices.\n"
			     "--test-display refuses a running Enigma2; EXIT/ESC/red or SIGINT/SIGTERM exits.\n"
			     "Preview/test-display never start a slot. --rescue uses the guarded odr-boot-slot helper."); return 0;
		} else if (!strcmp(argv[i], "--version")) { puts("ODR Open Dream Rescue native UI " ODR_VERSION); return 0;
		} else if (!strcmp(argv[i], "--demo")) demo = true;
		else if (!strcmp(argv[i], "--test-display")) display = true;
		else if (!strcmp(argv[i], "--rescue")) { rescue = true; display = true; }
		else if (!strcmp(argv[i], "--preview") && i + 1 < argc) output = argv[++i];
		else if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
		else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys = argv[++i];
		else if (!strcmp(argv[i], "--input") && i + 1 < argc) input = argv[++i];
		else if (!strcmp(argv[i], "--interface") && i + 1 < argc) {
			interface = argv[++i];
			if (!*interface || strlen(interface) >= sizeof(((struct odr_state *)0)->web_interface)) goto invalid;
		}
		else if (!strcmp(argv[i], "--web-port") && i + 1 < argc) {
			const char *value = argv[++i];
			if (!*value || strspn(value, "0123456789") != strlen(value) || strlen(value) > 5) goto invalid;
			unsigned long port = strtoul(value, NULL, 10);
			if (!port || port > 65535) goto invalid;
			web_port = (unsigned int)port;
		}
		else if (!strcmp(argv[i], "--page") && i + 1 < argc) {
			const char *names[] = {"home", "slots", "install", "maintenance", "diagnostics", "network"};
			page = ODR_PAGES; i++;
			for (int j = 0; j < ODR_PAGES; j++) if (!strcmp(names[j], argv[i])) page = (enum odr_page)j;
			if (page == ODR_PAGES) goto invalid;
		} else goto invalid;
	}
	if ((output != NULL) == display || (display && (root[0] || keys[0])) || (demo && root[0]) || (input && !display)) goto invalid;
	if (interface && (demo || root[0])) goto invalid;
	if (rescue && (demo || output || root[0] || keys[0] || access("/etc/odr-rescue", R_OK))) goto invalid;
	struct odr_state state;
	if (demo) odr_demo(&state); else odr_inventory(&state, root);
	state.page = page;
	state.rescue = rescue;
	state.web_port = web_port;
	if (interface) odr_network_interface(&state, interface);
	if (odr_replay(&state, keys)) goto invalid;
	if (display) return odr_display_loop(&state, input);
	uint32_t *canvas = calloc(ODR_WIDTH * ODR_HEIGHT, sizeof(*canvas));
	if (!canvas) return 1;
	int result = odr_render(&state, canvas);
	if (!result) result = odr_save_ppm(output, canvas);
	free(canvas);
	if (result) { perror("ODR preview"); return 1; }
	printf("page=%d slots=%zu selected=%u target=%s modal=%d demo=%d\n", state.page, state.count, state.count ? state.slots[state.selected].number : 0, state.count ? state.slots[state.selected].device : "none", state.modal, state.demo);
	return 0;
invalid:
	fputs("Invalid ODR arguments; use --help. No device action performed.\n", stderr); return 64;
}
