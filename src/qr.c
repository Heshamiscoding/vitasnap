// Small QR code maker (ISO/IEC 18004), only what VitaSnap needs:
// version 3, error correction level L, byte mode, mask 0.
#include <string.h>
#include "qr.h"

#define DATA_BYTES 55
#define CHECK_BYTES 15

static unsigned char mul(unsigned char a, unsigned char b) { // multiply in GF(256)
	int r = 0;
	for (int i = 7; i >= 0; i--) {
		r = (r << 1) ^ ((r >> 7) * 0x11D);
		r ^= ((b >> i) & 1) * a;
	}
	return (unsigned char)r;
}

static void check_bytes(const unsigned char *data, unsigned char *out) { // Reed-Solomon
	unsigned char gen[CHECK_BYTES] = {0};
	unsigned char root = 1;
	gen[CHECK_BYTES - 1] = 1;
	for (int i = 0; i < CHECK_BYTES; i++) {
		for (int j = 0; j < CHECK_BYTES; j++) {
			gen[j] = mul(gen[j], root);
			if (j + 1 < CHECK_BYTES) gen[j] ^= gen[j + 1];
		}
		root = mul(root, 2);
	}
	memset(out, 0, CHECK_BYTES);
	for (int i = 0; i < DATA_BYTES; i++) {
		unsigned char f = data[i] ^ out[0];
		memmove(out, out + 1, CHECK_BYTES - 1);
		out[CHECK_BYTES - 1] = 0;
		for (int j = 0; j < CHECK_BYTES; j++) out[j] ^= mul(gen[j], f);
	}
}

static unsigned char used[QR_SIZE][QR_SIZE]; // squares that are not for data

static void put(unsigned char m[QR_SIZE][QR_SIZE], int x, int y, int dark) {
	if (x < 0 || y < 0 || x >= QR_SIZE || y >= QR_SIZE) return;
	m[y][x] = dark != 0;
	used[y][x] = 1;
}

static int far_from(int dx, int dy) { // ring number around a centre
	if (dx < 0) dx = -dx;
	if (dy < 0) dy = -dy;
	return dx > dy ? dx : dy;
}

int qr_make(const char *text, unsigned char m[QR_SIZE][QR_SIZE]) {
	int len = (int)strlen(text);
	if (len > DATA_BYTES - 2) return 0;

	// data: mode 0100, 8-bit length, the text, end mark, then filler
	unsigned char all[DATA_BYTES + CHECK_BYTES] = {0};
	all[0] = 0x40 | (len >> 4);
	all[1] = (unsigned char)(len << 4);
	for (int i = 0; i < len; i++) {
		unsigned char c = (unsigned char)text[i];
		all[i + 1] |= c >> 4;
		all[i + 2] = (unsigned char)(c << 4);
	}
	for (int i = len + 2; i < DATA_BYTES; i++) all[i] = (i - len - 2) % 2 ? 0x11 : 0xEC;
	check_bytes(all, all + DATA_BYTES);

	memset(m, 0, QR_SIZE * QR_SIZE);
	memset(used, 0, sizeof(used));
	for (int i = 0; i < QR_SIZE; i++) { // timing lines
		put(m, 6, i, i % 2 == 0);
		put(m, i, 6, i % 2 == 0);
	}
	const int corner[3][2] = {{3, 3}, {QR_SIZE - 4, 3}, {3, QR_SIZE - 4}};
	for (int c = 0; c < 3; c++) // the three big corner squares
		for (int dy = -4; dy <= 4; dy++)
			for (int dx = -4; dx <= 4; dx++) {
				int r = far_from(dx, dy);
				put(m, corner[c][0] + dx, corner[c][1] + dy, r != 2 && r != 4);
			}
	for (int dy = -2; dy <= 2; dy++) // the small square
		for (int dx = -2; dx <= 2; dx++) put(m, 22 + dx, 22 + dy, far_from(dx, dy) != 1);

	// format information: level L, mask 0, with its own check bits
	int fmt = 1 << 3, rem = fmt;
	for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
	int bits = ((fmt << 10) | rem) ^ 0x5412;
#define BIT(i) ((bits >> (i)) & 1)
	for (int i = 0; i <= 5; i++) put(m, 8, i, BIT(i));
	put(m, 8, 7, BIT(6));
	put(m, 8, 8, BIT(7));
	put(m, 7, 8, BIT(8));
	for (int i = 9; i < 15; i++) put(m, 14 - i, 8, BIT(i));
	for (int i = 0; i < 8; i++) put(m, QR_SIZE - 1 - i, 8, BIT(i));
	for (int i = 8; i < 15; i++) put(m, 8, QR_SIZE - 15 + i, BIT(i));
	put(m, 8, QR_SIZE - 8, 1);

	// place the bytes, two columns at a time, going up then down
	int n = 0, total = (DATA_BYTES + CHECK_BYTES) * 8;
	for (int right = QR_SIZE - 1; right >= 1; right -= 2) {
		if (right == 6) right = 5;
		for (int v = 0; v < QR_SIZE; v++)
			for (int j = 0; j < 2; j++) {
				int x = right - j;
				int y = ((right + 1) & 2) == 0 ? QR_SIZE - 1 - v : v;
				if (used[y][x]) continue;
				int dark = 0;
				if (n < total) dark = (all[n / 8] >> (7 - n % 8)) & 1;
				n++;
				m[y][x] = (unsigned char)(dark ^ ((x + y) % 2 == 0)); // mask 0
			}
	}
	return 1;
}
