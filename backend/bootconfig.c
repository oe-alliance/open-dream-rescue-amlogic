/* SPDX-License-Identifier: GPL-3.0-only */
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bootconfig.h"

struct config_line { const char *begin, *end, *next; };

static struct config_line next_line(const char *at, const char *end)
{
	struct config_line line = {at, at, at};
	while (line.end < end && *line.end != '\n') line.end++;
	line.next = line.end < end ? line.end + 1 : end;
	while (line.begin < line.end && isspace((unsigned char)*line.begin)) line.begin++;
	while (line.end > line.begin && isspace((unsigned char)line.end[-1])) line.end--;
	return line;
}

static bool key(struct config_line line, const char *name)
{
	size_t n = strlen(name);
	return (size_t)(line.end - line.begin) >= n && !memcmp(line.begin, name, n);
}

static int fail(char *error, size_t size, const char *message)
{
	snprintf(error, size, "%s", message);
	return -1;
}

static int edit(const char *input, size_t length, unsigned int partition, const char *root, const char *title,
                char *output, size_t capacity, char *error, size_t error_size)
{
	if (!partition || !root || !*root || length > 65536 || memchr(input, 0, length))
		return fail(error, error_size, "Invalid boot configuration or partition");
	if(title) {
		if(!*title || strlen(title)>127 || strpbrk(title,"[]"))return fail(error,error_size,"Invalid image title");
		for(const unsigned char *p=(const unsigned char *)title;*p;p++)if(*p<32 || *p==127)return fail(error,error_size,"Invalid image title");
	}
	const char *start = input, *end = input + length;
	if (length >= 3 && !memcmp(start, "\xef\xbb\xbf", 3)) start += 3;
	int section = -1, selected = -1;
	unsigned int matches = 0, commands = 0;
	bool found = false;
	for (const char *at = start; at < end; ) {
		struct config_line line = next_line(at, end);
		at = line.next;
		if (line.begin == line.end || *line.begin == '#' || *line.begin == ';') continue;
		if (*line.begin == '[') {
			if (found && commands != 1) return fail(error, error_size, "Ambiguous commands in selected entry");
			if (line.end - line.begin < 3 || line.end[-1] != ']' || memchr(line.begin + 1, ']', (size_t)(line.end - line.begin - 2)))
				return fail(error, error_size, "Malformed boot section");
			if (++section >= 128) return fail(error, error_size, "Too many boot entries");
			commands = 0; found = false;
		} else if (key(line, "cmd=")) {
			if (section < 0 || ++commands > 1) return fail(error, error_size, "Unexpected or duplicate boot command");
			char command[1024], address[64], kernel[128];
			unsigned int mmc, part;
			size_t n = (size_t)(line.end - line.begin - 4);
			if (n >= sizeof(command)) return fail(error, error_size, "Boot command too long");
			memcpy(command, line.begin + 4, n); command[n] = 0;
			if (sscanf(command, "ext4load mmc %u:%u %63s %127[^; \t\r\n]", &mmc, &part, address, kernel) == 4 &&
			    mmc == 1 && part == partition && !strcmp(kernel, "/boot/kernel.img")) {
				selected = section; found = true; matches++;
			}
		}
	}
	if (matches != 1 || (found && commands != 1))
		return fail(error, error_size, "No unique existing boot entry for the selected slot");
	int n = title?snprintf(output,capacity,"%s",""):snprintf(output, capacity, "default=%d\ntimeout=5\n", selected);
	if (n < 0 || (size_t)n >= capacity) return fail(error, error_size, "Output buffer too small");
	size_t used = (size_t)n;
	section = -1;
	unsigned int arguments = 0, roots = 0;
	for (const char *at = start; at < end; ) {
		const char *raw = at;
		struct config_line line = next_line(at, end);
		at = line.next;
		if (line.begin < line.end && *line.begin == '[') section++;
		if (!title && (key(line, "default=") || key(line, "timeout="))) continue;
		if(title && section==selected && line.begin<line.end && *line.begin=='[') {
			n=snprintf(output+used,capacity-used,"[%s]\n",title);
			if(n<0 || (size_t)n>=capacity-used)return fail(error,error_size,"Output buffer too small");
			used+=(size_t)n;continue;
		}
		if (section == selected && key(line, "arg=")) {
			if (++arguments > 1) return fail(error, error_size, "Duplicate arguments in selected entry");
			for (const char *p = line.begin + 4; p < line.end; ) {
				while (p < line.end && isspace((unsigned char)*p)) p++;
				const char *token = p;
				while (p < line.end && !isspace((unsigned char)*p)) p++;
				if (p - token >= 5 && !memcmp(token, "root=", 5) &&
				    (++roots > 1 || (size_t)(p - token - 5) != strlen(root) || memcmp(token + 5, root, strlen(root))))
					return fail(error, error_size, "Selected boot arguments refer to a different or ambiguous root filesystem");
			}
		}
		if (section == selected && key(line, "cmd=")) {
			n = snprintf(output + used, capacity - used,
			             "cmd=ext4load mmc 1:%u 1080000 /boot/kernel.img;bootm 1080000;\n", partition);
			if (n < 0 || (size_t)n >= capacity - used) return fail(error, error_size, "Output buffer too small");
			used += (size_t)n;
			continue;
		}
		size_t count = (size_t)(at - raw);
		if (count >= capacity - used) return fail(error, error_size, "Output buffer too small");
		memcpy(output + used, raw, count); used += count;
	}
	if (used && output[used - 1] != '\n') {
		if (used + 1 >= capacity) return fail(error, error_size, "Output buffer too small");
		output[used++] = '\n';
	}
	output[used] = 0;
	return (int)used;
}

/* Old ODR seeded recovery first. Reorder complete sections, and translate
 * the saved default by entry identity before editing the selected slot. */
static int normalized(const char *input,size_t length,unsigned part,const char *root,const char *title,
                      char *out,size_t cap,char *err,size_t es)
{
	if(length>65536 || memchr(input,0,length))return fail(err,es,"Invalid boot configuration");
	const char *at=input,*end=input+length,*sections[130];int count=0,recovery=-1,def=0;
	if(length>=3 && !memcmp(at,"\xef\xbb\xbf",3))at+=3;
	const char *start=at;
	int defs=0,timeouts=0,timeout=5;
	while(at<end){
		const char *raw=at;struct config_line l=next_line(at,end);at=l.next;
		if(l.begin<l.end && *l.begin=='['){
			if(count>=128)return fail(err,es,"Too many boot entries");
			sections[count++]=raw;
		}else if(count && key(l,"cmd=imgread kernel recovery ")){
			if(recovery>=0)return fail(err,es,"Duplicate recovery entries");
			recovery=count-1;
		}else if(!count && (key(l,"default=") || key(l,"timeout="))){
			bool d=key(l,"default=");const char *v=l.begin+8;
			if((d?++defs:++timeouts)>1 || v==l.end || l.end-v>3)return fail(err,es,"Invalid boot menu setting");
			int value=0;while(v<l.end){if(*v<'0'||*v>'9')return fail(err,es,"Invalid boot menu number");value=value*10+(*v++-'0');}
			if(d)def=value;else if(value)timeout=value;
		}
	}
	if(!count || def>=count)return fail(err,es,"Default boot entry is unavailable");
	sections[count]=end;
	if(recovery>=0){if(def==recovery)def=count-1;else if(def>recovery)def--;}
	char *buf=malloc(length+256);if(!buf)return fail(err,es,"Out of memory");
	size_t n=(size_t)sprintf(buf,"default=%d\ntimeout=%d\n",def,timeout);
	for(at=start;at<sections[0];){
		struct config_line l=next_line(at,sections[0]);
		if(!key(l,"default=") && !key(l,"timeout=")){size_t k=(size_t)(l.next-at);memcpy(buf+n,at,k);n+=k;}
		at=l.next;
	}
	for(int i=0;i<=count;i++){
		int index=i==count?recovery:i;if(index<0 || (i<count && i==recovery))continue;
		size_t k=(size_t)(sections[index+1]-sections[index]);memcpy(buf+n,sections[index],k);n+=k;
		if(buf[n-1]!='\n')buf[n++]='\n';
	}
	int result=edit(buf,n,part,root,title,out,cap,err,es);free(buf);return result;
}
int odr_bootconfig_select(const char *input,size_t length,unsigned int partition,const char *root,
                         char *output,size_t capacity,char *error,size_t error_size)
{
	return normalized(input,length,partition,root,NULL,output,capacity,error,error_size);
}

int odr_bootconfig_install(const char *input,size_t length,unsigned int partition,const char *root,const char *title,
                          char *output,size_t capacity,char *error,size_t error_size)
{
	if(!title)return fail(error,error_size,"An image title is required");
	return normalized(input,length,partition,root,title,output,capacity,error,error_size);
}
