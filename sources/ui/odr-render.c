/* Linux adaptation of dreambox-bootmenu gfx.h/styles.h, OE-Alliance 2026.
 * SPDX-License-Identifier: GPL-3.0-only
 * Uses its 4-bit Roboto glyphs and centered scrolling selection. No logo,
 * raw hardware addresses, countdown, default boot or persistent writes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "odr-render.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
struct glyph { u8 w, h; s16 xoff, yoff; u8 adv; u32 off; };
struct font { const struct glyph *g; const u8 *bits; const u16 *codes; int ascent, height, count; };
#include "fonts/bootmenu-fonts.h"
#include "fonts/bootmenu-fonts-bold.h"
#include "fonts/bootmenu-fonts-small.h"
#define GROUND 0x0b1016
#define SURFACE 0x121a23
#define DIALOG 0x1a2530
#define LINE 0x253443
#define TEXT 0xe8edf2
#define BODY 0xc9d4de
#define MUTED 0x7d8fa1
#define DIM 0x506172
#define FOCUS 0x2b7fd9
#define WARN 0xf2b84b
#define GREEN 0x4cc26a
#define LINK 0x7cc4ff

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
		int stride = (g->w + 1) / 2;
		if (pen + g->xoff + g->w > right) break;
		for (int row = 0; row < g->h; row++) for (int col = 0; col < g->w; col++) {
			u32 v = bits[row * stride + col / 2];
			u32 alpha = (col & 1 ? v & 15 : v >> 4) * 17;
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

static const char *model(const struct odr_state *s)
{
	return !strcmp(s->info.model, "one") ? "Dreambox One" : !strcmp(s->info.model, "two") ? "Dreambox Two" : "Unknown Dreambox";
}

static void slot_menu(u32 *pixels, const struct odr_state *s)
{
	char buffer[160];
	if (!s->count) {
		center(pixels, &font_list, 270, s->sd_recovery ? "Recovery SD" : "No unambiguous image slots found", BODY);
		if(s->sd_recovery) center(pixels, &font_far, 327, s->status, MUTED);
		center(pixels, &font_far, s->sd_recovery ? 375 : 318, s->sd_recovery ? "Open the web interface for GPT recovery." : "The web interface remains available.", MUTED);
		return;
	}
	snprintf(buffer, sizeof(buffer), "Slot %u / %zu", s->slots[s->selected].number, s->count);
	center(pixels, &font_head, 183, buffer, BODY);
	/* Same centered wheel and near/far hierarchy as styles.h::draw_menu. */
	static const struct { int offset, y; } near[] = {{-2, 238}, {-1, 282}, {1, 422}, {2, 467}};
	for (size_t k = 0; k < sizeof(near) / sizeof(near[0]); k++) {
		int index = (int)s->selected + near[k].offset;
		if (index < 0 || index >= (int)s->count) continue;
		bool far = near[k].offset == -2 || near[k].offset == 2;
		center(pixels, far ? &font_far : &font_list, near[k].y, s->slots[index].label, far ? DIM : MUTED);
	}
	rect(pixels, 140, 333, 1000, 1, LINE);
	rect(pixels, 140, 333, 4, 70, FOCUS);
	rect(pixels, 140, 402, 1000, 1, LINE);
	center(pixels, &font_sel, 337, s->slots[s->selected].label, TEXT);
	snprintf(buffer, sizeof(buffer), "/dev/%s  |  %.1f GiB%s", s->slots[s->selected].device, (double)s->slots[s->selected].sectors / 2097152.0, s->slots[s->selected].active ? "  |  currently running" : "");
	center(pixels, &font_tiny, 380, buffer, s->slots[s->selected].active ? GREEN : MUTED);
}

static void diagnostics(u32 *pixels, const struct odr_state *s)
{
	char value[192];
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
	center(pixels, &font_list, 183, "Ethernet settings", TEXT);
	if (s->link_speed) snprintf(value, sizeof(value), "Current link: %u Mbit/s  |  %s duplex", s->link_speed, s->link_duplex);
	else snprintf(value, sizeof(value), "No Ethernet link detected");
	center(pixels, &font_tiny, 236, value, BODY);
	const char *names[] = {"Automatic", "100 Mbit/s", "1000 Mbit/s"};
	for (unsigned int i = 0; i < 3; i++) {
		int y = 284 + (int)i * 51;
		if (i == s->network_selected) rect(pixels, 300, y - 8, 680, 46, DIALOG);
		center(pixels, &font_far, y, names[i], i == s->network_selected ? LINK : MUTED);
	}
	center(pixels, &font_tiny, 445, !strcmp(s->link_fallback, "100") ? "Automatic fallback to 100 Mbit/s is active." : "Automatic: try 100 Mbit/s after 60 seconds without DHCP.", BODY);
	snprintf(value, sizeof(value), "Recovery Wi-Fi: %s", s->wifi.message[0] ? s->wifi.message : "not available");
	center(pixels, &font_tiny, 480, value, !strcmp(s->wifi.state, "ready") ? GREEN : MUTED);
}

static void wifi_setup_list(u32 *pixels, const struct odr_state *s)
{
	char value[192];
	center(pixels, &font_list, 120, "CONNECT TO YOUR WI-FI", TEXT);
	center(pixels, &font_tiny, 165, "Select your home network, then enter its password.", BODY);
	size_t total = s->wifi_scan_count + 2, visible = 9, top = 0;
	if (s->wifi_scan_selected >= visible) {
		top = s->wifi_scan_selected - visible + 1;
		if (top + visible > total) top = total > visible ? total - visible : 0;
	}
	if (!s->wifi_scan_count) center(pixels, &font_far, 235, "No Wi-Fi networks found.", MUTED);
	int row_start = s->wifi_scan_count ? 205 : 270;
	for (size_t row = 0; row < visible && top + row < total; row++) {
		size_t index = top + row;
		int y = row_start + (int)row * 44;
		bool focused = index == s->wifi_scan_selected;
		if (focused) {
			rect(pixels, 150, y - 6, 980, 38, DIALOG);
			rect(pixels, 150, y - 6, 4, 38, FOCUS);
		}
		if (index < s->wifi_scan_count) {
			const struct odr_wifi_network *network = &s->wifi_scan[index];
			text(pixels, &font_far, 180, y, network->ssid, !network->supported ? DIM : focused ? TEXT : BODY, 880);
			snprintf(value, sizeof(value), "%d dBm  |  %s%s", network->signal, network->security, network->supported ? "" : " (no PSK)");
			text(pixels, &font_tiny, 900, y + 6, value, !network->supported ? DIM : focused ? LINK : MUTED, 1130);
		} else {
			const char *label = index == s->wifi_scan_count ? "Scan again" : "Use ODR hotspot (no Wi-Fi)";
			text(pixels, &font_far, 180, y, label, focused ? LINK : MUTED, 1130);
		}
	}
	const char *notice = s->wifi_hint[0] ? s->wifi_hint : s->wifi.message;
	if (notice[0] && strcmp(notice, "Select your Wi-Fi network on the TV."))
		center(pixels, &font_tiny, 635, notice, !strcmp(s->wifi.state, "failed") ? WARN : MUTED);
}

static void wifi_setup_password(u32 *pixels, const struct odr_state *s)
{
	char title[160], value[160];
	snprintf(title, sizeof(title), "PASSWORD FOR %s", s->wifi_selected_ssid);
	center(pixels, &font_list, 100, title, TEXT);
	center(pixels, &font_tiny, 145, "Arrows move, OK types, digits on the remote type directly.", MUTED);
	rect(pixels, 250, 175, 780, 50, SURFACE);
	if (s->wifi_password_length) {
		const char *shown = s->wifi_password;
		if (strlen(shown) > 48) shown += strlen(shown) - 48;
		snprintf(value, sizeof(value), "%s%s", strlen(s->wifi_password) > 48 ? "..." : "", shown);
		center(pixels, &font_far, 190, value, TEXT);
	} else center(pixels, &font_far, 190, "Enter the password", DIM);
	const int x0 = 210, y0 = 250, cw = 86, ch = 54, gap = 6;
	for (unsigned int row = 0; row < ODR_OSK_ROWS; row++) {
		if (row < 4) {
			for (unsigned int col = 0; col < ODR_OSK_COLS; col++) {
				int x = x0 + (int)col * (cw + gap), y = y0 + (int)row * (ch + gap);
				bool focused = row == s->wifi_osk_row && col == s->wifi_osk_col;
				rect(pixels, x, y, cw, ch, focused ? FOCUS : SURFACE);
				char cell = odr_osk_char(s->wifi_osk_page, row, col);
				if (cell) {
					char label[2] = {cell, 0};
					text(pixels, &font_list, x + (cw - text_width(&font_list, label)) / 2, y + 10, label, TEXT, x + cw);
				}
			}
		} else {
			for (unsigned int action = 0; action < 5; action++) {
				unsigned int col = action * 2;
				int x = x0 + (int)col * (cw + gap), y = y0 + (int)row * (ch + gap), width = 2 * cw + gap;
				bool focused = row == s->wifi_osk_row && col == s->wifi_osk_col;
				rect(pixels, x, y, width, ch, focused ? FOCUS : SURFACE);
				const char *label = odr_osk_action(s->wifi_osk_page, col);
				text(pixels, &font_tiny, x + (width - text_width(&font_tiny, label)) / 2, y + 20, label, TEXT, x + width);
			}
		}
	}
	const char *notice = s->wifi_hint[0] ? s->wifi_hint : s->wifi.message;
	if (notice[0] && strcmp(notice, "Select your Wi-Fi network on the TV.") &&
	    strcmp(notice, "Recovery Wi-Fi is not available."))
		center(pixels, &font_tiny, 610, notice, !strcmp(s->wifi.state, "failed") ? WARN : BODY);
}

static void wifi_setup_connecting(u32 *pixels, const struct odr_state *s)
{
	char value[160];
	center(pixels, &font_list, 260, "CONNECTING ...", TEXT);
	snprintf(value, sizeof(value), "Network: %s", s->wifi_selected_ssid);
	center(pixels, &font_far, 330, value, BODY);
	if (s->wifi.message[0]) center(pixels, &font_tiny, 390, s->wifi.message, MUTED);
	center(pixels, &font_tiny, 450, "The recovery page appears when the connection is ready.", MUTED);
}

static void wifi_setup(u32 *pixels, const struct odr_state *s)
{
	center(pixels, &font_sel, 40, "ODR  |  Wi-Fi setup", TEXT);
	if (s->wifi_step == ODR_WIFI_PASSWORD) wifi_setup_password(pixels, s);
	else if (s->wifi_step == ODR_WIFI_CONNECTING) wifi_setup_connecting(pixels, s);
	else wifi_setup_list(pixels, s);
	rect(pixels, 0, 677, ODR_WIDTH, 43, SURFACE);
	center(pixels, &font_tiny, 691,
		s->wifi_step == ODR_WIFI_PASSWORD ? "OK: type   |   BACK: cancel   |   CONNECT: join Wi-Fi" :
		s->wifi_step == ODR_WIFI_CONNECTING ? "Please wait ..." :
		"UP / DOWN: choose   |   OK: select   |   INFO: scan again", BODY);
}

int odr_render(const struct odr_state *s, u32 *pixels)
{
	if (!pixels || s->count > ODR_MAX_SLOTS || (s->count && s->selected >= s->count)) return -1;
	for (int i = 0; i < ODR_WIDTH * ODR_HEIGHT; i++) pixels[i] = GROUND;
	if (!strcmp(s->wifi.mode, "setup")) { wifi_setup(pixels, s); return 0; }
	center(pixels, &font_sel, 48, "ODR  |  Open Dream Rescue", TEXT);
	char summary[128];
	snprintf(summary, sizeof(summary), "%s  |  %s  |  %s", model(s), s->sd_recovery ? "Recovery SD" : rescue_layout_name(s->info.layout), s->demo ? "Sample data" : "ODR " ODR_VERSION);
	center(pixels, &font_tiny, 111, summary, MUTED);
	if (s->page == ODR_DIAGNOSTICS) diagnostics(pixels, s);
	else if (s->page == ODR_NETWORK) ethernet(pixels, s);
	else if (s->page == ODR_INSTALL || s->page == ODR_MAINTENANCE) {
		center(pixels, &font_list, 242, odr_page_name(s->page), TEXT);
		center(pixels, &font_far, 308, "Use the web interface for these tasks.", BODY);
	} else slot_menu(pixels, s);
	/* No countdown or automatic choice: bottom stays dedicated to web access. */
	rect(pixels, 80, 524, 1120, 1, LINE);
	char web_url[160];
	if (s->url[0] && s->web_port && s->web_port != 80)
		snprintf(web_url, sizeof(web_url), "%.*s:%u/", (int)strlen(s->url) - 1, s->url, s->web_port);
	else snprintf(web_url, sizeof(web_url), "%s", s->url);
	if (!strcmp(s->wifi.state, "ready") && !strcmp(s->wifi.mode, "sta")) {
		char value[256], wifi_url[64];
		snprintf(value, sizeof(value), "HOME WI-FI  |  %s", s->wifi.ssid);
		center(pixels, &font_head, 538, value, BODY);
		center(pixels, &font_far, 574, "Connected to your home network", TEXT);
		if (s->web_port && s->web_port != 80) snprintf(wifi_url, sizeof(wifi_url), "http://%s:%u/", s->wifi.address, s->web_port);
		else snprintf(wifi_url, sizeof(wifi_url), "http://%s/", s->wifi.address);
		if (web_url[0] && strcmp(web_url, wifi_url)) snprintf(value, sizeof(value), "Wi-Fi: %s  |  LAN: %s", wifi_url, web_url);
		else snprintf(value, sizeof(value), "Open %s in your browser", wifi_url);
		center(pixels, &font_tiny, 609, value, LINK);
		center(pixels, &font_tiny, 642, "Reachable by every device on your home network.", MUTED);
	} else if (!strcmp(s->wifi.state, "ready")) {
		char value[256], wifi_url[64];
		snprintf(value, sizeof(value), "RECOVERY WI-FI  |  %s", s->wifi.ssid);
		center(pixels, &font_head, 538, value, BODY);
		snprintf(value, sizeof(value), "Password: %s", s->wifi.password);
		center(pixels, &font_far, 574, value, TEXT);
		if (s->web_port && s->web_port != 80) snprintf(wifi_url, sizeof(wifi_url), "http://%s:%u/", s->wifi.address, s->web_port);
		else snprintf(wifi_url, sizeof(wifi_url), "http://%s/", s->wifi.address);
		if (web_url[0] && strcmp(web_url, wifi_url)) snprintf(value, sizeof(value), "Wi-Fi: %s  |  LAN: %s", wifi_url, web_url);
		else snprintf(value, sizeof(value), "Open %s in your browser", wifi_url);
		center(pixels, &font_tiny, 609, value, LINK);
		center(pixels, &font_tiny, 642, "Local recovery access. This Wi-Fi does not provide Internet access.", MUTED);
	} else {
		center(pixels, &font_head, 548, "OPEN THE WEB INTERFACE IN YOUR BROWSER", BODY);
		center(pixels, &font_list, 585, web_url[0] ? web_url : "Waiting for a network address ...", LINK);
		center(pixels, &font_tiny, 629, s->url[0] ? "Upload or download an image and prepare recovery" : "No address? Press INFO, then OK for Ethernet settings.", MUTED);
		if (!strcmp(s->wifi.state, "starting") || !strcmp(s->wifi.state, "failed"))
			center(pixels, &font_tiny, 652, s->wifi.message, MUTED);
	}
	rect(pixels, 0, 677, ODR_WIDTH, 43, SURFACE);
	center(pixels, &font_tiny, 691, s->page == ODR_NETWORK ? "UP / DOWN: link speed   |   OK: apply   |   BACK: diagnostics" : s->page == ODR_DIAGNOSTICS ? "OK: Ethernet settings   |   INFO / BACK: return" : s->sd_recovery ? "INFO: diagnostics and Ethernet settings" : s->rescue ? "ARROWS / DIGITS: select slot   |   OK: confirm boot   |   INFO: diagnostics" : "ARROWS / DIGITS: select slot   |   OK: details   |   INFO: diagnostics", BODY);
	if (s->modal) {
		for (int i = 0; i < ODR_WIDTH * ODR_HEIGHT; i++) pixels[i] = (pixels[i] & 0xfefefe) >> 1;
		rect(pixels, 180, 250, 920, 220, LINE); rect(pixels, 182, 252, 916, 216, DIALOG);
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
