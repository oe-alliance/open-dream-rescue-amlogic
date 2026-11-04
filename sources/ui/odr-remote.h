#ifndef ODR_REMOTE_H
#define ODR_REMOTE_H
#include <stdbool.h>
#include <stdint.h>
#include "odr-state.h"
struct odr_remote { int key, source; bool known, held; uint64_t pressed, last, next; };
bool odr_remote_event(struct odr_remote *remote, int source, int key, int value, uint64_t now);
#endif
