#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../odr-state.h"
#include "../odr-render.h"
#include "../odr-remote.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static void put(const char *root, const char *name, const char *value)
{
	char path[4096];
	CHECK(snprintf(path, sizeof(path), "%s%s", root, name) < (int)sizeof(path));
	for (char *p = path + strlen(root) + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(path, 0700); *p = '/'; }
	FILE *f = fopen(path, "w"); CHECK(f); CHECK(fputs(value, f) >= 0); CHECK(!fclose(f));
}

int main(void)
{
	struct odr_remote remote = {0};
	CHECK(odr_remote_event(&remote, 1, ODR_DOWN, 1, 1000));
	CHECK(!odr_remote_event(&remote, 2, ODR_DOWN, 1, 1100));
	CHECK(!odr_remote_event(&remote, 1, ODR_DOWN, 0, 1120));
	CHECK(!odr_remote_event(&remote, 2, ODR_DOWN, 2, 1399));
	CHECK(odr_remote_event(&remote, 2, ODR_DOWN, 2, 1400));
	CHECK(!odr_remote_event(&remote, 2, ODR_DOWN, 2, 1450));
	CHECK(odr_remote_event(&remote, 2, ODR_DOWN, 2, 1480));
	CHECK(!odr_remote_event(&remote, 2, ODR_DOWN, 0, 1490));
	CHECK(odr_remote_event(&remote, 2, ODR_OK, 1, 1600));
	CHECK(!odr_remote_event(&remote, 2, ODR_OK, 2, 2500));
	CHECK(!odr_remote_event(&remote, 2, ODR_OK, 0, 2510));
	CHECK(odr_remote_event(&remote, 2, ODR_OK, 1, 2520));
	puts("PASS RCU: IR/BT same press deduplicated, release handover, 400/80 ms hold, OK never repeats");
	struct odr_state s;
	odr_demo(&s);
	CHECK(s.count == 6 && !s.modal && !s.quit);
	CHECK(!odr_replay(&s, "right")); CHECK(s.selected == 5);
	odr_key(&s, ODR_DOWN); CHECK(s.selected == 5);
	CHECK(!odr_replay(&s, "left,up")); CHECK(s.selected == 0);
	CHECK(!odr_replay(&s, "6,ok")); CHECK(s.selected == 5 && s.modal && !s.quit);
	CHECK(strstr(s.message, "Slot 6"));
	odr_key(&s, ODR_BACK); CHECK(!s.modal && s.selected == 5);
	odr_key(&s, (enum odr_key)(ODR_DIGIT_1 + 8)); CHECK(s.modal && s.selected == 5 && strstr(s.message, "not available"));
	odr_key(&s, ODR_OK); CHECK(!s.modal);
	CHECK(odr_replay(&s, "boot") == -1);
	odr_key(&s, ODR_INFO); CHECK(s.page == ODR_DIAGNOSTICS);
	odr_key(&s, ODR_INFO); CHECK(s.page == ODR_HOME);
	odr_key(&s, ODR_EXIT); CHECK(s.quit);
	puts("PASS navigation: six slots, boundaries, explicit OK, no fallback, back/info/exit");

	odr_demo(&s); s.demo = false; s.rescue = true;
	CHECK(!s.boot_requested && !s.busy);
	odr_key(&s, ODR_OK); CHECK(s.confirm_boot && !s.boot_requested);
	odr_key(&s, ODR_BACK); CHECK(!s.modal && !s.confirm_boot && !s.boot_requested);
	odr_key(&s, ODR_DOWN); CHECK(s.selected == 1);
	odr_key(&s, ODR_OK); odr_key(&s, ODR_OK);
	CHECK(s.boot_requested && !s.confirm_boot && s.selected == 1);
	odr_key(&s, ODR_DOWN); CHECK(s.selected == 1);
	s.boot_requested = false; s.busy = true;
	odr_key(&s, ODR_EXIT); CHECK(!s.quit && s.busy);
	s.busy = false; s.modal = false;
	odr_key(&s, ODR_EXIT); CHECK(!s.quit && s.page == ODR_HOME);
	puts("PASS rescue selection: two explicit OK presses, cancellation, target frozen during request, no automatic start");

	odr_demo(&s);
	const char *config = "\xef\xbb\xbf" "timeout=0\ndefault=5\n[Slot ten]\ncmd=ext4load mmc 1:10 1080000 /boot/kernel.img;bootm;\n[Recovery]\ncmd=imgread kernel recovery ${loadaddr} 0;bootm;\n[Unrelated]\ncmd=ext4load mmc 0:5 1080000 /boot/kernel.img;bootm;\n[Unknown partition]\ncmd=ext4load mmc 1:99 1080000 /boot/kernel.img;bootm;\n";
	odr_bootconfig(&s, config, strlen(config));
	CHECK(!strcmp(s.slots[5].label, "Slot ten")); CHECK(!strcmp(s.slots[0].label, "openATV"));
	CHECK(s.count == 6 && s.selected == 0 && !s.modal && !s.quit);
	config = "[Duplicate A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n[Duplicate B]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n[Broken\ncmd=ext4load mmc 1:6 1080000 /boot/kernel.img;bootm;\n";
	odr_bootconfig(&s, config, strlen(config)); CHECK(!strcmp(s.slots[0].label, "openATV")); CHECK(!strcmp(s.slots[1].label, "DreamOS (Legacy)"));
	puts("PASS bootconfig: title mapping, p10, recovery/SD/unknown targets excluded, malformed/duplicate entries, timeout ignored");

	char root[] = "/tmp/odr-fixture-XXXXXX";
	CHECK(mkdtemp(root));
	odr_inventory(&s, root);
	CHECK(!strcmp(s.wifi.state, "unavailable") && !strcmp(s.wifi.mode, "off") &&
		!s.wifi.ssid[0] && !s.wifi.password[0] && !s.wifi.address[0]);
	put(root, "/run/odr/wifi-status", "ready\nODR-Two-123ABC\nrescue-test-1234\n192.168.4.1\nRecovery Wi-Fi is ready.\nap\n");
	odr_inventory(&s, root);
	CHECK(!strcmp(s.wifi.state, "ready") && !strcmp(s.wifi.mode, "ap") && !strcmp(s.wifi.ssid, "ODR-Two-123ABC") &&
		!strcmp(s.wifi.password, "rescue-test-1234") && !strcmp(s.wifi.address, "192.168.4.1"));
	put(root, "/run/odr/wifi-status", "ready\nHomeNet\n\n192.168.1.42\nConnected to HomeNet.\nsta\n");
	odr_inventory(&s, root);
	CHECK(!strcmp(s.wifi.state, "ready") && !strcmp(s.wifi.mode, "sta") && !strcmp(s.wifi.ssid, "HomeNet") &&
		!s.wifi.password[0] && !strcmp(s.wifi.address, "192.168.1.42"));
	const char *wifi_states[] = {"starting", "failed", "unavailable"};
	for (size_t i = 0; i < sizeof(wifi_states) / sizeof(wifi_states[0]); i++) {
		char status[256];
		snprintf(status, sizeof(status), "%s\nStale-SSID\nstale-password\n192.168.4.1\nState has changed.\nap\n", wifi_states[i]);
		put(root, "/run/odr/wifi-status", status);
		odr_inventory(&s, root);
		CHECK(!strcmp(s.wifi.state, wifi_states[i]) && !s.wifi.ssid[0] && !s.wifi.password[0] && !s.wifi.address[0]);
	}
	const char *wifi_bad[] = {
		"ready\nODR-Two\npassword123\n192.168.4.1\n",
		"ready\nODR-Two\npassword123\n192.168.4.1\nReady.\nextra\n",
		"ready\nODR-Two\npassword123\n192.168.4.1\nReady.\n",
		"ready\nODR-Two\npassword123\n192.168.4.1\nReady.\nweird\n",
		"ready\nODR-Two\nshort\n192.168.4.1\nReady.\nap\n",
		"ready\nODR-Two\npassword123\n999.168.4.1\nReady.\nap\n",
		"ready\nODR-Two\npassword123\n127.0.0.1\nReady.\nap\n",
		"ready\nODR-Two\npassword123\n0.0.0.1\nReady.\nap\n",
		"ready\n\npassword123\n192.168.4.1\nReady.\nap\n",
		"ready\nODR-Two-123456789012345678901234567890\npassword123\n192.168.4.1\nReady.\nap\n",
		"ready\nODR-Two\npassword123\n192.168.4.1\nReady.\t\nap\n",
		"ready\nHomeNet\nleaked-pass\n192.168.1.42\nConnected.\nsta\n",
		"unknown\n\n\n\nReady.\nap\n"
	};
	for (size_t i = 0; i < sizeof(wifi_bad) / sizeof(wifi_bad[0]); i++) {
		put(root, "/run/odr/wifi-status", wifi_bad[i]);
		odr_inventory(&s, root);
		CHECK(!strcmp(s.wifi.state, "failed") && !s.wifi.ssid[0] && !s.wifi.password[0] && !s.wifi.address[0]);
	}
	put(root, "/run/odr/wifi-status", "unavailable\n\n\n\nNo WLAN interface.\noff\n");
	puts("PASS Recovery Wi-Fi: hotspot/client modes, ready credentials, absent/transitional/failed state, malformed and stale data rejected");
	/* TV Wi-Fi setup: scanned list, remote password entry and preserved typing. */
	put(root, "/run/odr/wifi-status", "starting\n\n\n\nSelect your Wi-Fi network on the TV.\nsetup\n");
	put(root, "/run/odr/wifi-scan",
		"-70\tWPA2\t1\tHome Net\n"
		"-45\tWPA2\t1\tHome Net\n"
		"-60\tWPA3\t0\tWpa3Net\n"
		"-55\tOpen\t0\tOpenNet\n"
		"-30\tWPA2\t1\tshort\n"
		"bad\tline\n");
	odr_inventory(&s, root);
	CHECK(!strcmp(s.wifi.mode, "setup") && !strcmp(s.wifi.state, "starting"));
	CHECK(s.wifi_scan_count == 4);
	CHECK(!strcmp(s.wifi_scan[0].ssid, "short") && s.wifi_scan[0].supported);
	CHECK(!strcmp(s.wifi_scan[1].ssid, "Home Net") && s.wifi_scan[1].signal == -45 && s.wifi_scan[1].supported);
	CHECK(!strcmp(s.wifi_scan[2].ssid, "OpenNet") && !s.wifi_scan[2].supported);
	CHECK(!strcmp(s.wifi_scan[3].ssid, "Wpa3Net"));
	CHECK(odr_osk_char(0, 0, 0) == '1' && odr_osk_char(1, 2, 0) == 'A' && odr_osk_char(2, 0, 0) == '!' && !odr_osk_char(3, 0, 0));
	CHECK(!strcmp(odr_osk_action(0, ODR_OSK_CONNECT), "CONNECT") && !strcmp(odr_osk_action(1, ODR_OSK_PAGE), "ABC"));
	odr_key(&s, ODR_DOWN);
	CHECK(s.wifi_scan_selected == 1);
	odr_key(&s, ODR_UP);
	odr_key(&s, ODR_DOWN);
	odr_key(&s, ODR_DOWN);
	CHECK(s.wifi_scan_selected == 2);
	odr_key(&s, ODR_OK);
	CHECK(s.wifi_step == ODR_WIFI_LIST && strstr(s.wifi_hint, "not WPA"));
	odr_key(&s, ODR_UP);
	odr_key(&s, ODR_OK);
	CHECK(s.wifi_step == ODR_WIFI_PASSWORD && !strcmp(s.wifi_selected_ssid, "Home Net"));
	for (int digit = 1; digit <= 8; digit++) odr_key(&s, (enum odr_key)(ODR_DIGIT_0 + digit));
	CHECK(s.wifi_password_length == 8 && !strcmp(s.wifi_password, "12345678"));
	odr_key(&s, ODR_BACK);
	CHECK(s.wifi_step == ODR_WIFI_LIST && !s.wifi_password_length);
	odr_key(&s, ODR_OK);
	CHECK(s.wifi_step == ODR_WIFI_PASSWORD);
	for (int digit = 1; digit <= 8; digit++) odr_key(&s, (enum odr_key)(ODR_DIGIT_0 + digit));
	for (int i = 0; i < 4; i++) odr_key(&s, ODR_DOWN);
	for (int i = 0; i < 4; i++) odr_key(&s, ODR_RIGHT);
	CHECK(s.wifi_osk_row == 4 && s.wifi_osk_col == ODR_OSK_CONNECT);
	odr_key(&s, ODR_OK);
	CHECK(s.wifi_connect_requested && s.wifi_step == ODR_WIFI_CONNECTING);
	/* A refresh must not lose the partial password or the wizard step. */
	odr_inventory(&s, root);
	CHECK(s.wifi_scan_count == 4);
	s.wifi_step = ODR_WIFI_PASSWORD;
	snprintf(s.wifi_selected_ssid, sizeof(s.wifi_selected_ssid), "%s", "Home Net");
	snprintf(s.wifi_password, sizeof(s.wifi_password), "%s", "password");
	s.wifi_password_length = 8;
	odr_key(&s, ODR_UP);
	odr_refresh(&s, root);
	CHECK(s.wifi_step == ODR_WIFI_PASSWORD && s.wifi_password_length == 8 && !strcmp(s.wifi_password, "password"));
	uint32_t *wizard = malloc((size_t)ODR_WIDTH * ODR_HEIGHT * sizeof(*wizard));
	CHECK(wizard);
	s.wifi_step = ODR_WIFI_LIST; CHECK(!odr_render(&s, wizard));
	s.wifi_step = ODR_WIFI_PASSWORD; CHECK(!odr_render(&s, wizard));
	s.wifi_step = ODR_WIFI_CONNECTING; CHECK(!odr_render(&s, wizard));
	free(wizard);
	char scan[4096];
	CHECK(snprintf(scan, sizeof(scan), "%s/run/odr/wifi-scan", root) < (int)sizeof(scan));
	CHECK(!unlink(scan));
	put(root, "/run/odr/wifi-status", "unavailable\n\n\n\nNo WLAN interface.\noff\n");
	puts("PASS TV Wi-Fi setup: scan list, WPA2 selection, on-screen password, refresh keeps typing and hotspot escape");
	put(root, "/proc/stb/info/model", "one\n");
	put(root, "/proc/self/mountinfo", "30 20 179:10 / / rw - ext4 /dev/root rw\n");
	put(root, "/sys/class/block/mmcblk0/device/type", "MMC\n");
	for (int i = 5; i <= 10; i++) {
		char path[256], value[128];
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk0p%d/uevent", i);
		snprintf(value, sizeof(value), "PARTNAME=dreambox-rootfs%d\n", i - 5); put(root, path, value);
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk0p%d/dev", i); snprintf(value, sizeof(value), "179:%d\n", i); put(root, path, value);
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk0p%d/size", i); put(root, path, "4194304\n");
	}
	put(root, "/sys/class/block/mmcblk0p3/uevent", "PARTNAME=recovery\n");
	put(root, "/data/bootconfig.txt", "timeout=5\n[Live label]\ncmd=ext4load mmc 1:10 1080000 /boot/kernel.img;bootm;\n");
	odr_inventory(&s, root);
	CHECK(s.count == 6 && s.selected == 5 && s.slots[5].partition == 10 && s.slots[5].active);
	CHECK(!strcmp(s.slots[5].label, "Live label") && !strcmp(s.info.model, "one"));
	CHECK(!s.url[0] && !s.demo && !s.quit && !s.modal);
	odr_key(&s, ODR_LEFT); CHECK(s.selected == 0);
	s.web_port = 8874;
	odr_refresh(&s, root); CHECK(s.selected == 0 && s.count == 6 && s.web_port == 8874);
	put(root, "/sys/class/block/mmcblk2/device/type", "MMC\n");
	odr_refresh(&s, root); CHECK(s.count == 0 && !s.modal && strstr(s.status, "ambiguous"));
	odr_key(&s, ODR_OK); CHECK(s.modal && !s.quit);
	puts("PASS inventory: numeric partition ordering, mount identity, bootconfig labels, ambiguous eMMC rejected");
	put(root,"/run/odr/boot-profile","sd-recovery\n");
	odr_inventory(&s,root);
	CHECK(s.sd_recovery && !s.count && s.info.layout==RESCUE_LAYOUT_UNKNOWN && !s.boot_requested);
	CHECK(!strcmp(s.emmc_status,"ambiguous") && s.sd_layout==RESCUE_LAYOUT_UNKNOWN);
	put(root,"/sys/class/block/mmcblk2/device/type","SD\n");
	put(root,"/sys/class/block/mmcblk0/size","30535680\n");
	put(root,"/sys/class/block/mmcblk0p1/uevent","MAJOR=179\nPARTNAME=u-boot-reserved\n");
	odr_inventory(&s,root);CHECK(!s.count && s.sd_layout==RESCUE_LAYOUT_GPT && !strcmp(s.emmc_status,"available"));
	put(root,"/sys/class/block/mmcblk0p1/uevent","PARTNAME=other\n");
	odr_inventory(&s,root);CHECK(!s.count && s.sd_layout==RESCUE_LAYOUT_UNKNOWN);
	put(root,"/sys/block/mmcblk0/bootloader/partition","1\n");put(root,"/sys/block/mmcblk0/dreambox-rootfs/partition","7\n");
	odr_inventory(&s,root);CHECK(!s.count && s.sd_layout==RESCUE_LAYOUT_LEGACY && s.info.layout==RESCUE_LAYOUT_UNKNOWN);
	put(root,"/sys/class/block/mmcblk0/device/type","SD\n");
	odr_inventory(&s,root);CHECK(!strcmp(s.emmc_status,"absent") && !s.count);
	put(root,"/sys/class/block/mmcblk0/device/type","MMC\n");
	put(root,"/run/odr/boot-profile","internal\n");char legacy_prefix[521];memset(legacy_prefix,'X',520);legacy_prefix[520]=0;
	put(root,"/dev/mmcblk0",legacy_prefix);put(root,"/sys/block/mmcblk0/boot/partition","6\n");
	put(root,"/sys/block/mmcblk0/dreambox-rootfs/dev","179:7\n");put(root,"/sys/block/mmcblk0/dreambox-rootfs/size","8388608\n");
	odr_inventory(&s,root);CHECK(!s.sd_recovery && s.count==1 && !strcmp(s.slots[0].device,"dreambox-rootfs") && !s.boot_requested);
	put(root,"/sys/block/mmcblk0/boot/partition","5\n");odr_inventory(&s,root);CHECK(!s.count);
	put(root,"/sys/class/block/mmcblk0/device/type","MMC\n");put(root,"/sys/class/block/mmcblk2/device/type","MMC\n");
	put(root,"/run/odr/boot-profile","internal\n");
	odr_inventory(&s,root);CHECK(!s.sd_recovery);
	s.web_port=8874;
	puts("PASS Recovery SD: no automatic internal slot discovery or boot selection");
	s.modal = false; s.rescue = true;
	CHECK(!odr_replay(&s, "info,ok,down,ok"));
	CHECK(s.page == ODR_NETWORK && s.network_selected == 1 && s.confirm_network && !s.network_requested && !s.boot_requested);
	odr_refresh(&s, root); CHECK(s.modal && s.confirm_network && !s.count && s.network_selected == 1);
	odr_key(&s, ODR_BACK); CHECK(!s.modal && !s.confirm_network);
	CHECK(!odr_replay(&s, "ok,ok")); CHECK(s.network_requested && !s.boot_requested);
	odr_key(&s, ODR_DOWN); CHECK(s.network_selected == 1);
	s.network_requested = false; s.busy = true;
	odr_refresh(&s, root); CHECK(s.busy && s.modal && s.page == ODR_NETWORK);
	s.busy = false; s.modal = false; s.rescue = false;
	CHECK(!odr_replay(&s, "ok,ok")); CHECK(!s.network_requested && !s.boot_requested);
	puts("PASS Ethernet UI: no slots or IP required, refresh preserves confirmation, explicit apply, preview cannot change link");
	odr_network_interface(&s, "odr-no-such-if");
	CHECK(!s.url[0] && !strcmp(s.web_interface, "odr-no-such-if"));
	odr_refresh(&s, root); CHECK(!s.url[0] && s.web_port == 8874 && !strcmp(s.web_interface, "odr-no-such-if"));

	size_t count = ODR_WIDTH * ODR_HEIGHT;
	struct odr_state service={0};service.rescue=true;service.sd_recovery=true;service.sd_layout=RESCUE_LAYOUT_GPT;
	CHECK(!odr_replay(&service,"info,0,1,back,info,0,1,1,2"));
	CHECK(service.service_requested && !strcmp(service.service_digits,"0112") && !service.boot_requested && !service.network_requested);
	memset(&service,0,sizeof(service));service.rescue=true;service.sd_layout=RESCUE_LAYOUT_GPT;
	CHECK(!odr_replay(&service,"info,0,1,1,2") && !service.service_requested);
	puts("PASS local service gesture: leading zero, repeated digits, navigation reset and internal profile exclusion");
	uint32_t *buffer = malloc((count + 2) * sizeof(*buffer)); CHECK(buffer);
	buffer[0] = 0x12345678; buffer[count + 1] = 0x87654321;
	odr_demo(&s);
	s.web_port = 8874;
	for (int page = 0; page < ODR_PAGES; page++) { s.page = page; CHECK(!odr_render(&s, buffer + 1)); CHECK(buffer[0] == 0x12345678 && buffer[count + 1] == 0x87654321); }
	strcpy(s.wifi.state, "ready"); strcpy(s.wifi.mode, "ap"); strcpy(s.wifi.address, "192.168.4.1");
	memset(s.wifi.ssid, 'S', sizeof(s.wifi.ssid) - 1); s.wifi.ssid[sizeof(s.wifi.ssid) - 1] = 0;
	memset(s.wifi.password, 'p', sizeof(s.wifi.password) - 1); s.wifi.password[sizeof(s.wifi.password) - 1] = 0;
	for (int page = 0; page < ODR_PAGES; page++) { s.page = page; CHECK(!odr_render(&s, buffer + 1)); CHECK(buffer[0] == 0x12345678 && buffer[count + 1] == 0x87654321); }
	strcpy(s.wifi.mode, "sta"); s.wifi.password[0] = 0;
	CHECK(!odr_render(&s, buffer + 1));
	strcpy(s.wifi.state, "failed"); CHECK(!odr_render(&s, buffer + 1));
	strcpy(s.slots[0].label, "Umlaute: ÄÖÜ äöü ß | broken \xf0\x80");
	s.page = ODR_HOME; CHECK(!odr_render(&s, buffer + 1));
	odr_key(&s, ODR_OK); CHECK(!odr_render(&s, buffer + 1));
	s.count = 0; s.modal = false; CHECK(!odr_render(&s, buffer + 1));
	s.count = 1; s.selected = 2; CHECK(odr_render(&s, buffer + 1) == -1);
	free(buffer);
	puts("PASS renderer: all views, UTF-8 fallback, modal/empty states, canvas bounds");
	printf("Fixture retained for inspection: %s\n", root);
	return 0;
}
