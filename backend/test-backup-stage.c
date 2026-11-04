/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include "backup-stage.h"
int main(void)
{
	const char *job="/run/odr/backup-0123456789abcdef0123456789abcdef",*image="/run/odr/image-aB09Xz";
	assert(odr_backup_stage(job,"backup.tar.gz",true) && odr_backup_stage(job,"backup.tar.gz",false));
	assert(odr_backup_stage(image,"input",false));
	assert(!odr_backup_stage(image,"input",true) && !odr_backup_stage(job,"input",false));
	assert(!odr_backup_stage(image,"plan",false) && !odr_backup_stage(image,"../input",false));
	assert(!odr_backup_stage("/run/odr/image-ab/cd1","input",false) && !odr_backup_stage("/tmp/image-aB09Xz","input",false));
	assert(!odr_backup_stage("/run/odr/image-aB09Xz/extra","input",false) && !odr_backup_stage("/run/odr/backup-fake","backup.tar.gz",false));
	puts("PASS private RAM destinations: slot copy and downloadable backups, wrong directory, leaf, job ID and settings input rejected");
}
