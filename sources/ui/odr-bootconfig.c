/* Adapted from dreambox-bootmenu/src/menu.c parse_config(), OE-Alliance 2026.
 * SPDX-License-Identifier: GPL-3.0-only
 * Linux read-only adaptation: match titles to discovered eMMC partitions.
 * cmd/arg are never executed; timeout/default cannot trigger an action. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "odr-state.h"

void odr_bootconfig(struct odr_state *s, const char *data, size_t length)
{
	struct item { char title[64]; unsigned int part; } items[ODR_MAX_SLOTS];
	size_t count = 0;
	bool current = false;
	memset(items, 0, sizeof(items));
	if (length > 65536) return;
	const char *p = data, *end = data + length;
	if (length >= 3 && (unsigned char)p[0] == 0xef && (unsigned char)p[1] == 0xbb && (unsigned char)p[2] == 0xbf) p += 3;
	while (p < end) {
		const char *line = p, *stop;
		while (p < end && *p != '\n') p++;
		stop = p;
		if (p < end) p++;
		while (line < stop && isspace((unsigned char)*line)) line++;
		while (stop > line && isspace((unsigned char)stop[-1])) stop--;
		if (line == stop || *line == '#' || *line == ';') continue;
		if (*line == '[') {
			const char *close = memchr(line, ']', (size_t)(stop - line));
			current = false;
			if (!close || close != stop - 1 || close == line + 1 || count == ODR_MAX_SLOTS) continue;
			size_t n = (size_t)(close - line - 1);
			if (n >= sizeof(items[0].title)) continue;
			memcpy(items[count].title, line + 1, n);
			items[count].title[n] = 0; count++; current = true;
			continue;
		}
		if (!current || (size_t)(stop - line) < 4 || strncmp(line, "cmd=", 4)) continue;
		char command[1024], address[64], kernel[128]; unsigned int mmc, part;
		size_t n = (size_t)(stop - line - 4);
		if (n >= sizeof(command)) continue;
		memcpy(command, line + 4, n); command[n] = 0;
		/* Only this known Dream kernel source identifies a display label. */
		if (sscanf(command, "ext4load mmc %u:%u %63s %127[^; \t\r\n]", &mmc, &part, address, kernel) == 4 && mmc == 1 && part && !strcmp(kernel, "/boot/kernel.img")) items[count - 1].part = part;
	}
	for (size_t slot = 0; slot < s->count; slot++) {
		const char *title = NULL; unsigned int matches = 0;
		for (size_t i = 0; i < count; i++) if (items[i].part == s->slots[slot].partition) { title = items[i].title; matches++; }
		if (matches == 1) memcpy(s->slots[slot].label, title, sizeof(s->slots[slot].label));
	}
}
