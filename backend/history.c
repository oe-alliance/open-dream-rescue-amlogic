/* SPDX-License-Identifier: GPL-3.0-only
 * Small persistent summary of the last recovery operations. The full job log
 * stays in RAM; only the action, state, target and UTC time are retained. */
#define _GNU_SOURCE
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "data-store.h"

#define MAX_LINES 100
#define MAX_LINE 512

static bool safe_field(const char *value, size_t length)
{
	if (!length || length >= MAX_LINE) return false;
	for (size_t i = 0; i < length; i++) if ((unsigned char)value[i] < 32 || (unsigned char)value[i] > 126) return false;
	return true;
}

static bool json_text(FILE *file, const char *text)
{
	fputc('"', file);
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		if (*p == '"' || *p == '\\') fprintf(file, "\\%c", *p);
		else if (*p < 32) fprintf(file, "\\u%04x", *p);
		else fputc(*p, file);
	}
	fputc('"', file);
	return !ferror(file);
}

static bool save_line(struct odr_data_store *store, const char *id, const char *action, const char *state, const char *target, char *error, size_t error_size)
{
	if (!safe_field(id, strlen(id)) || !safe_field(action, strlen(action)) || !safe_field(state, strlen(state)) || !safe_field(target, strlen(target)) || strchr(id, '\t') || strchr(action, '\t') || strchr(state, '\t') || strchr(target, '\t')) {
		snprintf(error, error_size, "Invalid operation history fields."); return false;
	}
	char path[8192];
	if (!odr_data_path(store, "odr-history.tsv", path, sizeof(path))) return false;
	char timestamp[32];
	time_t now = time(NULL);
	struct tm value;
	if (!gmtime_r(&now, &value) || !strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%SZ", &value)) return false;
	FILE *file = fopen(path, "r");
	char lines[MAX_LINES][MAX_LINE];
	size_t count = 0;
	if (file) {
		while (count < MAX_LINES && fgets(lines[count], sizeof(lines[count]), file)) {
			lines[count][strcspn(lines[count], "\r\n")] = 0;
			if (*lines[count]) count++;
		}
		fclose(file);
	}
	char *temporary = NULL;
	size_t temporary_size = 0;
	FILE *output = open_memstream(&temporary, &temporary_size);
	if (!output) { snprintf(error, error_size, "Cannot prepare operation history."); return false; }
	size_t first = count >= MAX_LINES ? 1 : 0;
	for (size_t i = first; i < count; i++) fprintf(output, "%s\n", lines[i]);
	fprintf(output, "%s\t%s\t%s\t%s\t%s\n", timestamp, id, action, state, target);
	bool ok = !ferror(output);
	if (fclose(output)) ok = false;
	if (ok) {
		char next[8192];
		snprintf(next, sizeof(next), "%s.next", path);
		int fd = open(next, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
		ok = fd >= 0 && write(fd, temporary, temporary_size) == (ssize_t)temporary_size;
		if (fd >= 0 && fsync(fd)) ok = false;
		if (fd >= 0 && close(fd)) ok = false;
		if (ok && rename(next, path)) ok = false;
		if (!ok) unlink(next);
	}
	free(temporary);
	if (!ok) snprintf(error, error_size, "Cannot write operation history.");
	return ok;
}

static bool list_history(struct odr_data_store *store, const char *output_path, char *error, size_t error_size)
{
	char path[8192];
	if (!odr_data_path(store, "odr-history.tsv", path, sizeof(path))) return false;
	FILE *input = fopen(path, "r");
	FILE *output = fopen(output_path, "w");
	if (!output) { if (input) fclose(input); snprintf(error, error_size, "Cannot write operation history."); return false; }
	fputs("{\"entries\":[", output);
	bool first = true, ok = true;
	char line[MAX_LINE];
	while (input && fgets(line, sizeof(line), input)) {
		line[strcspn(line, "\r\n")] = 0;
		char *fields[5] = {0};
		char *at = line;
		for (unsigned int i = 0; i < 5; i++) {
			fields[i] = at;
			char *tab = i < 4 ? strchr(at, '\t') : NULL;
			if (i < 4) { if (!tab) { ok = false; break; } *tab = 0; at = tab + 1; }
		}
		if (!ok || !fields[0] || !fields[1] || !fields[2] || !fields[3] || !fields[4]) break;
		if (!first) fputc(',', output);
		first = false;
		fputs("{\"time\":", output); json_text(output, fields[0]);
		fputs(",\"id\":", output); json_text(output, fields[1]);
		fputs(",\"action\":", output); json_text(output, fields[2]);
		fputs(",\"state\":", output); json_text(output, fields[3]);
		fputs(",\"target\":", output); json_text(output, fields[4]); fputc('}', output);
	}
	if (input) fclose(input);
	fputs("]}\n", output);
	if (ferror(output)) ok = false;
	if (fclose(output)) ok = false;
	if (!ok) snprintf(error, error_size, "Cannot finish operation history.");
	return ok;
}

int main(int argc, char **argv)
{
	struct odr_data_store store;
	char error[256] = "Operation history failed.";
	if (argc == 6 && !strcmp(argv[1], "--save")) {
		if (!odr_data_open(&store, true, error, sizeof(error))) { fprintf(stderr, "%s\n", error); return 1; }
		bool ok = save_line(&store, argv[2], argv[3], argv[4], argv[5], error, sizeof(error));
		char close_error[256] = "";
		if (!odr_data_close(&store, close_error, sizeof(close_error))) { fprintf(stderr, "%s\n", close_error); ok = false; }
		if (!ok) fprintf(stderr, "%s\n", error);
		return ok ? 0 : 1;
	}
	if (argc == 3 && !strcmp(argv[1], "--list")) {
		if (!odr_data_open(&store, false, error, sizeof(error))) { fprintf(stderr, "%s\n", error); return 1; }
		bool ok = list_history(&store, argv[2], error, sizeof(error));
		char close_error[256] = "";
		if (!odr_data_close(&store, close_error, sizeof(close_error))) { fprintf(stderr, "%s\n", close_error); ok = false; }
		if (!ok) fprintf(stderr, "%s\n", error);
		return ok ? 0 : 1;
	}
	fputs("Usage: odr-history --save ID ACTION STATE TARGET\n       odr-history --list OUTPUT.json\n", stderr);
	return 64;
}
