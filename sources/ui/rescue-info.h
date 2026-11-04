#ifndef RESCUE_INFO_H
#define RESCUE_INFO_H

#include <stdbool.h>
#include <stddef.h>

enum rescue_layout {
	RESCUE_LAYOUT_UNKNOWN,
	RESCUE_LAYOUT_LEGACY,
	RESCUE_LAYOUT_GPT,
};

struct rescue_info {
	char model[16];
	char version[32];
	char mac[18];
	enum rescue_layout layout;
};

void rescue_info_read(struct rescue_info *info, const char *root);
const char *rescue_layout_name(enum rescue_layout layout);
void rescue_title(const struct rescue_info *info, char *text, size_t size);
int rescue_ethernet_carrier(const char *root);

#endif
