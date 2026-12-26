// One small square preview from a video, using the Vita's own video player.
#pragma once
#include <stddef.h>
// 0 on success (*out is a malloc'd JPEG), otherwise a number saying what failed.
int video_thumb(const char *path, unsigned char **out, size_t *out_len);
