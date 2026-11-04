/* Linux input adaptation of dreambox-bootmenu's IR/BT handover and hold policy.
 * Copyright (C) 2026 OE-Alliance; SPDX-License-Identifier: GPL-3.0-only */
#include "odr-remote.h"

bool odr_remote_event(struct odr_remote *r, int source, int key, int value, uint64_t now)
{
	if (key < 0 || value < 0 || value > 2) return false;
	if (!value) { if (r->known && r->key == key && r->source == source) r->held = false; return false; }
	if (value == 1) {
		/* The same physical press can arrive first via IR and then via BT. */
		if (r->known && r->key == key && r->source != source && now >= r->last && now - r->last < 250) {
			r->source = source; r->held = true; r->last = now; return false;
		}
		if (r->known && r->held && r->key == key && r->source == source) return false;
		r->key = key; r->source = source; r->known = true; r->held = true;
		r->pressed = r->last = now; r->next = now + 400;
		return true;
	}
	if (!r->held || r->source != source || r->key != key) return false;
	r->last = now;
	/* Only up/down repeat. In particular OK and EXIT never repeat. */
	if ((key != ODR_UP && key != ODR_DOWN) || now < r->next) return false;
	r->next = now + 80;
	return true;
}
