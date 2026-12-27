// Small square previews: decode, cut the middle square, shrink, save as JPEG.
// Uses libpng and libjpeg-turbo. Sizes are checked before any memory is used.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <png.h>
#include <jpeglib.h>
#include "thumb.h"
#include "orient.h"

#define MAX_PIXELS (4 * 1000 * 1000) // Vita screenshots are about half a million

static int size_ok(int w, int h) {
	return w > 0 && h > 0 && w <= 8192 && h <= 8192 && (long long)w * h <= MAX_PIXELS;
}

static unsigned char *read_png(const unsigned char *data, size_t len, int *w, int *h) {
	png_image img;
	memset(&img, 0, sizeof(img));
	img.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_memory(&img, data, len)) return NULL;
	img.format = PNG_FORMAT_RGB;
	unsigned char *rgb = NULL;
	png_color black = {0, 0, 0}; // shown behind see-through pixels
	if (size_ok((int)img.width, (int)img.height)) rgb = malloc(PNG_IMAGE_SIZE(img));
	if (!rgb || !png_image_finish_read(&img, &black, rgb, 0, NULL)) {
		png_image_free(&img);
		free(rgb);
		return NULL;
	}
	*w = (int)img.width;
	*h = (int)img.height;
	return rgb;
}

// libjpeg's normal reaction to a damaged file is to quit the whole app.
// These make it jump back to us instead.
typedef struct { struct jpeg_error_mgr mgr; jmp_buf back; } JpegError;
static void jpeg_fail(j_common_ptr j) { longjmp(((JpegError *)j->err)->back, 1); }
static void jpeg_quiet(j_common_ptr j) { (void)j; }

static struct jpeg_error_mgr *safe_errors(JpegError *e) {
	jpeg_std_error(&e->mgr);
	e->mgr.error_exit = jpeg_fail;
	e->mgr.output_message = jpeg_quiet;
	return &e->mgr;
}

static unsigned char *read_jpeg(const unsigned char *data, size_t len, int *w, int *h) {
	struct jpeg_decompress_struct j;
	JpegError err;
	unsigned char *volatile rgb = NULL;
	j.err = safe_errors(&err);
	if (setjmp(err.back)) {
		jpeg_destroy_decompress(&j);
		free(rgb);
		return NULL;
	}
	jpeg_create_decompress(&j);
	jpeg_mem_src(&j, (unsigned char *)data, len);
	jpeg_read_header(&j, TRUE);
	if (size_ok((int)j.image_width, (int)j.image_height)) rgb = malloc((size_t)j.image_width * j.image_height * 3);
	if (!rgb) {
		jpeg_destroy_decompress(&j);
		return NULL;
	}
	j.out_color_space = JCS_RGB;
	jpeg_start_decompress(&j);
	while (j.output_scanline < j.output_height) {
		JSAMPROW row = rgb + (size_t)j.output_scanline * j.output_width * 3;
		jpeg_read_scanlines(&j, &row, 1);
	}
	*w = (int)j.output_width;
	*h = (int)j.output_height;
	jpeg_finish_decompress(&j);
	jpeg_destroy_decompress(&j);
	return rgb;
}

static int write_jpeg(const unsigned char *rgb, int width, int height, int quality, unsigned char **out, size_t *out_len) {
	struct jpeg_compress_struct j;
	JpegError err;
	unsigned char *jpg = NULL;
	unsigned long n = 0;
	j.err = safe_errors(&err);
	if (setjmp(err.back)) {
		jpeg_destroy_compress(&j);
		return 0;
	}
	jpeg_create_compress(&j);
	jpeg_mem_dest(&j, &jpg, &n);
	j.image_width = width;
	j.image_height = height;
	j.input_components = 3;
	j.in_color_space = JCS_RGB;
	jpeg_set_defaults(&j);
	jpeg_set_quality(&j, quality, TRUE);
	jpeg_start_compress(&j, TRUE);
	while (j.next_scanline < j.image_height) {
		JSAMPROW row = (unsigned char *)rgb + (size_t)j.next_scanline * width * 3;
		jpeg_write_scanlines(&j, &row, 1);
	}
	jpeg_finish_compress(&j);
	jpeg_destroy_compress(&j);
	*out = jpg;
	*out_len = n;
	return 1;
}

int thumb_make(const unsigned char *data, size_t len, unsigned char **out, size_t *out_len,
		unsigned char **view, size_t *view_len) {
	int w = 0, h = 0, png = 0;
	*view = NULL;
	*view_len = 0;
	unsigned char *rgb = NULL;
	if (len >= 8 && !memcmp(data, "\x89PNG\r\n\x1a\n", 8)) rgb = read_png(data, len, &w, &h), png = 1;
	else if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8) rgb = read_jpeg(data, len, &w, &h);
	if (!rgb) return 0;

	// camera photos are JPEG already, so only screenshots (PNG) need a lighter copy
	if (png && write_jpeg(rgb, w, h, 88, view, view_len) && *view_len >= len) {
		free(*view);
		*view = NULL;
		*view_len = 0;
	}

	int side = w < h ? w : h;
	int left = (w - side) / 2, top = (h - side) / 2;
	int size = side < THUMB_SIDE ? side : THUMB_SIDE;
	unsigned char *small = malloc((size_t)size * size * 3);
	if (!small) { free(rgb); return 0; }
	for (int y = 0; y < size; y++) {
		int y0 = y * side / size, y1 = (y + 1) * side / size;
		for (int x = 0; x < size; x++) {
			int x0 = x * side / size, x1 = (x + 1) * side / size;
			unsigned sum[3] = {0, 0, 0}, n = (unsigned)(x1 - x0) * (unsigned)(y1 - y0);
			for (int sy = y0; sy < y1; sy++) { // average the pixels this one covers
				const unsigned char *p = rgb + ((size_t)(top + sy) * w + left + x0) * 3;
				for (int sx = x0; sx < x1; sx++, p += 3) {
					sum[0] += p[0];
					sum[1] += p[1];
					sum[2] += p[2];
				}
			}
			for (int k = 0; k < 3; k++) small[((size_t)y * size + x) * 3 + k] = (unsigned char)(sum[k] / n);
		}
	}
	free(rgb);

	// a turned camera photo: the preview is a new file, so it has to be turned here
	int turn = png ? 1 : orient_read(data, len);
	if (turn != 1) {
		unsigned char *turned = malloc((size_t)size * size * 3);
		if (turned) {
			orient_square(small, turned, size, turn);
			free(small);
			small = turned;
		}
	}

	int ok = write_jpeg(small, size, size, 75, out, out_len);
	free(small);
	return ok;
}

static unsigned char clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : (unsigned char)v; }

int thumb_from_nv12(const unsigned char *frame, int width, int height, unsigned char **out, size_t *out_len) {
	if (!size_ok(width, height) || width < 16 || height < 16) return 0;
	int pitch = (width + 15) & ~15, rows = (height + 15) & ~15; // the hardware pads to 16
	const unsigned char *colour = frame + (size_t)pitch * rows;
	int side = width < height ? width : height;
	int left = (width - side) / 2, top = (height - side) / 2;
	int size = side < THUMB_SIDE ? side : THUMB_SIDE;
	unsigned char *rgb = malloc((size_t)size * size * 3);
	if (!rgb) return 0;
	for (int y = 0; y < size; y++) {
		int sy = top + y * side / size;
		for (int x = 0; x < size; x++) {
			int sx = left + x * side / size;
			const unsigned char *uv = colour + (size_t)(sy / 2) * pitch + (sx & ~1);
			int c = 298 * (frame[(size_t)sy * pitch + sx] - 16), u = uv[0] - 128, v = uv[1] - 128;
			unsigned char *p = rgb + ((size_t)y * size + x) * 3;
			p[0] = clamp((c + 409 * v + 128) >> 8);
			p[1] = clamp((c - 100 * u - 208 * v + 128) >> 8);
			p[2] = clamp((c + 516 * u + 128) >> 8);
		}
	}
	int ok = write_jpeg(rgb, size, size, 75, out, out_len);
	free(rgb);
	return ok;
}
