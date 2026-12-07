#include "codec.h"

int audio_sample(AudioState *state, unsigned code)
{
    static const uint16_t gain[] = {224, 248, 296, 384};
    const unsigned magnitude = code & 3u;
    int delta = state->step * (int)(1 + 2 * magnitude) / 4;
    int level = state->level - state->level / 256 + ((code & 4u) ? -delta : delta);
    state->level = level < -32768 ? -32768 : level > 32767 ? 32767 : level;
    int step = state->step * gain[magnitude] / 256;
    state->step = step < 32 ? 32 : step > 16384 ? 16384 : step;
    return state->level;
}

void audio_pwm_pair(int sample, unsigned *previous, uint16_t *pair)
{
    unsigned duty = ((unsigned)(sample + 32768) * PWM_TOP + 32768u) >> 16;
    pair[0] = (uint16_t)((*previous + duty) / 2);
    pair[1] = (uint16_t)duty;
    *previous = duty;
}

static size_t lz4_length(size_t n, const uint8_t **src, const uint8_t *end)
{
    if (n == 15) {
        unsigned extra;
        do {
            if (*src == end)
                return SIZE_MAX;
            extra = *(*src)++;
            n += extra;
        } while (extra == 255);
    }
    return n;
}

int unpack_block(const uint8_t *src, size_t size, uint8_t *out, size_t capacity)
{
    const uint8_t *end = src + size;
    size_t pos = 0;
    while (src != end) {
        unsigned token = *src++;
        size_t count = lz4_length(token >> 4, &src, end);
        if (count > (size_t)(end - src) || count > capacity - pos)
            return -1;
        while (count--)
            out[pos++] = *src++;
        if (src == end)
            return (int)pos;
        if (end - src < 2)
            return -1;
        size_t offset = src[0] | (size_t)src[1] << 8;
        src += 2;
        count = lz4_length(token & 15u, &src, end);
        if (!offset || offset > pos || capacity - pos < 4 || count > capacity - pos - 4)
            return -1;
        size_t match = pos - offset;
        count += 4;
        while (count--)
            out[pos++] = out[match++];
    }
    return -1;
}

void draw_frame(const uint8_t *bits, uint8_t *transfer, unsigned inverted)
{
    const unsigned border = (LCD_H - MOVIE_H) / 2;
    *transfer++ = 0x2c; /* RAMWR; the hardware D/C line flips after this byte. */
    for (unsigned x = 0; x < LCD_W; ++x) {
        const unsigned source_x = x * VIDEO_WIDTH / LCD_W;
        const uint8_t *column = bits + source_x / 8;
        const unsigned mask = 0x80u >> (source_x % 8);
        for (unsigned y = 0; y < LCD_H; y += 2) {
            unsigned a = inverted, b = inverted;
            if (y >= border && y < border + MOVIE_H) {
                a ^= (column[(y - border) * VIDEO_HEIGHT / MOVIE_H * (VIDEO_WIDTH / 8)] & mask) != 0;
                b ^= (column[(y + 1 - border) * VIDEO_HEIGHT / MOVIE_H * (VIDEO_WIDTH / 8)] & mask) != 0;
            }
            /* RGB444, two column-major pixels per three wire bytes. */
            *transfer++ = a * 0xffu;
            *transfer++ = a * 0xf0u + b * 0x0fu;
            *transfer++ = b * 0xffu;
        }
    }
}
