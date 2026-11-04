/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_BACKUP_STAGE_H
#define ODR_BACKUP_STAGE_H
#include <stdbool.h>
#include <string.h>

/* The API allocates backup-<job ID>/backup.tar.gz for downloads and
 * image-<mkdtemp ID>/input for copies that enter the image checker. */
static inline bool odr_backup_stage(const char *parent,const char *leaf,bool settings)
{
	static const char job[]="/run/odr/backup-",image[]="/run/odr/image-";
	if(!strncmp(parent,job,sizeof(job)-1)){
		const char *id=parent+sizeof(job)-1;
		return strlen(id)==32 && strspn(id,"0123456789abcdef")==32 && !strcmp(leaf,"backup.tar.gz");
	}
	if(!settings && !strncmp(parent,image,sizeof(image)-1)){
		const char *id=parent+sizeof(image)-1;
		return strlen(id)==6 && strspn(id,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")==6 && !strcmp(leaf,"input");
	}
	return false;
}
#endif
