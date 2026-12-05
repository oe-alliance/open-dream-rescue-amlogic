#ifndef ODR_PLATFORM_H
#define ODR_PLATFORM_H
#include "odr-state.h"
#include <linux/fb.h>
#include <stddef.h>
#include <stdint.h>
struct odr_fb {
	int fd, tty, tty_mode;
	struct fb_var_screeninfo var;
	struct fb_fix_screeninfo fix;
	unsigned char *saved, *frame;
	size_t size;
	bool saved_valid;
};
int odr_fb_open(struct odr_fb *fb);
int odr_fb_present(struct odr_fb *fb, const uint32_t *canvas);
void odr_fb_close(struct odr_fb *fb);
int odr_display_loop(struct odr_state *state, const char *input_path);
int odr_list_inputs(void);
int odr_monitor_inputs(unsigned int seconds);
#endif
