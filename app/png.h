// png.h - minimal PNG writer (RGB8, uncompressed deflate blocks): enough for screenshots.
#pragma once
#include <cstdint>

// rgb: width*height*3 bytes, rows top to bottom.
bool png_write_rgb(const char *path, const uint8_t *rgb, int width, int height);
