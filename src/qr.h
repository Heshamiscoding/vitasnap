// Small QR code maker: version 3 (29x29), error correction L, up to 53 bytes.
#pragma once
#define QR_SIZE 29
// Fills m[y][x] with 1 for dark. Returns 0 if the text is too long.
int qr_make(const char *text, unsigned char m[QR_SIZE][QR_SIZE]);
