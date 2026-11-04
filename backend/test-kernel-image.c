/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mincrypt/sha.h"
#include "kernel-image.h"

int main(void)
{
	/* Binary input exercises the unsigned high-byte shift in mincrypt SHA-1. */
	unsigned char binary[64], digest[20];
	const unsigned char expected[20] = {0xff,0xc6,0x26,0x1e,0x48,0x7e,0xfa,0x8c,0x74,0x42,0x06,0x9f,0x71,0xac,0xfc,0x4a,0xa8,0x26,0x99,0x3d};
	memset(binary, 0xff, sizeof(binary));
	SHA_hash(binary, sizeof(binary), digest);
	assert(!memcmp(digest, expected, sizeof(digest)));
	unsigned char bytes[4096] = {0};
	char error[256];
	memcpy(bytes, "ANDROID!", 8);
	bytes[8] = 3; bytes[13] = 0; bytes[14] = 8; bytes[15] = 1;
	bytes[37] = 8;
	memcpy(bytes + 48, "one", 4);
	strcpy((char *)bytes + 64, "console=ttyS0 root=/dev/mmcblk0p5 rootwait");
	memcpy(bytes + 2048, "abc", 3);
	SHA_CTX sha;
	SHA_init(&sha); SHA_update(&sha, bytes + 2048, 3); SHA_update(&sha, bytes + 8, 4); SHA_update(&sha, bytes + 16, 4);
	memcpy(bytes + 576, SHA_final(&sha), 20);
	assert(odr_kernel_image(bytes, sizeof(bytes), "one", "/dev/mmcblk0p5", error, sizeof(error)));
	assert(!odr_kernel_image(bytes, sizeof(bytes), "two", "/dev/mmcblk0p5", error, sizeof(error)));
	assert(!odr_kernel_image(bytes, sizeof(bytes), "one", "/dev/mmcblk0p6", error, sizeof(error)));
	assert(!odr_kernel_image(bytes, sizeof(bytes) - 1, "one", "/dev/mmcblk0p5", error, sizeof(error)));
	bytes[2048] ^= 1;
	assert(!odr_kernel_image(bytes, sizeof(bytes), "one", "/dev/mmcblk0p5", error, sizeof(error)));
	bytes[2048] ^= 1;
	strcat((char *)bytes + 64, " root=/dev/mmcblk0p5");
	assert(!odr_kernel_image(bytes, sizeof(bytes), "one", "/dev/mmcblk0p5", error, sizeof(error)));
	memset(bytes + 64, 'x', 512);
	assert(!odr_kernel_image(bytes, sizeof(bytes), "one", "/dev/mmcblk0p5", error, sizeof(error)));
	puts("PASS kernel guard: model/root identity, payload checksum, truncated padding, duplicate root, terminated command line");
	return 0;
}
