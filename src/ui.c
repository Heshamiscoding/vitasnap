#include <math.h>
#include <string.h>
#include "ui.h"

#define WHITE 255
#define GRAY 138
#define DIM 100
#define MAX_SEGMENTS 400

static uint32_t *fb;
static int fb_pitch;

// Lines waiting to be drawn. Drawing them together means overlaps never get brighter.
static struct { float x1, y1, x2, y2; } seg[MAX_SEGMENTS];
static int n_seg;

static void line(float x1, float y1, float x2, float y2) {
	if (n_seg >= MAX_SEGMENTS) return;
	seg[n_seg].x1 = x1; seg[n_seg].y1 = y1; seg[n_seg].x2 = x2; seg[n_seg].y2 = y2;
	n_seg++;
}

static void blend(int x, int y, int gray, float alpha) {
	if (alpha <= 0 || x < 0 || y < 0 || x >= UI_WIDTH || y >= UI_HEIGHT) return;
	if (alpha > 1) alpha = 1;
	int old = fb[y * fb_pitch + x] & 0xFF;
	int v = (int)(old + (gray - old) * alpha + 0.5f);
	fb[y * fb_pitch + x] = 0xFF000000u | (uint32_t)v * 0x010101u;
}

static float distance_to(int i, float px, float py) {
	float dx = seg[i].x2 - seg[i].x1, dy = seg[i].y2 - seg[i].y1;
	float len = dx * dx + dy * dy, t = 0;
	if (len > 0) t = ((px - seg[i].x1) * dx + (py - seg[i].y1) * dy) / len;
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	float ex = px - seg[i].x1 - t * dx, ey = py - seg[i].y1 - t * dy;
	return sqrtf(ex * ex + ey * ey);
}

// Draws the waiting lines with round ends and soft edges, then forgets them.
static void stroke(float width, int gray) {
	if (!n_seg) return;
	float left = seg[0].x1, right = left, top = seg[0].y1, bottom = top;
	for (int i = 0; i < n_seg; i++) {
		left = fminf(left, fminf(seg[i].x1, seg[i].x2));
		right = fmaxf(right, fmaxf(seg[i].x1, seg[i].x2));
		top = fminf(top, fminf(seg[i].y1, seg[i].y2));
		bottom = fmaxf(bottom, fmaxf(seg[i].y1, seg[i].y2));
	}
	float half = width / 2;
	for (int y = (int)(top - half - 1); y <= (int)(bottom + half + 1); y++)
		for (int x = (int)(left - half - 1); x <= (int)(right + half + 1); x++) {
			float best = 1e9f;
			for (int i = 0; i < n_seg; i++) best = fminf(best, distance_to(i, x + 0.5f, y + 0.5f));
			blend(x, y, gray, half - best + 0.5f);
		}
	n_seg = 0;
}

static void disc(float cx, float cy, float r, int gray) {
	for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++)
		for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++)
			blend(x, y, gray, r - hypotf(x + 0.5f - cx, y + 0.5f - cy) + 0.5f);
}

static void rounded_box(float x0, float y0, float w, float h, float r, int gray) {
	for (int y = (int)y0; y < (int)(y0 + h); y++)
		for (int x = (int)x0; x < (int)(x0 + w); x++) {
			float dx = fmaxf(fmaxf(x0 + r - (x + 0.5f), x + 0.5f - (x0 + w - r)), 0);
			float dy = fmaxf(fmaxf(y0 + r - (y + 0.5f), y + 0.5f - (y0 + h - r)), 0);
			blend(x, y, gray, r - hypotf(dx, dy) + 0.5f);
		}
}

// ---- Letters. Each sits in a box 4 wide: capitals go from y=0 to 8, small
// letters from 3 to 8, tails down to 10. "L" is a line, "A" is part of an oval
// (centre, radii, start and end angle; 0 points right, 90 points down).
typedef struct { char type; float a, b, c, d, e, f; } Part;
#define L(x1, y1, x2, y2) { 'L', x1, y1, x2, y2, 0, 0 }
#define A(cx, cy, rx, ry, from, to) { 'A', cx, cy, rx, ry, from, to }
#define GLYPH(ch, ...) { ch, { __VA_ARGS__ } }

static const struct { char ch; Part part[8]; } FONT[] = {
	GLYPH('0', A(2,2,2,2,180,360), L(4,2,4,6), A(2,6,2,2,0,180), L(0,6,0,2)),
	GLYPH('1', L(0.6f,1.6f,2.2f,0), L(2.2f,0,2.2f,8), L(0.6f,8,3.8f,8)),
	GLYPH('2', A(2,2.1f,2,2.1f,180,390), L(3.73f,3.15f,0,8), L(0,8,4,8)),
	GLYPH('3', A(1.9f,1.9f,1.9f,1.9f,200,450), A(1.9f,5.9f,2.1f,2.1f,270,520)),
	GLYPH('4', L(3,0,0,5.6f), L(0,5.6f,4,5.6f), L(3,0,3,8)),
	GLYPH('5', L(3.7f,0,0.4f,0), L(0.4f,0,0.2f,3.7f), L(0.2f,3.7f,1.9f,3.3f), A(1.9f,5.65f,2.1f,2.35f,270,500)),
	GLYPH('6', L(3.2f,0,0.6f,3.6f), A(2,5.7f,2,2.3f,0,360)),
	GLYPH('7', L(0,0,4,0), L(4,0,1.4f,8)),
	GLYPH('8', A(2,1.9f,1.7f,1.9f,0,360), A(2,5.9f,2,2.1f,0,360)),
	GLYPH('9', A(2,2.3f,2,2.3f,0,360), L(3.4f,4.4f,0.8f,8)),
	GLYPH('A', L(0,8,2,0), L(2,0,4,8), L(0.75f,5.2f,3.25f,5.2f)),
	GLYPH('I', L(0.6f,0,3.4f,0), L(2,0,2,8), L(0.6f,8,3.4f,8)),
	GLYPH('N', L(0,8,0,0), L(0,0,4,8), L(4,8,4,0)),
	GLYPH('P', L(0,8,0,0), L(0,0,2,0), A(2,2.2f,2,2.2f,270,450), L(2,4.4f,0,4.4f)),
	GLYPH('Q', A(2,2,2,2,180,360), L(4,2,4,6), A(2,6,2,2,0,180), L(0,6,0,2), L(2.4f,6,4.2f,8.4f)),
	GLYPH('R', L(0,8,0,0), L(0,0,2,0), A(2,2.2f,2,2.2f,270,450), L(2,4.4f,0,4.4f), L(2,4.4f,4,8)),
	GLYPH('S', A(2,2,1.9f,2,90,335), A(2,6,2,2,270,515)),
	GLYPH('T', L(0,0,4,0), L(2,0,2,8)),
	GLYPH('V', L(0,0,2,8), L(2,8,4,0)),
	GLYPH('W', L(0,0,0.8f,8), L(0.8f,8,2,3.5f), L(2,3.5f,3.2f,8), L(3.2f,8,4,0)),
	GLYPH('a', A(1.9f,4.7f,1.8f,1.7f,200,360), L(3.7f,4.7f,3.7f,8), A(1.9f,6.4f,1.8f,1.6f,0,360)),
	GLYPH('c', A(2.1f,5.5f,2,2.5f,45,315)),
	GLYPH('d', A(2,5.5f,2,2.5f,0,360), L(4,0,4,8)),
	GLYPH('e', L(0,5.5f,4,5.5f), A(2,5.5f,2,2.5f,45,360)),
	GLYPH('f', L(1.4f,8,1.4f,1.6f), A(2.9f,1.6f,1.5f,1.6f,180,310), L(0,3,3.4f,3)),
	GLYPH('g', A(2,5.3f,2,2.3f,0,360), L(4,3,4,8.4f), A(2,8.4f,2,1.6f,0,150)),
	GLYPH('h', L(0,0,0,8), A(2,5,2,2,180,360), L(4,5,4,8)),
	GLYPH('i', L(0.8f,3,2.2f,3), L(2.2f,3,2.2f,8), L(0.6f,8,3.8f,8), L(2.1f,0.7f,2.3f,0.7f)),
	GLYPH('k', L(0,0,0,8), L(3.6f,3,0,6.2f), L(1.4f,5.1f,4,8)),
	GLYPH('l', L(0.8f,0,2.2f,0), L(2.2f,0,2.2f,8), L(0.6f,8,3.8f,8)),
	GLYPH('m', L(0,3,0,8), A(1,4,1,1,180,360), L(2,4,2,8), A(3,4,1,1,180,360), L(4,4,4,8)),
	GLYPH('n', L(0,3,0,8), A(2,5,2,2,180,360), L(4,5,4,8)),
	GLYPH('o', A(2,5.5f,2,2.5f,0,360)),
	GLYPH('p', L(0,3,0,10), A(2,5.5f,2,2.5f,0,360)),
	GLYPH('r', L(0.6f,3,0.6f,8), A(2.8f,5.3f,2.2f,2.3f,180,305)),
	GLYPH('s', A(2,4.25f,1.8f,1.25f,90,330), A(2,6.75f,1.9f,1.25f,270,510)),
	GLYPH('t', L(1.4f,1,1.4f,6.4f), A(3,6.4f,1.6f,1.6f,40,180), L(0,3,3.4f,3)),
	GLYPH('u', L(0,3,0,6), A(2,6,2,2,0,180), L(4,3,4,8)),
	GLYPH('w', L(0,3,0.9f,8), L(0.9f,8,2,4.5f), L(2,4.5f,3.1f,8), L(3.1f,8,4,3)),
	GLYPH('y', L(0,3,2,8), L(4,3,1.2f,10)),
	GLYPH(':', L(1.9f,3.6f,2.1f,3.6f), L(1.9f,7.6f,2.1f,7.6f)),
	GLYPH('.', L(1.9f,7.8f,2.1f,7.8f)),
	GLYPH(',', L(2.3f,7.6f,1.5f,9.4f)),
	GLYPH('/', L(0,9,4,0)),
};

static float text_width(const char *s, float cap, float gap) {
	int n = (int)strlen(s);
	return n ? (n * (4 + gap) - gap) * cap / 8 : 0;
}

// (x, y) is the top left corner of a capital letter; cap is its height in pixels.
static void text(const char *s, float x, float y, float cap, float gap, float width, int gray) {
	float u = cap / 8;
	for (; *s; s++, x += (4 + gap) * u) {
		for (size_t g = 0; g < sizeof(FONT) / sizeof(FONT[0]); g++) {
			if (FONT[g].ch != *s) continue;
			for (int k = 0; k < 8 && FONT[g].part[k].type; k++) {
				const Part *p = &FONT[g].part[k];
				if (p->type == 'L') { line(x + p->a * u, y + p->b * u, x + p->c * u, y + p->d * u); continue; }
				float to = p->f < p->e ? p->f + 360 : p->f;
				int steps = 24;
				float px = 0, py = 0;
				for (int i = 0; i <= steps; i++) {
					float angle = (p->e + (to - p->e) * i / steps) * 3.14159265f / 180;
					float nx = x + (p->a + p->c * cosf(angle)) * u, ny = y + (p->b + p->d * sinf(angle)) * u;
					if (i) line(px, py, nx, ny);
					px = nx;
					py = ny;
				}
			}
			stroke(width, gray);
			break;
		}
	}
}

static void centered(const char *s, float cx, float y, float cap, float gap, float width, int gray) {
	text(s, cx - text_width(s, cap, gap) / 2, y, cap, gap, width, gray);
}

static void ring(float cx, float cy, float r, float width, int gray) {
	float px = cx + r, py = cy;
	for (int i = 1; i <= 48; i++) {
		float a = i * 6.2831853f / 48, x = cx + r * cosf(a), y = cy + r * sinf(a);
		line(px, py, x, y);
		px = x;
		py = y;
	}
	stroke(width, gray);
}

static void corner(float x, float y, float dx, float dy) {
	line(x, y + 60 * dy, x, y);
	line(x, y, x + 60 * dx, y);
	stroke(6, WHITE);
}

// The lens behaves like an eye. It sits left of the name; see UI_EYE_X. One shape
// bends smoothly from a round lens (open = 1) into a closed lid (open = 0).
void ui_eye(uint32_t *pixels, int pitch, float open) {
	fb = pixels;
	fb_pitch = pitch;
	n_seg = 0;
	for (int y = UI_EYE_Y; y < UI_EYE_Y + UI_EYE_H; y++)
		for (int x = UI_EYE_X; x < UI_EYE_X + UI_EYE_W; x++) fb[y * pitch + x] = 0xFF000000u;
	const float cx = UI_EYE_X + UI_EYE_W / 2, cy = UI_EYE_Y + UI_EYE_H / 2;
	const float half = 13 - open; // a closed lid is a touch wider than the open lens
	for (int lid = -1; lid <= 1; lid += 2) { // top lid, then bottom lid
		float px = 0, py = 0;
		for (int i = 0; i <= 24; i++) {
			float along = -cosf(i * 3.14159265f / 24); // -1 to 1, more points near the corners
			float round = lid * 12 * sqrtf(fmaxf(1 - along * along, 0));
			float shut = 5 * (1 - along * along);
			float x = cx + half * along, y = cy + shut + (round - shut) * open;
			if (i) line(px, py, x, y);
			px = x;
			py = y;
		}
	}
	stroke(4, WHITE);
	// The pupil flattens and sinks with the lids.
	float rx = 4.5f, ry = 4.5f * open, py = cy + 5 * (1 - open);
	if (ry <= 0) return;
	for (int y = (int)(py - ry - 1); y <= (int)(py + ry + 1); y++)
		for (int x = (int)(cx - rx - 1); x <= (int)(cx + rx + 1); x++) {
			float d = hypotf((x + 0.5f - cx) / rx, (y + 0.5f - py) / ry);
			blend(x, y, WHITE, (1 - d) * ry + 0.5f);
		}
}

void ui_render(uint32_t *pixels, int pitch, const UiScreen *s) {
	fb = pixels;
	fb_pitch = pitch;
	n_seg = 0;
	for (int y = 0; y < UI_HEIGHT; y++)
		for (int x = 0; x < UI_WIDTH; x++) fb[y * pitch + x] = 0xFF000000u;

	corner(32, 32, 1, 1);
	corner(928, 32, -1, 1);
	corner(928, 512, -1, -1);
	corner(32, 512, 1, -1);

	// Left half, centred on x = 272: lens and name, then the PIN.
	const float mid = 272, name = text_width("VITASNAP", 20, 2.6f), start = mid - (28 + 14 + name) / 2;
	ui_eye(pixels, pitch, s->eye); // centred 14 pixels right of "start"
	text("VITASNAP", start + 42, 134, 20, 2.6f, 2.8f, WHITE);
	centered("Scan, then type", mid, 214, 17, 2, 2.2f, GRAY);
	centered(s->pin, mid, 262, 66, 1.6f, 8, WHITE);
	centered(s->address, mid, 370, 14, 1.8f, 1.8f, 125);

	// Right half: the QR code on a white card.
	if (s->qr) {
		rounded_box(532, 116, 312, 312, 12, WHITE);
		for (int y = 0; y < QR_SIZE; y++)
			for (int x = 0; x < QR_SIZE; x++)
				if (s->qr[y][x])
					for (int j = 0; j < 8; j++)
						for (int i = 0; i < 8; i++) fb[(156 + y * 8 + j) * pitch + 572 + x * 8 + i] = 0xFF000000u;
	}

	// Bottom line: what is happening, and the two buttons.
	disc(78, 472, 6, WHITE);
	text(s->status, 96, 465, 14, 2, 2, WHITE);
	float x = 888 - text_width("Quit", 14, 2);
	text("Quit", x, 465, 14, 2, 2, GRAY);
	ring(x - 18, 472, 8, 2, GRAY);
	x -= 56 + text_width("Sign out", 14, 2);
	text("Sign out", x, 465, 14, 2, 2, GRAY);
	line(x - 26, 478, x - 8, 478);
	line(x - 8, 478, x - 17, 463);
	line(x - 17, 463, x - 26, 478);
	stroke(2, GRAY);

	text(s->version, 872 - text_width(s->version, 10, 2), 52, 10, 2, 1.4f, DIM);
}
