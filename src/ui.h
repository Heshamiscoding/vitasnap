// The Vita screen, drawn by hand: smooth lines, no font files and no libraries.
#ifndef VITASNAP_UI_H
#define VITASNAP_UI_H
#include <stdint.h>
#include "qr.h"

#define UI_WIDTH 960
#define UI_HEIGHT 544

// The box around the lens, so it can be redrawn on its own while it blinks.
#define UI_EYE_X 182
#define UI_EYE_Y 124
#define UI_EYE_W 40
#define UI_EYE_H 40

typedef struct {
	const char *pin, *address, *status, *version;
	const unsigned char (*qr)[QR_SIZE]; // NULL: no code
	float eye;                          // the lens: 0 closed, 1 wide open
} UiScreen;

// Draws the whole screen into UI_WIDTH x UI_HEIGHT pixels, `pitch` pixels per line.
void ui_render(uint32_t *pixels, int pitch, const UiScreen *screen);
// Redraws only the lens.
void ui_eye(uint32_t *pixels, int pitch, float open);

#endif
