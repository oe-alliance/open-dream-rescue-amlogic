/* SPDX-License-Identifier: GPL-3.0-only */
#define ODR_NRF52_TEST
#include "nrf52.c"
#include <assert.h>

static FILE *fixture(const char *contents)
{
	FILE *file=tmpfile();assert(file);assert(fputs(contents,file)>=0);rewind(file);return file;
}

static void check_hex(const char *contents,bool expected)
{
	struct nrf_image *image=malloc(sizeof(*image));assert(image);FILE *file=fixture(contents);
	assert(hex_image(file,image)==expected);fclose(file);free(image);
}

int main(void)
{
	const char *valid=":0400000001020304F2\n:00000001FF\n";
	check_hex(valid,true);
	check_hex(":0400000001020304F3\n:00000001FF\n",false); /* Checksum */
	check_hex(":0400000001020304F2\n",false); /* Missing EOF */
	check_hex(":00000001FF\n",false); /* No firmware */
	check_hex(":0400000001020304F2\n:00000001FF\n:00000001FF\n",false);
	check_hex(":0400000001020304F2\n:0400000001020304F2\n:00000001FF\n",false);
	check_hex(":020000040008F2\n:0400000001020304F2\n:00000001FF\n",false); /* >512 KiB */
	check_hex(":0400010001020304F1\n:00000001FF\n",false); /* Unaligned */
	check_hex(":040000000102030GF2\n:00000001FF\n",false);
	check_hex(":04000000010203F2\n:00000001FF\n",false);
	check_hex(":0400000001020304F2\r\n:00000001FF\r\n",true);
	check_hex(":020000020000FC\n:0400000001020304F2\n:00000001FF\n",true);
	FILE *file=fixture(valid);struct nrf_image *image=malloc(sizeof(*image));assert(image);
	assert(hex_image(file,image));assert(image->count==4 && word(image->bytes)==0x04030201);
	assert(image->bytes[4]==0xff && page_used(image,0) && !page_used(image,4096));fclose(file);free(image);
	assert(parity(0)==0 && parity(UINT32_MAX)==0 && parity(1)==1 && parity(0x12345678)==1);
	assert(request_byte(false,true,0)==0xa5); /* DPIDR read request */
	for(unsigned int ap=0;ap<2;ap++)for(unsigned int read=0;read<2;read++)for(unsigned int address=0;address<16;address+=4) {
		unsigned int request=request_byte(ap,read,address);
		assert((request&0xc1)==0x81);assert(parity((request>>1)&31)==0);
		assert(((request>>1)&1)==ap && ((request>>2)&1)==read && ((request>>1)&12)==address);
	}
	puts("PASS Intel HEX checksum/bounds/overlap/alignment/EOF, erased-page defaults and all SWD request encodings; no hardware accessed");return 0;
}
