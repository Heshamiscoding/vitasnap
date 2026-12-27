// The only files VitaSnap writes: small previews in ux0:data/vitasnap/thumbs.
// It never writes to or deletes from the picture folders.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/io/dirent.h>
#include "cache.h"

#define FOLDER "ux0:/data/vitasnap/thumbs"
#define MAX_SMALL (200 * 1024)
#define MAX_VIEW (2 * 1024 * 1024)
#define MAX_STALE 1000

// The leading number goes up when previews are made differently, so old ones are redone.
uint64_t cache_key(const char *path, long long size, unsigned long long when) {
	char text[320];
	snprintf(text, sizeof(text), "2|%s|%lld|%llu", path, size, when);
	uint64_t h = 1469598103934665603ULL; // FNV-1a
	for (const char *p = text; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ULL;
	return h;
}

static void name_of(char *out, size_t cap, uint64_t key, const char *ending) {
	snprintf(out, cap, FOLDER "/%08x%08x.%s", (unsigned)(key >> 32), (unsigned)key, ending);
}

// Reads a whole saved picture. Anything too big or cut short is ignored.
static unsigned char *read_file(const char *name, size_t max, size_t *len) {
	SceUID f = sceIoOpen(name, SCE_O_RDONLY, 0);
	if (f < 0) return NULL;
	unsigned char *data = malloc(max + 1);
	size_t got = 0;
	while (data && got <= max) {
		int n = sceIoRead(f, data + got, max + 1 - got);
		if (n <= 0) break;
		got += (size_t)n;
	}
	sceIoClose(f);
	if (!data || got < 4 || got > max || data[0] != 0xFF || data[1] != 0xD8 ||
	    data[got - 2] != 0xFF || data[got - 1] != 0xD9) { // not a whole JPEG
		free(data);
		return NULL;
	}
	unsigned char *fit = realloc(data, got);
	*len = got;
	return fit ? fit : data;
}

// Written under a temporary name first, so a half-written file is never used.
static void write_file(const char *name, const unsigned char *data, size_t len) {
	char tmp[96];
	snprintf(tmp, sizeof(tmp), "%s.tmp", name);
	SceUID f = sceIoOpen(tmp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
	if (f < 0) return;
	size_t done = 0;
	while (done < len) {
		int n = sceIoWrite(f, data + done, len - done);
		if (n <= 0) break;
		done += (size_t)n;
	}
	sceIoClose(f);
	sceIoRemove(name);
	if (done != len || sceIoRename(tmp, name) < 0) sceIoRemove(tmp);
}

int cache_load(uint64_t key, unsigned char **jpg, size_t *len, unsigned char **view, size_t *view_len) {
	char name[80];
	name_of(name, sizeof(name), key, "jpg");
	*jpg = read_file(name, MAX_SMALL, len);
	if (!*jpg) return 0;
	name_of(name, sizeof(name), key, "view");
	*view = read_file(name, MAX_VIEW, view_len);
	return 1;
}

void cache_save(uint64_t key, const unsigned char *jpg, size_t len, const unsigned char *view, size_t view_len) {
	sceIoMkdir("ux0:/data", 0777);
	sceIoMkdir("ux0:/data/vitasnap", 0777);
	sceIoMkdir(FOLDER, 0777);
	char name[80];
	name_of(name, sizeof(name), key, "view"); // the small one last: it marks the pair as complete
	if (view && view_len <= MAX_VIEW) write_file(name, view, view_len);
	name_of(name, sizeof(name), key, "jpg");
	if (len <= MAX_SMALL) write_file(name, jpg, len);
}

void cache_prune(const uint64_t *keep, int n) {
	static char stale[MAX_STALE][32];
	int n_stale = 0;
	SceUID d = sceIoDopen(FOLDER);
	if (d < 0) return;
	SceIoDirent e;
	memset(&e, 0, sizeof(e));
	while (n_stale < MAX_STALE && sceIoDread(d, &e) > 0) {
		// only ever touch names this app made: 16 hex digits and a known ending
		if (strspn(e.d_name, "0123456789abcdef") == 16 && e.d_name[16] == '.' && strlen(e.d_name) < sizeof(stale[0])) {
			const char *end = e.d_name + 16;
			int wanted = 0;
			if (!strcmp(end, ".jpg") || !strcmp(end, ".view")) {
				uint64_t key = strtoull(e.d_name, NULL, 16);
				for (int i = 0; i < n && !wanted; i++) wanted = keep[i] == key;
			}
			if (!wanted) strcpy(stale[n_stale++], e.d_name);
		}
		memset(&e, 0, sizeof(e));
	}
	sceIoDclose(d);
	for (int i = 0; i < n_stale; i++) {
		char name[96];
		snprintf(name, sizeof(name), FOLDER "/%s", stale[i]);
		sceIoRemove(name);
	}
}
