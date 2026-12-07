#ifndef ODR_STATE_H
#define ODR_STATE_H
#include <stdbool.h>
#include <stddef.h>
#include "rescue-info.h"

#define ODR_VERSION "1.1"

#define ODR_MAX_SLOTS 64
#define ODR_WIDTH 1280
#define ODR_HEIGHT 720

enum odr_page { ODR_HOME, ODR_SLOTS, ODR_INSTALL, ODR_MAINTENANCE, ODR_DIAGNOSTICS, ODR_NETWORK, ODR_PAGES };
enum odr_key { ODR_UP, ODR_DOWN, ODR_LEFT, ODR_RIGHT, ODR_OK, ODR_BACK, ODR_EXIT, ODR_INFO, ODR_DIGIT_0 = 19, ODR_DIGIT_1 };
struct odr_slot {
	unsigned int number, partition, major, minor;
	unsigned long long sectors;
	char device[32], label[64];
	bool active;
};
struct odr_wifi {
	char state[16], ssid[33], password[64], address[16], message[160], mode[8];
};
struct odr_state {
	struct rescue_info info;
	struct odr_wifi wifi;
	struct odr_slot slots[ODR_MAX_SLOTS];
	size_t count, selected;
	unsigned int web_port;
	char web_interface[16];
	enum odr_page page;
	bool details, modal, quit, demo, truncated;
	bool rescue, sd_recovery, confirm_boot, boot_requested, busy;
	enum rescue_layout sd_layout; /* Display only; never authorises an image or slot operation. */
	char emmc_status[16], sd_disk[32];
	bool confirm_network, network_requested;
	char service_digits[5];
	bool service_requested;
	unsigned int network_selected, link_speed;
	char link_mode[16], link_duplex[16], link_fallback[16];
	char url[128], message[256], status[256];
	char access[160];
};
void odr_demo(struct odr_state *state);
void odr_inventory(struct odr_state *state, const char *root);
void odr_network_interface(struct odr_state *state, const char *name);
void odr_refresh(struct odr_state *state, const char *root);
void odr_bootconfig(struct odr_state *state, const char *data, size_t length);
void odr_key(struct odr_state *state, enum odr_key key);
int odr_replay(struct odr_state *state, const char *keys);
const char *odr_page_name(enum odr_page page);
#endif
