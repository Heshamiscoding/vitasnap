// Small square previews for the gallery grid.
#pragma once
#include <stddef.h>
#define THUMB_SIDE 240
// Turns a PNG or JPEG (already in memory) into a small square JPEG.
// Returns 1 and a malloc'd *out on success, 0 if the picture cannot be used.
// For a PNG it also makes *view, a full-size JPEG that is lighter to send
// than the original (left NULL if that would not be smaller).
int thumb_make(const unsigned char *data, size_t len, unsigned char **out, size_t *out_len,
	unsigned char **view, size_t *view_len);
// The same square preview from a video frame: brightness first, then colour (NV12).
int thumb_from_nv12(const unsigned char *frame, int width, int height, unsigned char **out, size_t *out_len);
