#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "odr-state.h"

static bool line(const char *root, const char *name, char *text, size_t size)
{
	char path[4096];
	FILE *file;
	int n = snprintf(path, sizeof(path), "%s%s", root, name);
	text[0] = 0;
	if (n < 0 || (size_t)n >= sizeof(path) || !(file = fopen(path, "r"))) return false;
	bool ok = fgets(text, size, file) != NULL;
	fclose(file);
	text[strcspn(text, "\r\n")] = 0;
	return ok;
}

static bool wifi_line(FILE *file, char *text, size_t size)
{
	size_t length = 0;
	int value;
	while ((value = fgetc(file)) != EOF && value != '\n') {
		if (value < 32 || value > 126 || length + 1 >= size) return false;
		text[length++] = (char)value;
	}
	text[length] = 0;
	return value == '\n';
}

static void wifi_read(struct odr_wifi *wifi, const char *root)
{
	char path[4096];
	strcpy(wifi->state, "unavailable");
	strcpy(wifi->mode, "off");
	strcpy(wifi->message, "Recovery Wi-Fi is not available.");
	int n = snprintf(path, sizeof(path), "%s/run/odr/wifi-status", root);
	if (n < 0 || (size_t)n >= sizeof(path)) return;
	FILE *file = fopen(path, "r");
	if (!file) return;
	struct odr_wifi fresh = {0};
	bool valid = wifi_line(file, fresh.state, sizeof(fresh.state)) &&
		wifi_line(file, fresh.ssid, sizeof(fresh.ssid)) &&
		wifi_line(file, fresh.password, sizeof(fresh.password)) &&
		wifi_line(file, fresh.address, sizeof(fresh.address)) &&
		wifi_line(file, fresh.message, sizeof(fresh.message)) &&
		wifi_line(file, fresh.mode, sizeof(fresh.mode)) && fgetc(file) == EOF && !ferror(file);
	fclose(file);
	bool ready = !strcmp(fresh.state, "ready");
	valid = valid && (ready || !strcmp(fresh.state, "starting") ||
		!strcmp(fresh.state, "unavailable") || !strcmp(fresh.state, "failed"));
	valid = valid && (!strcmp(fresh.mode, "ap") || !strcmp(fresh.mode, "sta") ||
		!strcmp(fresh.mode, "setup") || !strcmp(fresh.mode, "off"));
	if (ready) {
		struct in_addr address;
		valid = valid && fresh.ssid[0] &&
			inet_pton(AF_INET, fresh.address, &address) == 1;
		/* The hotspot password is shown to the user; a home network's secret
		 * is never read back into the UI. */
		if (!strcmp(fresh.mode, "ap")) valid = valid && strlen(fresh.password) >= 8;
		if (!strcmp(fresh.mode, "sta")) valid = valid && !fresh.password[0];
		if (!strcmp(fresh.mode, "setup")) valid = false;
		if (valid) {
			uint32_t ipv4 = ntohl(address.s_addr);
			valid = (ipv4 >> 24) > 0 && (ipv4 >> 24) != 127 && (ipv4 >> 24) < 224;
		}
	}
	if (!valid) {
		strcpy(wifi->state, "failed");
		strcpy(wifi->message, "Recovery Wi-Fi status could not be read.");
		return;
	}
	/* Stale credentials must never imply that an unavailable AP is usable. */
	if (!ready) fresh.ssid[0] = fresh.password[0] = fresh.address[0] = 0;
	if (!fresh.message[0]) snprintf(fresh.message, sizeof(fresh.message), "%s", ready ? "Recovery Wi-Fi is ready." : "Recovery Wi-Fi is not ready.");
	*wifi = fresh;
}

static bool wifi_text(const char *text, size_t size)
{
	size_t length = strlen(text);
	if (!length || length >= size) return false;
	for (const unsigned char *p = (const unsigned char *)text; *p; p++)
		if (*p < 32 || *p > 126) return false;
	return true;
}

static int wifi_scan_order(const void *a, const void *b)
{
	const struct odr_wifi_network *x = a, *y = b;
	if (x->supported != y->supported) return x->supported ? -1 : 1;
	if (x->signal != y->signal) return x->signal > y->signal ? -1 : 1;
	return strcmp(x->ssid, y->ssid);
}

/* The daemon writes signal, security, supported and SSID for the TV wizard.
 * Only the setup mode reads it; every field is bounded and printable. */
static void wifi_scan_read(struct odr_state *s, const char *root)
{
	char path[4096], line[256];
	if (strcmp(s->wifi.mode, "setup")) return;
	int n = snprintf(path, sizeof(path), "%s/run/odr/wifi-scan", root);
	if (n < 0 || (size_t)n >= sizeof(path)) return;
	FILE *file = fopen(path, "r");
	if (!file) return;
	while (s->wifi_scan_count < ODR_MAX_SCAN && fgets(line, sizeof(line), file)) {
		line[strcspn(line, "\r\n")] = 0;
		char *signal = line;
		char *security = strchr(signal, '\t'); if (!security) continue; *security++ = 0;
		char *supported = strchr(security, '\t'); if (!supported) continue; *supported++ = 0;
		char *ssid = strchr(supported, '\t'); if (!ssid) continue; *ssid++ = 0;
		char extra;
		long value;
		unsigned int choice;
		if (sscanf(signal, "%ld%c", &value, &extra) != 1 || value < -120 || value > 0) continue;
		if (sscanf(supported, "%u%c", &choice, &extra) != 1 || choice > 1) continue;
		if (!wifi_text(security, sizeof(s->wifi_scan[0].security)) ||
		    !wifi_text(ssid, sizeof(s->wifi_scan[0].ssid))) continue;
		size_t found = s->wifi_scan_count;
		for (size_t i = 0; i < s->wifi_scan_count; i++)
			if (!strcmp(s->wifi_scan[i].ssid, ssid)) { found = i; break; }
		if (found == s->wifi_scan_count) {
			struct odr_wifi_network *entry = &s->wifi_scan[s->wifi_scan_count++];
			memset(entry, 0, sizeof(*entry));
			snprintf(entry->ssid, sizeof(entry->ssid), "%s", ssid);
			snprintf(entry->security, sizeof(entry->security), "%s", security);
			entry->signal = (int)value;
			entry->supported = choice != 0;
		} else {
			struct odr_wifi_network *entry = &s->wifi_scan[found];
			if ((choice != 0) > entry->supported ||
			    ((choice != 0) == entry->supported && value > entry->signal)) {
				entry->signal = (int)value;
				entry->supported = choice != 0;
				snprintf(entry->security, sizeof(entry->security), "%s", security);
			}
		}
	}
	fclose(file);
	qsort(s->wifi_scan, s->wifi_scan_count, sizeof(s->wifi_scan[0]), wifi_scan_order);
}

static void network(struct odr_state *s)
{
	struct ifaddrs *addresses, *it;
	if (getifaddrs(&addresses)) return;
	for (int pass = 0; pass < 2 && !s->url[0]; pass++) {
		for (it = addresses; it; it = it->ifa_next) {
			if (s->web_interface[0] && strcmp(s->web_interface, it->ifa_name)) continue;
			char address[INET6_ADDRSTRLEN];
			int family = pass ? AF_INET6 : AF_INET;
			const void *value;
			if (!it->ifa_addr || !(it->ifa_flags & IFF_RUNNING) || (it->ifa_flags & IFF_LOOPBACK) || it->ifa_addr->sa_family != family) continue;
			if (family == AF_INET6) {
				struct sockaddr_in6 *v6 = (void *)it->ifa_addr;
				if (v6->sin6_scope_id) continue;
				value = &v6->sin6_addr;
			} else value = &((struct sockaddr_in *)it->ifa_addr)->sin_addr;
			if (inet_ntop(family, value, address, sizeof(address))) {
				snprintf(s->url, sizeof(s->url), "http://%s%s%s/", pass ? "[" : "", address, pass ? "]" : "");
				break;
			}
		}
	}
	freeifaddrs(addresses);
}

void odr_network_interface(struct odr_state *s, const char *name)
{
	snprintf(s->web_interface, sizeof(s->web_interface), "%s", name);
	s->url[0] = 0;
	network(s);
}

static int partition_order(const void *a, const void *b)
{
	const struct odr_slot *x = a, *y = b;
	return (x->partition > y->partition) - (x->partition < y->partition);
}

/* Partition names already discovered by the kernel: never open or mount the
 * storage device just to refresh the TV or the overview page. */
static bool kernel_label(const char *root,const char *disk,unsigned int number,const char *label)
{
	char path[4096],row[256],wanted[128];
	int n=snprintf(path,sizeof(path),"%s/sys/class/block/%sp%u/uevent",root,disk,number);
	if(n<0||(size_t)n>=sizeof(path))return false;
	FILE *f=fopen(path,"r");if(!f)return false;
	snprintf(wanted,sizeof(wanted),"PARTNAME=%s\n",label);
	bool found=false;while(fgets(row,sizeof(row),f))if(!strcmp(row,wanted)){found=true;break;}
	fclose(f);return found;
}

static void sd_inventory(struct odr_state *s,const char *root,const char *disk)
{
	char p[128],v[40];
	snprintf(p,sizeof(p),"/sys/class/block/%s/size",disk);
	unsigned long long sectors=0;char extra;
	if(!line(root,p,v,sizeof(v))||sscanf(v,"%llu%c",&sectors,&extra)!=1||!sectors){
		strcpy(s->emmc_status,"unavailable");strcpy(s->status,"Internal eMMC: unavailable");return;
	}
	strcpy(s->emmc_status,"available");
	snprintf(s->sd_disk,sizeof(s->sd_disk),"%s",disk);
	snprintf(p,sizeof(p),"/sys/block/%s/bootloader/partition",disk);
	bool legacy=line(root,p,v,sizeof(v))&&!strcmp(v,"1");
	snprintf(p,sizeof(p),"/sys/block/%s/dreambox-rootfs/partition",disk);
	legacy=legacy&&line(root,p,v,sizeof(v))&&!strcmp(v,"7");
	bool gpt=kernel_label(root,disk,1,"u-boot-reserved")&&kernel_label(root,disk,3,"recovery");
	if(gpt!=legacy)s->sd_layout=gpt?RESCUE_LAYOUT_GPT:RESCUE_LAYOUT_LEGACY;
	snprintf(s->status,sizeof(s->status),"Internal eMMC: available  |  %s",s->sd_layout==RESCUE_LAYOUT_GPT?"GPT":s->sd_layout==RESCUE_LAYOUT_LEGACY?"Legacy / MBR":"Unknown layout");
}

void odr_inventory(struct odr_state *s, const char *root)
{
	char directory[4096], name[512], value[256], emmc[32] = "";
	unsigned int active_major = 0, active_minor = 0;
	struct dirent *entry;
	DIR *dir;
	memset(s, 0, sizeof(*s));
	rescue_info_read(&s->info, root);
	wifi_read(&s->wifi, root);
	wifi_scan_read(s, root);
	line(root, "/etc/odr-access", s->access, sizeof(s->access));
	if (!line(root, "/run/odr/link-mode", s->link_mode, sizeof(s->link_mode))) strcpy(s->link_mode, "auto");
	line(root, "/run/odr/link-fallback", s->link_fallback, sizeof(s->link_fallback));
	line(root, "/sys/class/net/eth0/duplex", s->link_duplex, sizeof(s->link_duplex));
	if (line(root, "/sys/class/net/eth0/speed", value, sizeof(value))) {
		long speed = strtol(value, NULL, 10); if (speed > 0 && speed <= 10000) s->link_speed = (unsigned int)speed;
	}
	if (!root[0]) network(s);
	s->sd_recovery=line(root,"/run/odr/boot-profile",value,sizeof(value)) && !strcmp(value,"sd-recovery");
	if(s->sd_recovery){strcpy(s->emmc_status,"unavailable");strcpy(s->status,"Internal eMMC: unavailable");}
	int n = snprintf(directory, sizeof(directory), "%s/sys/class/block", root);
	if (n < 0 || (size_t)n >= sizeof(directory) || !(dir = opendir(directory))) return;
	if(s->sd_recovery){strcpy(s->emmc_status,"absent");strcpy(s->status,"Internal eMMC: not detected");}
	while ((entry = readdir(dir))) {
		unsigned int device;
		char extra;
		if (sscanf(entry->d_name, "mmcblk%u%c", &device, &extra) != 1) continue;
		snprintf(name, sizeof(name), "/sys/class/block/%s/device/type", entry->d_name);
		if (!line(root, name, value, sizeof(value)) || strcmp(value, "MMC")) continue;
		if (emmc[0]) { closedir(dir); strcpy(s->emmc_status,"ambiguous"); snprintf(s->status, sizeof(s->status), "Multiple eMMC devices: slot mapping is ambiguous."); return; }
		snprintf(emmc, sizeof(emmc), "mmcblk%u", device);
	}
	closedir(dir);
	if (!emmc[0]) return;
	if(s->sd_recovery){sd_inventory(s,root,emmc);return;}
	if(s->info.layout==RESCUE_LAYOUT_LEGACY&&!strcmp(emmc,"mmcblk0")){
		/* The Dream driver names the nodes; mmcblk0p7 is the kernel root
		 * argument, not the path to open from this initramfs. */
		if(!line(root,"/sys/block/mmcblk0/dreambox-rootfs/partition",value,sizeof(value))||strcmp(value,"7")||
		   !line(root,"/sys/block/mmcblk0/boot/partition",value,sizeof(value))||strcmp(value,"6"))return;
		struct odr_slot *slot=&s->slots[0];
		if(!line(root,"/sys/block/mmcblk0/dreambox-rootfs/dev",value,sizeof(value))||strcmp(value,"179:7")||
		   !line(root,"/sys/block/mmcblk0/dreambox-rootfs/size",value,sizeof(value))||strcmp(value,"8388608"))return;
		strcpy(slot->device,"dreambox-rootfs");strcpy(slot->label,"Internal image");
		slot->number=1;slot->partition=7;slot->major=179;slot->minor=7;slot->sectors=8388608;s->count=1;return;
	}
	n = snprintf(directory, sizeof(directory), "%s/proc/self/mountinfo", root);
	FILE *mounts = n >= 0 && (size_t)n < sizeof(directory) ? fopen(directory, "r") : NULL;
	if (mounts) {
		char row[4096], mount[512]; unsigned int major, minor;
		while (fgets(row, sizeof(row), mounts)) {
			if (sscanf(row, "%*u %*u %u:%u %*s %511s", &major, &minor, mount) == 3 && !strcmp(mount, "/")) { active_major = major; active_minor = minor; break; }
		}
		fclose(mounts);
	}
	snprintf(directory, sizeof(directory), "%s/sys/class/block", root);
	if (!(dir = opendir(directory))) return;
	while ((entry = readdir(dir))) {
		unsigned int device, partition; char extra;
		char prefix[32];
		if (sscanf(entry->d_name, "mmcblk%up%u%c", &device, &partition, &extra) != 2 || !partition) continue;
		snprintf(prefix, sizeof(prefix), "mmcblk%u", device);
		if (strcmp(prefix, emmc)) continue;
		snprintf(name, sizeof(name), "%s/sys/class/block/%s/uevent", root, entry->d_name);
		FILE *file = fopen(name, "r");
		if (!file) continue;
		char label[64] = "";
		while (fgets(value, sizeof(value), file)) {
			const size_t prefix_length = sizeof("PARTNAME=dreambox-rootfs") - 1;
			if (strncmp(value, "PARTNAME=dreambox-rootfs", prefix_length)) continue;
			char *suffix = value + prefix_length;
			while (*suffix >= '0' && *suffix <= '9') suffix++;
			if (*suffix && *suffix != '\n' && *suffix != '\r') continue;
			value[strcspn(value, "\r\n")] = 0;
			snprintf(label, sizeof(label), "%.63s", value + 9);
		}
		fclose(file);
		if (!label[0]) continue;
		if (s->count == ODR_MAX_SLOTS) { s->truncated = true; continue; }
		struct odr_slot *slot = &s->slots[s->count];
		snprintf(slot->device, sizeof(slot->device), "mmcblk%up%u", device, partition);
		snprintf(slot->label, sizeof(slot->label), "%s", label);
		slot->partition = partition;
		snprintf(name, sizeof(name), "/sys/class/block/%s/dev", slot->device);
		if (!line(root, name, value, sizeof(value)) || sscanf(value, "%u:%u%c", &slot->major, &slot->minor, &extra) != 2) continue;
		snprintf(name, sizeof(name), "/sys/class/block/%s/size", slot->device);
		if (line(root, name, value, sizeof(value))) {
			char *end;
			unsigned long long sectors = strtoull(value, &end, 10);
			if (*value && !*end && sectors <= 0x7fffffffffffffffULL) slot->sectors = sectors;
		}
		slot->active = slot->major == active_major && slot->minor == active_minor;
		s->count++;
	}
	closedir(dir);
	qsort(s->slots, s->count, sizeof(s->slots[0]), partition_order);
	for (size_t i = 0; i < s->count; i++) s->slots[i].number = (unsigned int)i + 1;
	for (size_t i = 0; i < s->count; i++) if (s->slots[i].active) s->selected = i;
	n = snprintf(directory, sizeof(directory), "%s/run/odr/bootconfig.txt", root);
	FILE *config = n >= 0 && (size_t)n < sizeof(directory) ? fopen(directory, "r") : NULL;
	if(!config) {
		n = snprintf(directory, sizeof(directory), "%s/data/bootconfig.txt", root);
		config = n >= 0 && (size_t)n < sizeof(directory) ? fopen(directory, "r") : NULL;
	}
	if (config) {
		char *data = malloc(65537);
		if (data) { size_t size = fread(data, 1, 65537, config); if (!ferror(config) && size <= 65536) odr_bootconfig(s, data, size); free(data); }
		fclose(config);
	}
}

void odr_refresh(struct odr_state *s, const char *root)
{
	if (s->demo) return;
	struct odr_state fresh;
	odr_inventory(&fresh, root);
	fresh.page = s->page; fresh.details = s->details;
	fresh.rescue = s->rescue; fresh.busy = s->busy;
	fresh.web_port = s->web_port;
	fresh.network_selected = s->network_selected;
	fresh.network_requested = s->network_requested;
	fresh.confirm_network = s->confirm_network;
	fresh.wifi_step = s->wifi_step;
	fresh.wifi_scan_selected = s->wifi_scan_selected;
	fresh.wifi_password_length = s->wifi_password_length;
	memcpy(fresh.wifi_password, s->wifi_password, sizeof(fresh.wifi_password));
	memcpy(fresh.wifi_selected_ssid, s->wifi_selected_ssid, sizeof(fresh.wifi_selected_ssid));
	fresh.wifi_osk_row = s->wifi_osk_row;
	fresh.wifi_osk_col = s->wifi_osk_col;
	fresh.wifi_osk_page = s->wifi_osk_page;
	fresh.wifi_scan_requested = s->wifi_scan_requested;
	fresh.wifi_connect_requested = s->wifi_connect_requested;
	fresh.wifi_hotspot_requested = s->wifi_hotspot_requested;
	memcpy(fresh.wifi_hint, s->wifi_hint, sizeof(fresh.wifi_hint));
	const bool was_setup = !strcmp(s->wifi.mode, "setup");
	const bool is_setup = !strcmp(fresh.wifi.mode, "setup");
	if (is_setup) {
		if (!was_setup) {
			fresh.wifi_step = ODR_WIFI_LIST;
			fresh.wifi_scan_selected = 0;
			fresh.wifi_password_length = 0;
			fresh.wifi_password[0] = 0;
			fresh.wifi_hint[0] = 0;
		}
		if (fresh.wifi_scan_selected >= fresh.wifi_scan_count + 2) fresh.wifi_scan_selected = 0;
		if (fresh.wifi_step == ODR_WIFI_CONNECTING && strcmp(fresh.wifi.state, "starting")) {
			fresh.wifi_step = ODR_WIFI_LIST;
			fresh.wifi_password_length = 0;
			fresh.wifi_password[0] = 0;
		}
		if (!strncmp(fresh.wifi_hint, "Scanning", 8) &&
		    (!strcmp(fresh.wifi.state, "failed") || strstr(fresh.wifi.message, "Select")))
			fresh.wifi_hint[0] = 0;
	} else if (was_setup) {
		fresh.wifi_step = ODR_WIFI_LIST;
		fresh.wifi_password_length = 0;
		fresh.wifi_password[0] = 0;
	}
	if (s->page == ODR_DIAGNOSTICS && s->sd_recovery && fresh.sd_recovery && fresh.sd_layout==RESCUE_LAYOUT_GPT) {
		memcpy(fresh.service_digits,s->service_digits,sizeof(fresh.service_digits));fresh.service_requested=s->service_requested;
	}
	if (s->page == ODR_NETWORK || s->page == ODR_DIAGNOSTICS) {
		fresh.modal = s->modal;
		snprintf(fresh.message, sizeof(fresh.message), "%s", s->message);
	}
	if (s->web_interface[0]) odr_network_interface(&fresh, s->web_interface);
	if (s->count && s->selected < s->count) {
		const struct odr_slot *old = &s->slots[s->selected];
		for (size_t i = 0; i < fresh.count; i++) {
			if (!strcmp(fresh.slots[i].device, old->device) && fresh.slots[i].major == old->major && fresh.slots[i].minor == old->minor) {
				fresh.selected = i; fresh.modal = s->modal;
				fresh.confirm_boot = s->confirm_boot; fresh.boot_requested = s->boot_requested;
				snprintf(fresh.message, sizeof(fresh.message), "%s", s->message); break;
			}
		}
	}
	*s = fresh;
}

void odr_demo(struct odr_state *s)
{
	memset(s, 0, sizeof(*s));
	s->demo = true;
	strcpy(s->info.model, "two"); strcpy(s->info.version, "124");
	s->info.layout = RESCUE_LAYOUT_GPT;
	strcpy(s->info.mac, "02:00:00:00:00:01");
	strcpy(s->url, "http://192.0.2.84/");
	const char *labels[] = {"openATV", "DreamOS (Legacy)", "Test image", "Image 4", "Image 5", "Image 6"};
	s->count = sizeof(labels) / sizeof(labels[0]);
	for (size_t i = 0; i < s->count; i++) {
		struct odr_slot *slot = &s->slots[i];
		slot->number = (unsigned int)i + 1; slot->partition = (unsigned int)i + 5;
		slot->major = 179; slot->minor = slot->partition; slot->sectors = 4194304;
		snprintf(slot->device, sizeof(slot->device), "mmcblk0p%u", slot->partition);
		snprintf(slot->label, sizeof(slot->label), "%s", labels[i]);
		slot->active = i == 0;
	}
}

const char *odr_page_name(enum odr_page page)
{
	static const char *names[] = {"Overview", "Image slots", "Install an image", "Maintenance", "Diagnostics", "Ethernet settings"};
	return page < ODR_PAGES ? names[page] : "ODR";
}

static const char *const osk_pages[3][4] = {
	{"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm._@"},
	{"1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM._@"},
	{"!@#$%^&*()", "-_=+[]{}\\|", "'\",.<>/?;:", "`~^&%$#@!?"}
};

char odr_osk_char(unsigned int page, unsigned int row, unsigned int col)
{
	if (page > 2 || row > 3 || col >= ODR_OSK_COLS) return 0;
	return osk_pages[page][row][col];
}

const char *odr_osk_action(unsigned int page, unsigned int col)
{
	page %= 3;
	switch (col) {
	case ODR_OSK_PAGE: return page == 0 ? "abc" : page == 1 ? "ABC" : "!@#";
	case ODR_OSK_SPACE: return "SPACE";
	case ODR_OSK_DELETE: return "DEL";
	case ODR_OSK_CANCEL: return "CANCEL";
	case ODR_OSK_CONNECT: return "CONNECT";
	}
	return "";
}

static void wifi_password_clear(struct odr_state *s)
{
	s->wifi_password_length = 0;
	s->wifi_password[0] = 0;
}

static void wifi_password_add(struct odr_state *s, char c)
{
	if (s->wifi_password_length + 1 >= sizeof(s->wifi_password)) {
		snprintf(s->wifi_hint, sizeof(s->wifi_hint), "The password is limited to 63 characters.");
		return;
	}
	s->wifi_password[s->wifi_password_length++] = c;
	s->wifi_password[s->wifi_password_length] = 0;
	s->wifi_hint[0] = 0;
}

static void wifi_setup_key(struct odr_state *s, enum odr_key key)
{
	if (s->wifi_scan_requested || s->wifi_connect_requested || s->wifi_hotspot_requested) return;
	if (s->wifi_step == ODR_WIFI_CONNECTING) return;
	if (s->wifi_step == ODR_WIFI_PASSWORD) {
		if (key == ODR_BACK) { s->wifi_step = ODR_WIFI_LIST; wifi_password_clear(s); s->wifi_hint[0] = 0; return; }
		if (key == ODR_UP && s->wifi_osk_row) s->wifi_osk_row--;
		if (key == ODR_DOWN && s->wifi_osk_row + 1 < ODR_OSK_ROWS) s->wifi_osk_row++;
		if (key == ODR_LEFT) {
			if (s->wifi_osk_row == 4) s->wifi_osk_col = s->wifi_osk_col >= 2 ? s->wifi_osk_col - 2 : 0;
			else if (s->wifi_osk_col) s->wifi_osk_col--;
		}
		if (key == ODR_RIGHT) {
			if (s->wifi_osk_row == 4) s->wifi_osk_col = s->wifi_osk_col + 2 <= ODR_OSK_CONNECT ? s->wifi_osk_col + 2 : ODR_OSK_CONNECT;
			else if (s->wifi_osk_col + 1 < ODR_OSK_COLS) s->wifi_osk_col++;
		}
		if (s->wifi_osk_row == 4) s->wifi_osk_col &= ~1u;
		if (key >= ODR_DIGIT_0 && key <= ODR_DIGIT_0 + 9) {
			unsigned int digit = key == ODR_DIGIT_0 ? 0 : (unsigned int)(key - ODR_DIGIT_0);
			wifi_password_add(s, (char)('0' + digit));
			return;
		}
		if (key != ODR_OK) return;
		if (s->wifi_osk_row < 4) {
			char value = odr_osk_char(s->wifi_osk_page, s->wifi_osk_row, s->wifi_osk_col);
			if (value) wifi_password_add(s, value);
			return;
		}
		switch (s->wifi_osk_col) {
		case ODR_OSK_PAGE: s->wifi_osk_page = (s->wifi_osk_page + 1) % 3; break;
		case ODR_OSK_SPACE: wifi_password_add(s, ' '); break;
		case ODR_OSK_DELETE: if (s->wifi_password_length) s->wifi_password[--s->wifi_password_length] = 0; break;
		case ODR_OSK_CANCEL: s->wifi_step = ODR_WIFI_LIST; wifi_password_clear(s); s->wifi_hint[0] = 0; break;
		case ODR_OSK_CONNECT:
			if (s->wifi_password_length < 8) snprintf(s->wifi_hint, sizeof(s->wifi_hint), "The password must have at least 8 characters.");
			else {
				s->wifi_connect_requested = true;
				s->wifi_step = ODR_WIFI_CONNECTING;
				s->wifi_hint[0] = 0;
			}
			break;
		}
		return;
	}
	size_t total = s->wifi_scan_count + 2;
	if (s->wifi_scan_selected >= total) s->wifi_scan_selected = 0;
	if (key == ODR_UP && s->wifi_scan_selected) s->wifi_scan_selected--;
	if (key == ODR_DOWN && s->wifi_scan_selected + 1 < total) s->wifi_scan_selected++;
	if (key == ODR_LEFT) s->wifi_scan_selected = 0;
	if (key == ODR_RIGHT) s->wifi_scan_selected = total - 1;
	if (key == ODR_INFO) {
		s->wifi_scan_requested = true;
		snprintf(s->wifi_hint, sizeof(s->wifi_hint), "Scanning for networks...");
		return;
	}
	if (key == ODR_OK) {
		if (s->wifi_scan_selected < s->wifi_scan_count) {
			const struct odr_wifi_network *network = &s->wifi_scan[s->wifi_scan_selected];
			if (!network->supported) {
				snprintf(s->wifi_hint, sizeof(s->wifi_hint), "This network is not WPA/WPA2-PSK; select another one.");
				return;
			}
			snprintf(s->wifi_selected_ssid, sizeof(s->wifi_selected_ssid), "%s", network->ssid);
			s->wifi_step = ODR_WIFI_PASSWORD;
			wifi_password_clear(s);
			s->wifi_osk_row = s->wifi_osk_col = 0;
			s->wifi_osk_page = 0;
			s->wifi_hint[0] = 0;
		} else if (s->wifi_scan_selected == s->wifi_scan_count) {
			s->wifi_scan_requested = true;
			snprintf(s->wifi_hint, sizeof(s->wifi_hint), "Scanning for networks...");
		} else {
			s->wifi_hotspot_requested = true;
			snprintf(s->wifi_hint, sizeof(s->wifi_hint), "Starting the ODR hotspot...");
		}
		return;
	}
	if (key == ODR_BACK || key == ODR_EXIT)
		snprintf(s->wifi_hint, sizeof(s->wifi_hint), "Choose a network or \"Use ODR hotspot\".");
}

void odr_key(struct odr_state *s, enum odr_key key)
{
	if (!strcmp(s->wifi.mode, "setup") && !s->demo) { wifi_setup_key(s, key); return; }
	if (s->busy || s->boot_requested || s->network_requested || s->service_requested) return;
	if (s->modal) {
		if (key == ODR_OK && s->rescue && s->confirm_network) {
			s->network_requested = true; s->confirm_network = false;
			snprintf(s->message, sizeof(s->message), "Applying Ethernet settings. Please wait...");
		} else if (key == ODR_OK && s->rescue && s->confirm_boot && s->count && s->selected < s->count) {
			s->boot_requested = true; s->confirm_boot = false;
			snprintf(s->message, sizeof(s->message), "Checking slot %u. The box will then restart.", s->slots[s->selected].number);
		} else if (key == ODR_OK || key == ODR_BACK || key == ODR_LEFT || key == ODR_EXIT) {
			s->modal = false; s->confirm_boot = false; s->confirm_network = false;
		}
		return;
	}
	if (s->page==ODR_DIAGNOSTICS && s->rescue && s->sd_recovery && !s->demo && s->sd_layout==RESCUE_LAYOUT_GPT &&
	    key>=ODR_DIGIT_0 && key<=ODR_DIGIT_0+9) {
		size_t n=strlen(s->service_digits);
		if(n<4){s->service_digits[n]=(char)('0'+key-ODR_DIGIT_0);s->service_digits[n+1]=0;}
		s->service_requested=n==3;return;
	}
	s->service_digits[0]=0;
	if (key == ODR_EXIT) { if (s->rescue) s->page = ODR_HOME; else s->quit = true; return; }
	if (key == ODR_INFO) { s->page = s->page == ODR_DIAGNOSTICS ? ODR_HOME : ODR_DIAGNOSTICS; return; }
	if (s->page == ODR_DIAGNOSTICS && key == ODR_OK) {
		s->page = ODR_NETWORK;
		s->network_selected = !strcmp(s->link_mode, "100") ? 1 : !strcmp(s->link_mode, "1000") ? 2 : 0;
		return;
	}
	if (s->page == ODR_NETWORK) {
		if (key == ODR_BACK) { s->page = ODR_DIAGNOSTICS; return; }
		if (key == ODR_UP && s->network_selected) s->network_selected--;
		if (key == ODR_DOWN && s->network_selected < 2) s->network_selected++;
		if (key == ODR_OK) {
			const char *names[] = {"Automatic", "100 Mbit/s", "1000 Mbit/s"};
			snprintf(s->message, sizeof(s->message), s->rescue ? "Apply %s? The connection may briefly drop." : "%s selected. Changes require the rescue system.", names[s->network_selected]);
			s->modal = true; s->confirm_network = s->rescue;
		}
		return;
	}
	if (key >= ODR_DIGIT_1 && key < ODR_DIGIT_1 + 9) {
		unsigned int number = (unsigned int)(key - ODR_DIGIT_1 + 1);
		for (size_t i = 0; i < s->count; i++) if (s->slots[i].number == number) { s->page = ODR_SLOTS; s->selected = i; s->details = true; return; }
		snprintf(s->message, sizeof(s->message), "Slot %u is not available in the current inventory.", number); s->modal = true; return;
	}
	if (key == ODR_BACK) { s->page = ODR_HOME; return; }
	if (s->page != ODR_HOME && s->page != ODR_SLOTS) { s->page = ODR_HOME; return; }
	if (s->count) {
		if (key == ODR_UP && s->selected) s->selected--;
		if (key == ODR_DOWN && s->selected + 1 < s->count) s->selected++;
		if (key == ODR_LEFT) s->selected = 0;
		if (key == ODR_RIGHT) s->selected = s->count - 1;
		if (key == ODR_OK) {
			snprintf(s->message, sizeof(s->message), s->rescue ? "Start slot %u? The box will restart." : "Slot %u selected. Starting this slot is currently unavailable.", s->slots[s->selected].number);
			s->modal = true; s->confirm_boot = s->rescue;
		}
	} else if (key == ODR_OK) {
		snprintf(s->message, sizeof(s->message), "No unambiguous image slots are available."); s->modal = true;
	}
}

int odr_replay(struct odr_state *s, const char *keys)
{
	if (strlen(keys) > 1023) return -1;
	char copy[1024], *save = NULL;
	strcpy(copy, keys);
	for (char *token = strtok_r(copy, ",", &save); token; token = strtok_r(NULL, ",", &save)) {
		const char *names[] = {"up", "down", "left", "right", "ok", "back", "exit", "info"};
		int key = -1;
		for (int i = 0; i < 8; i++) if (!strcmp(token, names[i])) key = i;
		if (token[0] >= '0' && token[0] <= '9' && !token[1]) key = ODR_DIGIT_0 + token[0] - '0';
		if (key < 0) return -1;
		odr_key(s, (enum odr_key)key);
	}
	return 0;
}
