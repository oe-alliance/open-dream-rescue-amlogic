/* SPDX-License-Identifier: GPL-3.0-only
 * Read-only framebuffer snapshot for the rescue web interface.
 * The helper never changes the display mode, the framebuffer or the tty. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_WIDTH 1280U
#define MAX_HEIGHT 720U

struct image {
	unsigned int width, height;
	unsigned int *pixels;
};

static bool field_valid(const struct fb_bitfield *field, unsigned int bits)
{
	return field->length > 0 && field->length <= 8 && !field->msb_right &&
	       field->offset <= bits && field->length <= bits - field->offset;
}

static unsigned int component(unsigned int value, const struct fb_bitfield *field)
{
	unsigned int maximum = (1U << field->length) - 1U;
	return ((value & maximum) * 255U + maximum / 2U) / maximum;
}

static bool decode(const struct fb_var_screeninfo *var, const struct fb_fix_screeninfo *fix,
                   const unsigned char *memory, struct image *image)
{
	unsigned int bytes = var->bits_per_pixel / 8U;
	if (fix->type != FB_TYPE_PACKED_PIXELS || fix->visual != FB_VISUAL_TRUECOLOR ||
	    (var->bits_per_pixel != 16U && var->bits_per_pixel != 32U) || var->nonstd ||
	    var->xres < 320U || var->yres < 200U || var->xres > 4096U || var->yres > 2160U ||
	    !field_valid(&var->red, var->bits_per_pixel) || !field_valid(&var->green, var->bits_per_pixel) ||
	    !field_valid(&var->blue, var->bits_per_pixel) || !var->red.length || !var->green.length || !var->blue.length ||
	    (unsigned long long)(var->xoffset + var->xres) * bytes > fix->line_length ||
	    (unsigned long long)(var->yoffset + var->yres) * fix->line_length > fix->smem_len) return false;

	unsigned int scale_width = MAX_WIDTH, scale_height = var->yres * MAX_WIDTH / var->xres;
	if (scale_height > MAX_HEIGHT) {
		scale_height = MAX_HEIGHT;
		scale_width = var->xres * MAX_HEIGHT / var->yres;
	}
	if (!scale_width || !scale_height) return false;
	image->width = scale_width;
	image->height = scale_height;
	image->pixels = malloc((size_t)scale_width * scale_height * sizeof(*image->pixels));
	if (!image->pixels) return false;

	for (unsigned int y = 0; y < scale_height; y++) {
		unsigned int source_y = (unsigned long long)y * var->yres / scale_height + var->yoffset;
		const unsigned char *row = memory + (size_t)source_y * fix->line_length + (size_t)var->xoffset * bytes;
		for (unsigned int x = 0; x < scale_width; x++) {
			unsigned int source_x = (unsigned long long)x * var->xres / scale_width;
			uint32_t raw = 0;
			memcpy(&raw, row + (size_t)source_x * bytes, bytes);
			unsigned int red = component(raw >> var->red.offset, &var->red);
			unsigned int green = component(raw >> var->green.offset, &var->green);
			unsigned int blue = component(raw >> var->blue.offset, &var->blue);
			image->pixels[(size_t)y * scale_width + x] = (red << 16) | (green << 8) | blue;
		}
	}
	return true;
}

static bool write_le(FILE *file, uint32_t value, unsigned int bytes)
{
	unsigned char encoded[4];
	for (unsigned int i = 0; i < bytes; i++) encoded[i] = (unsigned char)(value >> (8U * i));
	return fwrite(encoded, 1, bytes, file) == bytes;
}

static bool save_bmp(const char *path, const struct image *image)
{
	unsigned int row = (image->width * 3U + 3U) & ~3U;
	uint32_t size = 54U + row * image->height;
	FILE *file = fopen(path, "wb");
	if (!file) return false;
	bool ok = fwrite("BM", 1, 2, file) == 2 && write_le(file, size, 4) && write_le(file, 0, 4) &&
	          write_le(file, 54, 4) && write_le(file, 40, 4) && write_le(file, image->width, 4) &&
	          write_le(file, image->height, 4) && write_le(file, 1, 2) && write_le(file, 24, 2) &&
	          write_le(file, 0, 4) && write_le(file, row * image->height, 4) &&
	          write_le(file, 2835, 4) && write_le(file, 2835, 4) && write_le(file, 0, 4) && write_le(file, 0, 4);
	unsigned char *line = ok ? calloc(1, row) : NULL;
	if (!line) ok = false;
	for (unsigned int y = 0; ok && y < image->height; y++) {
		const unsigned int *source = image->pixels + (size_t)(image->height - 1U - y) * image->width;
		for (unsigned int x = 0; x < image->width; x++) {
			line[x * 3U] = (unsigned char)(source[x] & 255U);
			line[x * 3U + 1] = (unsigned char)((source[x] >> 8) & 255U);
			line[x * 3U + 2] = (unsigned char)((source[x] >> 16) & 255U);
		}
		if (fwrite(line, 1, row, file) != row) ok = false;
	}
	free(line);
	if (fclose(file)) ok = false;
	if (!ok) unlink(path);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc != 2 || !*argv[1]) {
		fputs("Usage: odr-screenshot OUTPUT.bmp\n", stderr);
		return 64;
	}
	int fd = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		perror("open /dev/fb0");
		return 1;
	}
	struct fb_var_screeninfo var;
	struct fb_fix_screeninfo fix;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &var) || ioctl(fd, FBIOGET_FSCREENINFO, &fix)) {
		perror("framebuffer information");
		close(fd);
		return 1;
	}
	size_t length = fix.smem_len;
	if (length < (size_t)fix.line_length * var.yres || length > 64U * 1024U * 1024U) {
		fputs("Unsupported framebuffer size\n", stderr);
		close(fd);
		return 1;
	}
	unsigned char *memory = mmap(NULL, length, PROT_READ, MAP_SHARED, fd, 0);
	if (memory == MAP_FAILED) {
		perror("mmap /dev/fb0");
		close(fd);
		return 1;
	}
	struct image image = {0};
	bool ok = decode(&var, &fix, memory, &image) && save_bmp(argv[1], &image);
	if (!ok) {
		perror("framebuffer snapshot");
		fprintf(stderr, "No supported 16/32-bit packed framebuffer was found.\n");
	}
	free(image.pixels);
	munmap(memory, length);
	close(fd);
	return ok ? 0 : 1;
}
