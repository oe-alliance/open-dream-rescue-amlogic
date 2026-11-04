#ifndef ODR_RENDER_H
#define ODR_RENDER_H
#include <stdint.h>
#include "odr-state.h"
/* Packed 0x00RRGGBB canvas, independent of framebuffer pixel layout. */
int odr_render(const struct odr_state *state, uint32_t *pixels);
int odr_save_ppm(const char *path, const uint32_t *pixels);
#endif
