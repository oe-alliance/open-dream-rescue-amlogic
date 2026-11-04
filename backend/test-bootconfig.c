/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "bootconfig.h"

int main(void)
{
	char out[70000], error[256];
	const char *config = "\xef\xbb\xbf# kept\r\ntimeout=5\r\ndefault=0\r\n[One]\r\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\r\narg=${bootargs}\r\n[Recovery]\r\ncmd=imgread kernel recovery ${loadaddr} 0;bootm;\r\n[Six]\r\ncmd=ext4load mmc 1:10 1080000 /boot/kernel.img;bootm;\r\narg=custom-video";
	int n = odr_bootconfig_select(config, strlen(config), 10, "/dev/mmcblk0p10", out, sizeof(out), error, sizeof(error));
	assert(n > 0 && (size_t)n == strlen(out));
	assert(strstr(out,"default=1\ntimeout=5\n# kept")==out && strstr(out,"[Six]")<strstr(out,"[Recovery]"));
	assert(strstr(out, "arg=custom-video\n"));
	assert(strstr(out, "arg=${bootargs}\r\n"));
	assert(!strstr(out, "timeout=0") && !strstr(out, "default=0"));
	assert(odr_bootconfig_select(config, strlen(config), 9, "/dev/mmcblk0p9", out, sizeof(out), error, sizeof(error)) < 0);
	assert(odr_bootconfig_select(config, strlen(config), 0, "/dev/mmcblk0p0", out, sizeof(out), error, sizeof(error)) < 0);
	assert(odr_bootconfig_select(config, strlen(config), 10, "/dev/mmcblk0p10", out, 5, error, sizeof(error)) < 0);
	const char *duplicate = "[A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n[B]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n";
	assert(odr_bootconfig_select(duplicate, strlen(duplicate), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) < 0);
	const char *sd = "[SD]\ncmd=ext4load mmc 0:5 1080000 /boot/kernel.img;bootm;\n";
	assert(odr_bootconfig_select(sd, strlen(sd), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) < 0);
	const char *malformed = "[broken\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n";
	assert(odr_bootconfig_select(malformed, strlen(malformed), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) < 0);
	const char *commands = "[A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\ncmd=reset\n";
	assert(odr_bootconfig_select(commands, strlen(commands), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) < 0);
	assert(odr_bootconfig_select("a\0b", 3, 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) < 0);
	const char *tail = "[A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;erase something;\n";
	assert(odr_bootconfig_select(tail, strlen(tail), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) > 0);
	assert(!strstr(out, "erase") && strstr(out, ";bootm 1080000;"));
	assert(odr_bootconfig_install(config,strlen(config),10,"/dev/mmcblk0p10","OpenATV 8.1",out,sizeof(out),error,sizeof(error))>0);
	assert(strstr(out,"default=0\ntimeout=5\n")==out && !strstr(out,"default=2"));
	assert(strstr(out,"[OpenATV 8.1]\n") && strstr(out,"[One]\r\n") && strstr(out,"[Recovery]\r\n"));
	assert(odr_bootconfig_install(config,strlen(config),10,"/dev/mmcblk0p10","bad]\ncmd=reset",out,sizeof(out),error,sizeof(error))<0);
	const char *roots[] = {
		"arg=root=/dev/mmcblk0p6", "arg=root=/dev/mmcblk1p5", "arg=root=UUID=unknown",
		"arg=root=/dev/mmcblk0p5 root=/dev/mmcblk0p5", "arg=video\narg=other"
	};
	char bad[1024];
	for (size_t i = 0; i < sizeof(roots)/sizeof(roots[0]); i++) {
		snprintf(bad, sizeof(bad), "[A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n%s\n", roots[i]);
		assert(odr_bootconfig_select(bad, strlen(bad), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) < 0);
	}
	snprintf(bad, sizeof(bad), "[A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\narg=root=/dev/mmcblk0p5 logo=ok\n");
	assert(odr_bootconfig_select(bad, strlen(bad), 5, "/dev/mmcblk0p5", out, sizeof(out), error, sizeof(error)) > 0);
	const char *old="timeout=0\ndefault=0\n[Dreambox Recovery]\ncmd=imgread kernel recovery ${loadaddr} 0;bootm;\n[A]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;\n[B]\ncmd=ext4load mmc 1:6 1080000 /boot/kernel.img;bootm;";
	assert(odr_bootconfig_install(old,strlen(old),5,"/dev/mmcblk0p5","One",out,sizeof(out),error,sizeof(error))>0 && strstr(out,"default=2\ntimeout=5\n")==out && strstr(out,"[B]")<strstr(out,"[Dreambox Recovery]"));
	assert(odr_bootconfig_select(old,strlen(old),5,"/dev/mmcblk0p5",out,sizeof(out),error,sizeof(error))>0 && strstr(out,"default=0\ntimeout=5\n")==out);
	puts("PASS boot selection: recovery last, default identity preserved, 5-second timeout, p10, malformed/duplicate/SD entries rejected");
	return 0;
}
