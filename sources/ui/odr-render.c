/* Linux adaptation of dreambox-bootmenu gfx.h/styles.h, OE-Alliance 2026.
 * SPDX-License-Identifier: GPL-3.0-only
 * Uses 8-bit alpha Open Sans glyphs and a console layout. No logo, raw
 * hardware addresses, countdown, default boot or persistent writes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "odr-render.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
struct glyph { u8 w, h; s16 xoff, yoff; u8 adv; u32 off; };
struct font { const struct glyph *g; const u8 *bits; const u16 *codes; int ascent, height, count, bpp; };
#include "fonts/odr-fonts.h"
#define GROUND 0x0a0c10
#define SURFACE 0x181a1e
#define DIALOG 0x202228
#define LINE 0x2e3036
#define TEXT 0xececec
#define BODY 0xd0d2d5
#define MUTED 0xa3a6ab
#define DIM 0x70747c
#define FOCUS 0xff8000
#define WARN 0xe5484d
#define GREEN 0x28aa46
#define LINK 0xff9a2e

static void pixel(u32 *pixels, int x, int y, u32 color, unsigned int alpha)
{
	if (x < 0 || x >= ODR_WIDTH || y < 0 || y >= ODR_HEIGHT || !alpha) return;
	u32 *dst = &pixels[y * ODR_WIDTH + x], result = 0;
	for (int shift = 0; shift <= 16; shift += 8) {
		unsigned int a = (color >> shift) & 255, b = (*dst >> shift) & 255;
		result |= ((a * alpha + b * (255 - alpha) + 127) / 255) << shift;
	}
	*dst = result;
}

static void rect(u32 *pixels, int x, int y, int w, int h, u32 color)
{
	for (int row = 0; row < h; row++) for (int col = 0; col < w; col++) pixel(pixels, x + col, y + row, color, 255);
}

static u32 blend(u32 from, u32 to, unsigned int amount)
{
	u32 result = 0;
	for (int shift = 0; shift <= 16; shift += 8) {
		unsigned int a = (from >> shift) & 255, b = (to >> shift) & 255;
		result |= ((a * (255 - amount) + b * amount + 127) / 255) << shift;
	}
	return result;
}

/* Rounded graphite cards, matching the THAMER 7 surfaces. */
static void round_rect(u32 *pixels, int x, int y, int w, int h, int radius, u32 color)
{
	if (w <= 0 || h <= 0) return;
	if (radius < 0) radius = 0;
	if (radius > w / 2) radius = w / 2;
	if (radius > h / 2) radius = h / 2;
	rect(pixels, x + radius, y, w - radius * 2, h, color);
	rect(pixels, x, y + radius, radius, h - radius * 2, color);
	rect(pixels, x + w - radius, y + radius, radius, h - radius * 2, color);
	for (int dy = 0; dy < radius; dy++) for (int dx = 0; dx < radius; dx++) {
		int ddx = radius - dx, ddy = radius - dy;
		if (ddx * ddx + ddy * ddy > radius * radius) continue;
		pixel(pixels, x + dx, y + dy, color, 255);
		pixel(pixels, x + w - 1 - dx, y + dy, color, 255);
		pixel(pixels, x + dx, y + h - 1 - dy, color, 255);
		pixel(pixels, x + w - 1 - dx, y + h - 1 - dy, color, 255);
	}
}

static void round_frame(u32 *pixels, int x, int y, int w, int h, int radius, u32 border, u32 fill)
{
	round_rect(pixels, x, y, w, h, radius, border);
	round_rect(pixels, x + 1, y + 1, w - 2, h - 2, radius > 1 ? radius - 1 : 0, fill);
}

/* Portable parts adapted from gfx.h; no UART/MMIO/cache operations. */
static u32 utf8_next(const char **s)
{
	const u8 *p = (const u8 *)*s;
	u32 c = *p++;
	int need = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : c >= 0x80 ? -1 : 0;
	if (need < 0) { c = '?'; need = 0; } else if (need) c &= 0x3f >> need;
	while (need--) { if ((*p & 0xc0) != 0x80) { c = '?'; break; } c = c << 6 | (*p++ & 0x3f); }
	*s = (const char *)p;
	return c;
}

static int glyph_index(const struct font *f, u32 c)
{
	int lo = 0, hi = f->count - 1;
	while (lo <= hi) { int mid = (lo + hi) / 2; if (f->codes[mid] == c) return mid; if (f->codes[mid] < c) lo = mid + 1; else hi = mid - 1; }
	return -1;
}

static const struct glyph *glyph_of(const struct font *f, u32 c)
{
	int i = glyph_index(f, c);
	return &f->g[i < 0 ? glyph_index(f, '?') : i];
}

static int text_width(const struct font *f, const char *t)
{
	int width = 0;
	while (*t) width += glyph_of(f, utf8_next(&t))->adv;
	return width;
}

static void text(u32 *pixels, const struct font *f, int x, int y, const char *t, u32 color, int right)
{
	int pen = x;
	while (*t) {
		const struct glyph *g = glyph_of(f, utf8_next(&t));
		const u8 *bits = f->bits + g->off;
		int stride = f->bpp == 8 ? g->w : (g->w + 1) / 2;
		if (pen + g->xoff + g->w > right) break;
		for (int row = 0; row < g->h; row++) for (int col = 0; col < g->w; col++) {
			u32 alpha;
			if (f->bpp == 8) alpha = bits[row * stride + col];
			else { u32 v = bits[row * stride + col / 2]; alpha = (col & 1 ? v & 15 : v >> 4) * 17; }
			pixel(pixels, pen + g->xoff + col, y + g->yoff + row, color, alpha);
		}
		pen += g->adv;
	}
}

static void center(u32 *pixels, const struct font *f, int y, const char *t, u32 color)
{
	/* Ellipsize at code point boundaries instead of overflowing long titles. */
	char clipped[256]; size_t size = strlen(t);
	if (size >= sizeof(clipped)) size = sizeof(clipped) - 1;
	memcpy(clipped, t, size); clipped[size] = 0;
	if (text_width(f, clipped) > 1100) {
		while (size && text_width(f, clipped) + text_width(f, "...") > 1100) { do { size--; } while (size && ((unsigned char)clipped[size] & 0xc0) == 0x80); clipped[size] = 0; }
		if (size + 3 < sizeof(clipped)) strcat(clipped, "...");
	}
	text(pixels, f, (ODR_WIDTH - text_width(f, clipped)) / 2, y, clipped, color, ODR_WIDTH - 50);
}

/* Console labels are set with a little air, like an instrument face. */
static void tracked(u32 *pixels, const struct font *f, int x, int y, const char *t, u32 color, int spacing)
{
	int pen = x;
	while (*t) {
		const struct glyph *g = glyph_of(f, utf8_next(&t));
		const u8 *bits = f->bits + g->off;
		int stride = f->bpp == 8 ? g->w : (g->w + 1) / 2;
		for (int row = 0; row < g->h; row++) for (int col = 0; col < g->w; col++) {
			u32 alpha;
			if (f->bpp == 8) alpha = bits[row * stride + col];
			else { u32 v = bits[row * stride + col / 2]; alpha = (col & 1 ? v & 15 : v >> 4) * 17; }
			pixel(pixels, pen + g->xoff + col, y + g->yoff + row, color, alpha);
		}
		pen += g->adv + spacing;
	}
}

static const char *model(const struct odr_state *s)
{
	return !strcmp(s->info.model, "one") ? "Dreambox One" : !strcmp(s->info.model, "two") ? "Dreambox Two" : "Unknown Dreambox";
}

/* A fixed console masthead: identity left, receiver right, one orange rule. */
static void header(u32 *pixels, const struct odr_state *s)
{
	char value[160];
	round_rect(pixels, 70, 26, 38, 38, 10, FOCUS);
	text(pixels, &font_far, 79, 31, "o.", GROUND, 108);
	text(pixels, &font_sel, 118, 34, "ODR", TEXT, 300);
	tracked(pixels, &font_tiny, 214, 52, "OPEN DREAM RESCUE", MUTED, 2);
	snprintf(value, sizeof(value), "%s   |   ODR %s", model(s), ODR_VERSION);
	int width = text_width(&font_tiny, value);
	text(pixels, &font_tiny, 1210 - width, 52, value, MUTED, 1210);
	rect(pixels, 70, 88, 1140, 1, LINE);
	round_rect(pixels, 70, 86, 92, 3, 1, FOCUS);
}

static void slot_menu(u32 *pixels, const struct odr_state *s)
{
	char value[192];
	tracked(pixels, &font_far, 70, 132, "INSTALLED IMAGES", TEXT, 2);
	snprintf(value, sizeof(value), "%zu SLOTS", s->count);
	text(pixels, &font_tiny, 1210 - text_width(&font_tiny, value), 142, value, MUTED, 1210);
	rect(pixels, 70, 166, 1140, 1, LINE);
	if (!s->count) {
		text(pixels, &font_far, 70, 210, s->sd_recovery ? "Recovery SD" : "No bootable slots found", BODY, 1210);
		text(pixels, &font_tiny, 70, 252, s->sd_recovery ? "Open the web interface for GPT recovery." : "The web interface remains available.", MUTED, 1210);
		return;
	}
	const size_t visible = 6;
	const int row_y = 194, row_h = 54;
	size_t top = s->selected > 2 ? s->selected - 2 : 0;
	if (top + visible > s->count) top = s->count > visible ? s->count - visible : 0;
	for (size_t row = 0; row < visible && top + row < s->count; row++) {
		size_t index = top + row;
		const struct odr_slot *slot = &s->slots[index];
		int y = row_y + (int)row * row_h;
		bool focused = index == s->selected;
		round_frame(pixels, 70, y - 12, 1140, 46, 10, focused ? 0x5a3a12 : LINE, focused ? 0x24180a : 0x15171b);
		if (focused) round_rect(pixels, 70, y - 12, 3, 46, 1, FOCUS);
		snprintf(value, sizeof(value), "%02u", slot->number);
		text(pixels, &font_head, 84, y - 7, value, focused ? FOCUS : DIM, 160);
		text(pixels, &font_list, 186, y - 4, slot->label, focused ? TEXT : BODY, 850);
		snprintf(value, sizeof(value), "%s%.1f GiB   /dev/%s", slot->active ? "RUNNING   " : "", (double)slot->sectors / 2097152.0, slot->device);
		text(pixels, &font_tiny, 1210 - text_width(&font_tiny, value), y - 2, value, slot->active ? GREEN : focused ? MUTED : DIM, 1210);
	}
}

static void diagnostics(u32 *pixels, const struct odr_state *s)
{
	char value[192];
	round_frame(pixels, 140, 160, 1000, 352, 14, LINE, SURFACE);
	round_rect(pixels, 180, 160, 140, 2, 1, FOCUS);
	center(pixels, &font_list, 187, "Device & diagnostics", TEXT);
	snprintf(value, sizeof(value), "%s  |  %s  |  %zu Slots", model(s), rescue_layout_name(s->info.layout), s->count);
	center(pixels, &font_far, 247, value, BODY);
	snprintf(value, sizeof(value), "Rescue version: %s  |  MAC: %s", s->info.version[0] ? s->info.version : "unknown", s->info.mac[0] ? s->info.mac : "unknown");
	center(pixels, &font_tiny, 291, value, MUTED);
	center(pixels, &font_far, 341, "ODR " ODR_VERSION " | Open Dream Rescue", BODY);
	center(pixels, &font_tiny, 416, s->access[0] ? s->access : "Open the web interface for recovery options.", BODY);
	center(pixels, &font_tiny, 461, "OK: Ethernet settings  |  INFO / BACK: slot list", LINK);
}

static void ethernet(u32 *pixels, const struct odr_state *s)
{
	char value[192];
	round_frame(pixels, 250, 150, 780, 360, 14, LINE, SURFACE);
	round_rect(pixels, 290, 150, 140, 2, 1, FOCUS);
	center(pixels, &font_list, 183, "Ethernet settings", TEXT);
	if (s->link_speed) snprintf(value, sizeof(value), "Current link: %u Mbit/s  |  %s duplex", s->link_speed, s->link_duplex);
	else snprintf(value, sizeof(value), "No Ethernet link detected");
	center(pixels, &font_tiny, 236, value, BODY);
	const char *names[] = {"Automatic", "100 Mbit/s", "1000 Mbit/s"};
	for (unsigned int i = 0; i < 3; i++) {
		int y = 284 + (int)i * 51;
		if (i == s->network_selected) {
			round_frame(pixels, 300, y - 8, 680, 46, 10, 0x5a3a12, 0x24180a);
			round_rect(pixels, 300, y - 8, 3, 46, 1, FOCUS);
		}
		center(pixels, &font_far, y, names[i], i == s->network_selected ? LINK : MUTED);
	}
	center(pixels, &font_tiny, 445, !strcmp(s->link_fallback, "100") ? "Automatic fallback to 100 Mbit/s is active." : "Automatic: try 100 Mbit/s after 60 seconds without DHCP.", BODY);
	snprintf(value, sizeof(value), "Recovery Wi-Fi: %s", s->wifi.message[0] ? s->wifi.message : "not available");
	center(pixels, &font_tiny, 480, value, !strcmp(s->wifi.state, "ready") ? GREEN : MUTED);
}

static void signal_meter(u32 *pixels, int x, int y, int dbm, u32 color)
{
	int level = dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1;
	for (int i = 0; i < 4; i++) {
		int height = 4 + i * 4;
		rect(pixels, x + i * 7, y - height, 4, height, i < level ? color : DIM);
	}
}

static void wifi_setup_list(u32 *pixels, const struct odr_state *s)
{
	char value[192];
	tracked(pixels, &font_far, 70, 132, "CONNECT TO YOUR WI-FI", TEXT, 2);
	text(pixels, &font_tiny, 70, 170, "Select your home network, then enter its password.", MUTED, 1210);
	size_t total = s->wifi_scan_count + 2, visible = 9, top = 0;
	if (s->wifi_scan_selected >= visible) {
		top = s->wifi_scan_selected - visible + 1;
		if (top + visible > total) top = total > visible ? total - visible : 0;
	}
	if (!s->wifi_scan_count) text(pixels, &font_far, 70, 210, "No Wi-Fi networks found.", MUTED, 1210);
	int row_start = s->wifi_scan_count ? 210 : 270;
	for (size_t row = 0; row < visible && top + row < total; row++) {
		size_t index = top + row;
		int y = row_start + (int)row * 44;
		bool focused = index == s->wifi_scan_selected;
		round_frame(pixels, 70, y - 8, 1140, 38, 9, focused ? 0x5a3a12 : LINE, focused ? 0x24180a : 0x15171b);
		if (focused) round_rect(pixels, 70, y - 8, 3, 38, 1, FOCUS);
		if (index < s->wifi_scan_count) {
			const struct odr_wifi_network *network = &s->wifi_scan[index];
			text(pixels, &font_far, 100, y, network->ssid, !network->supported ? DIM : focused ? TEXT : BODY, 830);
			snprintf(value, sizeof(value), "%d", network->signal);
			text(pixels, &font_tiny, 860 - text_width(&font_tiny, value), y + 6, value, MUTED, 860);
			signal_meter(pixels, 880, y + 12, network->signal, !network->supported ? DIM : focused ? LINK : MUTED);
			snprintf(value, sizeof(value), "%s%s", network->security, network->supported ? "" : "  UNSUPPORTED");
			text(pixels, &font_tiny, 930, y + 6, value, !network->supported ? DIM : focused ? LINK : MUTED, 1210);
		} else {
			const char *label = index == s->wifi_scan_count ? "Scan again" : "Use ODR hotspot (no Wi-Fi)";
			text(pixels, &font_far, 100, y, label, focused ? LINK : MUTED, 1210);
		}
	}
	const char *notice = s->wifi_hint[0] ? s->wifi_hint : s->wifi.message;
	if (notice[0] && strcmp(notice, "Select your Wi-Fi network on the TV."))
		text(pixels, &font_tiny, 70, 610, notice, !strcmp(s->wifi.state, "failed") ? WARN : MUTED, 1210);
}

static void wifi_setup_password(u32 *pixels, const struct odr_state *s)
{
	char value[160];
	tracked(pixels, &font_far, 70, 120, "PASSWORD", TEXT, 2);
	text(pixels, &font_far, 70, 158, s->wifi_selected_ssid, BODY, 1210);
	text(pixels, &font_tiny, 70, 192, "Arrows move, OK types, digits on the remote type directly.", MUTED, 1210);
	round_frame(pixels, 70, 212, 1140, 46, 10, LINE, 0x15171b);
	if (s->wifi_password_length) {
		const char *shown = s->wifi_password;
		if (strlen(shown) > 52) shown += strlen(shown) - 52;
		snprintf(value, sizeof(value), "%s%s", strlen(s->wifi_password) > 52 ? "..." : "", shown);
		center(pixels, &font_far, 226, value, TEXT);
	} else center(pixels, &font_far, 226, "Enter the password", DIM);
	const int x0 = 210, y0 = 280, cw = 86, ch = 52, gap = 6;
	for (unsigned int row = 0; row < ODR_OSK_ROWS; row++) {
		if (row < 4) {
			for (unsigned int col = 0; col < ODR_OSK_COLS; col++) {
				int x = x0 + (int)col * (cw + gap), y = y0 + (int)row * (ch + gap);
				bool focused = row == s->wifi_osk_row && col == s->wifi_osk_col;
				round_frame(pixels, x, y, cw, ch, 8, focused ? FOCUS : LINE, focused ? FOCUS : DIALOG);
				char cell = odr_osk_char(s->wifi_osk_page, row, col);
				if (cell) {
					char label[2] = {cell, 0};
					text(pixels, &font_list, x + (cw - text_width(&font_list, label)) / 2, y + 10, label, focused ? GROUND : TEXT, x + cw);
				}
			}
		} else {
			for (unsigned int action = 0; action < 5; action++) {
				unsigned int col = action * 2;
				int x = x0 + (int)col * (cw + gap), y = y0 + (int)row * (ch + gap), width = 2 * cw + gap;
				bool focused = row == s->wifi_osk_row && col == s->wifi_osk_col;
				round_frame(pixels, x, y, width, ch, 8, focused ? FOCUS : LINE, focused ? FOCUS : DIALOG);
				const char *label = odr_osk_action(s->wifi_osk_page, col);
				text(pixels, &font_tiny, x + (width - text_width(&font_tiny, label)) / 2, y + 19, label, focused ? GROUND : TEXT, x + width);
			}
		}
	}
	const char *notice = s->wifi_hint[0] ? s->wifi_hint : s->wifi.message;
	if (notice[0] && strcmp(notice, "Select your Wi-Fi network on the TV.") &&
	    strcmp(notice, "Recovery Wi-Fi is not available."))
		text(pixels, &font_tiny, 70, 610, notice, !strcmp(s->wifi.state, "failed") ? WARN : BODY, 1210);
}

static void wifi_setup_connecting(u32 *pixels, const struct odr_state *s)
{
	round_frame(pixels, 200, 210, 880, 210, 14, LINE, SURFACE);
	round_rect(pixels, 240, 210, 140, 2, 1, FOCUS);
	tracked(pixels, &font_far, 240, 250, "CONNECTING", TEXT, 2);
	text(pixels, &font_far, 240, 290, s->wifi_selected_ssid, BODY, 1040);
	if (s->wifi.message[0]) text(pixels, &font_tiny, 240, 340, s->wifi.message, MUTED, 1040);
	text(pixels, &font_tiny, 240, 380, "The recovery page appears when the connection is ready.", MUTED, 1040);
}

static void wifi_setup(u32 *pixels, const struct odr_state *s)
{
	if (s->wifi_step == ODR_WIFI_PASSWORD) wifi_setup_password(pixels, s);
	else if (s->wifi_step == ODR_WIFI_CONNECTING) wifi_setup_connecting(pixels, s);
	else wifi_setup_list(pixels, s);
	rect(pixels, 0, 640, ODR_WIDTH, 43, SURFACE);
	rect(pixels, 0, 640, ODR_WIDTH, 1, LINE);
	const char *controls = "UP / DOWN   choose      OK   select      INFO   scan again";
	if (s->wifi_step == ODR_WIFI_PASSWORD) controls = "OK   type      BACK   cancel      CONNECT   join Wi-Fi";
	else if (s->wifi_step == ODR_WIFI_CONNECTING) controls = "Please wait ...";
	center(pixels, &font_tiny, 654, controls, BODY);
}

int odr_render(const struct odr_state *s, u32 *pixels)
{
	if (!pixels || s->count > ODR_MAX_SLOTS || (s->count && s->selected >= s->count)) return -1;
	for (int y = 0; y < ODR_HEIGHT; y++) {
		u32 color = blend(0x14161b, GROUND, (unsigned int)(y * 255 / (ODR_HEIGHT - 1)));
		for (int x = 0; x < ODR_WIDTH; x++) pixels[y * ODR_WIDTH + x] = color;
	}
	header(pixels, s);
	if (!strcmp(s->wifi.mode, "setup")) { wifi_setup(pixels, s); return 0; }
	if (s->page == ODR_DIAGNOSTICS) diagnostics(pixels, s);
	else if (s->page == ODR_NETWORK) ethernet(pixels, s);
	else if (s->page == ODR_INSTALL || s->page == ODR_MAINTENANCE) {
		round_frame(pixels, 180, 200, 920, 160, 14, LINE, SURFACE);
		round_rect(pixels, 220, 200, 140, 2, 1, FOCUS);
		center(pixels, &font_list, 242, odr_page_name(s->page), TEXT);
		center(pixels, &font_far, 308, "Use the web interface for these tasks.", BODY);
	} else slot_menu(pixels, s);
	/* No countdown or automatic choice: a safe-area status rail. */
	round_frame(pixels, 70, 544, 1140, 88, 12, LINE, SURFACE);
	round_rect(pixels, 70, 544, 3, 88, 1, FOCUS);
	char web_url[160], wifi_url[64];
	if (s->url[0] && s->web_port && s->web_port != 80)
		snprintf(web_url, sizeof(web_url), "%.*s:%u/", (int)strlen(s->url) - 1, s->url, s->web_port);
	else snprintf(web_url, sizeof(web_url), "%s", s->url);
	if (!strcmp(s->wifi.state, "ready") && !strcmp(s->wifi.mode, "sta")) {
		char value[192];
		rect(pixels, 88, 580, 8, 8, GREEN);
		tracked(pixels, &font_tiny, 106, 570, "HOME WI-FI", GREEN, 2);
		text(pixels, &font_far, 270, 566, s->wifi.ssid, TEXT, 800);
		if (s->web_port && s->web_port != 80) snprintf(wifi_url, sizeof(wifi_url), "http://%s:%u/", s->wifi.address, s->web_port);
		else snprintf(wifi_url, sizeof(wifi_url), "http://%s/", s->wifi.address);
		text(pixels, &font_list, 1210 - text_width(&font_list, wifi_url), 562, wifi_url, LINK, 1210);
		text(pixels, &font_tiny, 70, 598, "Connected. Telnet and FTP are off on this network.", MUTED, 800);
		if (web_url[0] && strcmp(web_url, wifi_url)) {
			snprintf(value, sizeof(value), "LAN  %s", web_url);
			text(pixels, &font_tiny, 1210 - text_width(&font_tiny, value), 598, value, MUTED, 1210);
		}
	} else if (!strcmp(s->wifi.state, "ready")) {
		char value[192];
		rect(pixels, 88, 580, 8, 8, FOCUS);
		tracked(pixels, &font_tiny, 106, 570, "HOTSPOT", FOCUS, 2);
		text(pixels, &font_far, 270, 566, s->wifi.ssid, TEXT, 800);
		if (s->web_port && s->web_port != 80) snprintf(wifi_url, sizeof(wifi_url), "http://%s:%u/", s->wifi.address, s->web_port);
		else snprintf(wifi_url, sizeof(wifi_url), "http://%s/", s->wifi.address);
		text(pixels, &font_list, 1210 - text_width(&font_list, wifi_url), 562, wifi_url, LINK, 1210);
		snprintf(value, sizeof(value), "PASSWORD   %s", s->wifi.password);
		text(pixels, &font_tiny, 70, 598, value, TEXT, 800);
		text(pixels, &font_tiny, 1210 - text_width(&font_tiny, "Local access only. No Internet."), 598, "Local access only. No Internet.", MUTED, 1210);
	} else {
		tracked(pixels, &font_tiny, 70, 570, "WEB INTERFACE", MUTED, 2);
		if (web_url[0]) text(pixels, &font_far, 70, 596, web_url, LINK, 1210);
		else text(pixels, &font_far, 70, 596, s->wifi.message[0] ? s->wifi.message : "Waiting for a network address ...", MUTED, 1210);
	}
	rect(pixels, 0, 640, ODR_WIDTH, 43, 0x101216);
	rect(pixels, 0, 640, ODR_WIDTH, 1, LINE);
	rect(pixels, 0, 641, ODR_WIDTH, 1, 0x1a1c21);
	const char *controls = "INFO   diagnostics      UP / DOWN   select      OK   start      DIGITS   jump";
	if (s->page == ODR_NETWORK) controls = "UP / DOWN   link speed      OK   apply      BACK   diagnostics";
	else if (s->page == ODR_DIAGNOSTICS) controls = "OK   Ethernet settings      INFO / BACK   return";
	else if (s->sd_recovery) controls = "INFO   diagnostics      ARROWS   select      OK   details";
	else if (!s->rescue) controls = "ARROWS / DIGITS   select      OK   details      INFO   diagnostics";
	center(pixels, &font_tiny, 654, controls, BODY);
	if (s->modal) {
		for (int i = 0; i < ODR_WIDTH * ODR_HEIGHT; i++) pixels[i] = (pixels[i] & 0xfefefe) >> 1;
		round_frame(pixels, 180, 250, 920, 220, 14, LINE, DIALOG);
		round_rect(pixels, 220, 250, 140, 2, 1, FOCUS);
		center(pixels, &font_list, 277, s->page == ODR_NETWORK ? "Ethernet settings" : s->page == ODR_DIAGNOSTICS ? "Diagnostics" : s->rescue ? "Start image" : "Image slot", TEXT);
		center(pixels, &font_tiny, 339, s->message, BODY);
		center(pixels, &font_far, 413, s->busy || s->boot_requested || s->network_requested ? "Please wait ..." : s->confirm_network ? "OK: apply  |  BACK: cancel" : s->confirm_boot ? "OK: start now  |  BACK: cancel" : "OK / BACK: return", LINK);
	}
	return 0;
}

int odr_save_ppm(const char *path, const u32 *pixels)
{
	FILE *file = fopen(path, "wbx");
	if (!file) return -1;
	bool ok = fprintf(file, "P6\n%d %d\n255\n", ODR_WIDTH, ODR_HEIGHT) > 0;
	for (int y = 0; y < ODR_HEIGHT && ok; y++) {
		u8 row[ODR_WIDTH * 3];
		for (int x = 0; x < ODR_WIDTH; x++) { u32 color = pixels[y * ODR_WIDTH + x]; row[x * 3] = color >> 16; row[x * 3 + 1] = color >> 8; row[x * 3 + 2] = color; }
		ok = fwrite(row, 1, sizeof(row), file) == sizeof(row);
	}
	if (fclose(file)) ok = false;
	return ok ? 0 : -1;
}
