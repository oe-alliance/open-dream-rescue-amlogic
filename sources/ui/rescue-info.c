#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "rescue-info.h"

static FILE *open_system_file(const char *root, const char *name)
{
	char path[4096];
	int length = snprintf(path, sizeof(path), "%s%s", root, name);

	if (length < 0 || (size_t)length >= sizeof(path))
		return NULL;
	return fopen(path, "rb");
}

static bool read_system_line(const char *root, const char *name, char *text, size_t size)
{
	FILE *file = open_system_file(root, name);
	bool result = false;

	text[0] = '\0';
	if (file != NULL) {
		if (fgets(text, size, file) != NULL) {
			size_t length = strlen(text);
			bool complete = length < size - 1 || text[length - 1] == '\n' || feof(file);
			if (!complete) {
				int c = fgetc(file);
				while (c != EOF && c != '\n' && isspace((unsigned char)c))
					c = fgetc(file);
				complete = c == EOF || c == '\n';
			}
			while (length > 0 && isspace((unsigned char)text[length - 1]))
				text[--length] = '\0';
			result = complete && length > 0;
		}
		fclose(file);
	}
	if (!result)
		text[0] = '\0';
	return result;
}

static bool valid_version(const char *text)
{
	const unsigned char *p = (const unsigned char *)text;

	if (*p == '\0')
		return false;
	for (; *p != '\0'; p++)
		if (!isalnum(*p) && *p != '.' && *p != '-' && *p != '_')
			return false;
	return true;
}

static void read_version(struct rescue_info *info, const char *root)
{
	char line[512];
	FILE *file;

	if (read_system_line(root, "/etc/rescue-version", info->version, sizeof(info->version)) &&
	    valid_version(info->version))
		return;
	info->version[0] = '\0';
	/* Read the existing web version as data; never source or execute the file. */
	file = open_system_file(root, "/usr/share/recovery-web/include/environment.inc");
	if (file != NULL) {
		while (fgets(line, sizeof(line), file) != NULL) {
			char *p = line;
			char *end;
			char quote = '\0';
			size_t length;
			if (strchr(line, '\n') == NULL && !feof(file)) {
				int c;
				while ((c = fgetc(file)) != '\n' && c != EOF)
					;
				continue;
			}

			while (isspace((unsigned char)*p))
				p++;
			if (strncmp(p, "version=", 8))
				continue;
			p += 8;
			if (*p == '\'' || *p == '"')
				quote = *p++;
			end = p;
			while (*end && (quote ? *end != quote : !isspace((unsigned char)*end)))
				end++;
			if (quote && *end != quote)
				continue;
			length = end - p;
			if (length == 0 || length >= sizeof(info->version))
				continue;
			if (quote)
				end++;
			while (isspace((unsigned char)*end))
				end++;
			if (*end != '\0' && *end != '#')
				continue;
			memcpy(info->version, p, length);
			info->version[length] = '\0';
			if (valid_version(info->version))
				break;
			info->version[0] = '\0';
		}
		fclose(file);
	}
}

void rescue_info_read(struct rescue_info *info, const char *root)
{
	char value[64];
	FILE *file;
	unsigned char signature[8];
	size_t i;

	memset(info, 0, sizeof(*info));
	if (read_system_line(root, "/proc/stb/info/model", value, sizeof(value)) &&
	    (!strcmp(value, "one") || !strcmp(value, "two")))
		memcpy(info->model, value, 4);
	/* Display cache produced by the rescue's independent model identification. */
	if (!info->model[0] && read_system_line(root, "/run/odr/model", value, sizeof(value)) &&
	    (!strcmp(value, "one") || !strcmp(value, "two")))
		memcpy(info->model, value, 4);
	read_version(info, root);
	if (read_system_line(root, "/sys/class/net/eth0/address", value, sizeof(value)) && strlen(value) == 17) {
		bool valid = true;
		for (i = 0; i < 17; i++)
			if (i % 3 == 2 ? value[i] != ':' : !isxdigit((unsigned char)value[i]))
				valid = false;
		if (valid) {
			for (i = 0; i < 17; i++)
				info->mac[i] = toupper((unsigned char)value[i]);
		}
	}
	/* Display-only detection: read the primary GPT signature, never mount or write. */
	if (read_system_line(root,"/run/odr/boot-profile",value,sizeof(value)) && strcmp(value,"internal")) return;
	file = open_system_file(root, "/dev/mmcblk0");
	if (file != NULL) {
		if (fseek(file, 512, SEEK_SET) == 0 && fread(signature, 1, sizeof(signature), file) == sizeof(signature))
			info->layout = memcmp(signature, "EFI PART", 8) == 0 ? RESCUE_LAYOUT_GPT : RESCUE_LAYOUT_LEGACY;
		fclose(file);
	}
}

const char *rescue_layout_name(enum rescue_layout layout)
{
	switch (layout) {
	case RESCUE_LAYOUT_GPT:
		return "GPT";
	case RESCUE_LAYOUT_LEGACY:
		return "LEGACY";
	default:
		return "UNKNOWN";
	}
}

void rescue_title(const struct rescue_info *info, char *text, size_t size)
{
	char model[sizeof(info->model)];
	size_t i;
	const char *layout = info->layout == RESCUE_LAYOUT_UNKNOWN ? "" : rescue_layout_name(info->layout);

	for (i = 0; i < sizeof(model); i++)
		model[i] = toupper((unsigned char)info->model[i]);
	snprintf(text, size, "%s%s%s%sRESCUE%s%s", model, model[0] ? " " : "", layout,
	         layout[0] ? " " : "", info->version[0] ? " #" : " MODE", info->version);
}

int rescue_ethernet_carrier(const char *root)
{
	char value[8];

	if (read_system_line(root, "/sys/class/net/eth0/carrier", value, sizeof(value))) {
		if (!strcmp(value, "0"))
			return 0;
		if (!strcmp(value, "1"))
			return 1;
	}
	return -1;
}
