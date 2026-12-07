#ifndef BAD_APPLE_CODEC_H
#define BAD_APPLE_CODEC_H

#include <stddef.h>
#include <stdint.h>
#include "media.h"

#define LCD_W 160u
#define LCD_H 128u
#define MOVIE_H 120u
#define LCD_BYTES (1u + LCD_W * LCD_H * 3u / 2u)
#define FRAME_BYTES (VIDEO_WIDTH * VIDEO_HEIGHT / 8u)

typedef struct {
    int level;
    int step;
} AudioState;

int audio_sample(AudioState *state, unsigned code);
void audio_pwm_pair(int sample, unsigned *previous, uint16_t *pair);
int unpack_block(const uint8_t *src, size_t size, uint8_t *out, size_t capacity);
void draw_frame(const uint8_t *bits, uint8_t *transfer, unsigned inverted);

#endif
