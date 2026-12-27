// Reads only the one number it needs. Every position is checked against the
// length before it is read, because the file could be damaged or made to mislead.
#include <string.h>
#include "orient.h"

static unsigned get16(const unsigned char *p, int little) {
	return little ? p[0] | (unsigned)p[1] << 8 : (unsigned)p[0] << 8 | p[1];
}

static unsigned long get32(const unsigned char *p, int little) {
	return little ? get16(p, 1) | (unsigned long)get16(p + 2, 1) << 16
	              : (unsigned long)get16(p, 0) << 16 | get16(p + 2, 0);
}

// `t` is the TIFF block inside the EXIF note, `n` its length.
static int from_tiff(const unsigned char *t, size_t n) {
	if (n < 8) return 1;
	int little = t[0] == 'I' && t[1] == 'I';
	if (!little && !(t[0] == 'M' && t[1] == 'M')) return 1;
	if (get16(t + 2, little) != 42) return 1;
	size_t at = get32(t + 4, little);
	if (at > n - 2) return 1;
	unsigned count = get16(t + at, little);
	at += 2;
	for (unsigned i = 0; i < count && n - at >= 12; i++, at += 12) {
		if (get16(t + at, little) != 0x0112) continue; // not the orientation entry
		unsigned v = get16(t + at + 8, little);
		return get16(t + at + 2, little) == 3 && v >= 1 && v <= 8 ? (int)v : 1;
	}
	return 1;
}

int orient_read(const unsigned char *data, size_t len) {
	if (len < 4 || data[0] != 0xFF || data[1] != 0xD8) return 1;
	size_t at = 2;
	while (len - at >= 4 && data[at] == 0xFF) {
		unsigned kind = data[at + 1];
		if (kind == 0xDA || kind == 0xD9) break; // the picture itself starts: no note
		size_t part = get16(data + at + 2, 0); // includes these two length bytes
		if (part < 2 || part > len - at - 2) break;
		if (kind == 0xE1 && part >= 8 && !memcmp(data + at + 4, "Exif\0\0", 6))
			return from_tiff(data + at + 10, part - 8);
		at += 2 + part;
	}
	return 1;
}

void orient_square(const unsigned char *in, unsigned char *out, int side, int orientation) {
	int n = side - 1;
	for (int y = 0; y < side; y++) {
		for (int x = 0; x < side; x++) {
			int sx = x, sy = y;
			switch (orientation) {
			case 2: sx = n - x; break;
			case 3: sx = n - x; sy = n - y; break;
			case 4: sy = n - y; break;
			case 5: sx = y; sy = x; break;
			case 6: sx = y; sy = n - x; break;
			case 7: sx = n - y; sy = n - x; break;
			case 8: sx = n - y; sy = x; break;
			}
			memcpy(out + ((size_t)y * side + x) * 3, in + ((size_t)sy * side + sx) * 3, 3);
		}
	}
}
