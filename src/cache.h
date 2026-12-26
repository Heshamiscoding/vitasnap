// Saved previews, so each one is only made once. They live in VitaSnap's own folder.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Names a preview after the file it came from: a changed file gets a new name.
uint64_t cache_key(const char *path, long long size, unsigned long long when);
// 1 if a saved preview was read. *view stays NULL if none was saved. Both are malloc'd.
int cache_load(uint64_t key, unsigned char **jpg, size_t *len, unsigned char **view, size_t *view_len);
void cache_save(uint64_t key, const unsigned char *jpg, size_t len, const unsigned char *view, size_t view_len);
// Deletes saved previews whose photo or video is gone.
void cache_prune(const uint64_t *keep, int n);
