// Cameras can save a photo lying on its side, with a note (EXIF) saying how to turn it.
#pragma once
#include <stddef.h>
// The note in a JPEG: 1 to 8, or 1 (leave as it is) if there is none or it looks wrong.
int orient_read(const unsigned char *data, size_t len);
// Copies a side x side RGB square from `in` to `out`, turned the way the note says.
void orient_square(const unsigned char *in, unsigned char *out, int side, int orientation);
