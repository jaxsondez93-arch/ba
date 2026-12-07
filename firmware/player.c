#include <stdint.h>
#include "codec.h"

/* nRF52833 peripheral bases and the MakeCode simple-shield wiring. */
#define CLOCK  0x40000000u
#define TIMER2 0x4000a000u
#define PWM0   0x4001c000u
#define SPI3   0x4002f000u
#define NVMC   0x4001e000u
#define UICR   0x10001000u
#define REG(base, off) (*(volatile uint32_t *)((base) + (off)))
#define DISCONNECTED UINT32_MAX

enum {
    SPEAKER = 0, SHIFT_DATA = 1, SHIFT_LATCH = 9, LCD_DC = 10, LCD_MOSI = 13,
    BUTTON_A = 14, LCD_SCK = 17, LCD_BL = 26, SHIFT_CLOCK = 32, LCD_RESET = 34,
    TIMER_IRQ = 10, PWM_IRQ = 28, SPI_IRQ = 47, AUDIO_CHUNK = 256,
};

extern uint32_t __stack_top, __bss_start, __bss_end;
extern const uint8_t audio_data[AUDIO_SIZE], video_data[VIDEO_SIZE];
static _Alignas(4) uint8_t lcd_transfer[LCD_BYTES];
static _Alignas(4) uint16_t audio_dma[2][AUDIO_CHUNK * 2];
static uint8_t packed[FRAME_BYTES], block[FRAME_BYTES * BLOCK_FRAMES];
static unsigned invert_colors;
static AudioState audio_state;
static uint32_t audio_pos;
static unsigned previous_duty;
static volatile unsigned spi_done;

_Static_assert(LCD_BYTES <= 65535, "frame must fit the SPIM DMA counter");
_Static_assert(PWM_PERIODS % 2 == 0, "audio uses two PWM values per sample");
_Static_assert(FRAME_COUNT <= UINT32_MAX / 1000000u, "frame-time arithmetic must not overflow");

static void wake(void) { __asm volatile("sev" ::: "memory"); }
static void sleep(void) { __asm volatile("wfe" ::: "memory"); }
static void dma_barrier(void) { __asm volatile("dmb" ::: "memory"); }

static void enable_irq(unsigned irq)
{
    REG(0xe000e100u, (irq / 32) * 4) = 1u << (irq % 32);
}

static uint32_t gpio(unsigned pin) { return 0x50000000u + (pin / 32) * 0x300u; }

static void pin_set(unsigned pin, unsigned high)
{
    REG(gpio(pin), high ? 0x508u : 0x50cu) = 1u << (pin % 32);
}

static unsigned pin_read(unsigned pin)
{
    return (REG(gpio(pin), 0x510u) >> (pin % 32)) & 1u;
}

static void pin_cfg(unsigned pin, unsigned config)
{
    REG(gpio(pin), 0x700u + (pin % 32) * 4) = config;
}

static void pin_output(unsigned pin, unsigned high)
{
    pin_set(pin, high);
    pin_cfg(pin, 3u | (3u << 8)); /* output, input disconnected, high drive */
}

/* Four LEDs on the micro:bit's top row mark startup checkpoints. */
static void startup_status(unsigned stage)
{
    static const uint8_t cols[] = {28, 11, 31, 37};
    pin_set(21, 0);
    pin_cfg(21, 3);
    for (unsigned i = 0; i < sizeof cols; ++i) {
        pin_set(cols[i], i >= stage);
        pin_cfg(cols[i], 3);
    }
    pin_set(21, stage != 0);
}

static void enable_shield_gpio(void)
{
    /* The shield routes its latch and LCD D/C to the nRF's NFC pins. */
    const uint32_t nfc = REG(UICR, 0x20c);
    if (nfc & 1u) {
        REG(NVMC, 0x504) = 1;
        while (!REG(NVMC, 0x400)) {}
        REG(UICR, 0x20c) = nfc & ~1u;
        while (!REG(NVMC, 0x400)) {}
        REG(NVMC, 0x504) = 0;
        while (!REG(NVMC, 0x400)) {}
        __asm volatile("dsb" ::: "memory");
        REG(0xe000ed00u, 0x00c) = 0x05fa0004u; /* SYSRESETREQ */
        for (;;) {}
    }
}

static uint32_t now_us(void)
{
    REG(TIMER2, 0x040) = 1;
    return REG(TIMER2, 0x540);
}

static void timer_irq(void)
{
    REG(TIMER2, 0x144) = 0;
    (void)REG(TIMER2, 0x144);
    wake();
}

static void wait_until(uint32_t deadline)
{
    REG(TIMER2, 0x544) = deadline;
    REG(TIMER2, 0x144) = 0;
    REG(TIMER2, 0x304) = 1u << 17; /* COMPARE1 */
    while ((int32_t)(deadline - now_us()) > 0)
        sleep();
    REG(TIMER2, 0x308) = 1u << 17;
}

static void delay_us(unsigned us) { wait_until(now_us() + us); }

static void spi_irq(void)
{
    REG(SPI3, 0x118) = 0;
    (void)REG(SPI3, 0x118);
    spi_done = 1;
    wake();
}

static void spi_send(const void *ram, unsigned size)
{
    spi_done = 0;
    REG(SPI3, 0x544) = (uintptr_t)ram;
    REG(SPI3, 0x548) = size;
    dma_barrier();
    REG(SPI3, 0x010) = 1;
    while (!spi_done)
        sleep();
}

static void lcd_cmd(unsigned cmd, const uint8_t *args, unsigned count)
{
    _Alignas(4) uint8_t packet[129];
    packet[0] = (uint8_t)cmd;
    for (unsigned i = 0; i < count; ++i)
        packet[i + 1] = args[i];
    spi_send(packet, count + 1);
}

static unsigned shield_config(void)
{
    unsigned value = 0;
    pin_output(SHIFT_CLOCK, 1);
    pin_output(SHIFT_LATCH, 0);
    pin_cfg(SHIFT_DATA, 1u << 2); /* pull-down */
    delay_us(4);
    pin_set(SHIFT_LATCH, 1);
    delay_us(4);
    for (unsigned i = 0; i < 17; ++i) {
        value = (value << 1) | pin_read(SHIFT_DATA);
        pin_set(SHIFT_CLOCK, 0);
        delay_us(4);
        pin_set(SHIFT_CLOCK, 1);
        delay_us(4);
    }
    return value >> 1;
}

static int lcd_init(void)
{
    pin_output(LCD_RESET, 0);
    pin_output(LCD_BL, 0);
    pin_output(LCD_DC, 1);
    pin_output(LCD_MOSI, 0);
    pin_output(LCD_SCK, 0);
    delay_us(20000);
    pin_set(LCD_RESET, 1);
    delay_us(20000);
    const unsigned cfg = shield_config();
    const unsigned panel = (cfg >> 5) & 7u;
    if (panel < 1 || panel > 3)
        return 0; /* this player targets the simple SPI shield, not the smart shield */
    startup_status(3);
    invert_colors = panel == 3;
    const uint8_t madctl = ((cfg & 0x10) ? 0x80 : 0x40) | (panel == 2 ? 8 : 0);
    REG(SPI3, 0x508) = LCD_SCK;
    REG(SPI3, 0x50c) = LCD_MOSI;
    REG(SPI3, 0x510) = DISCONNECTED;
    REG(SPI3, 0x514) = DISCONNECTED;
    REG(SPI3, 0x524) = 0x80000000u; /* 8 MHz, mode 0 */
    REG(SPI3, 0x56c) = LCD_DC;
    REG(SPI3, 0x570) = 1; /* Hardware D/C: command byte, then uninterrupted data. */
    REG(SPI3, 0x500) = 7;
    REG(SPI3, 0x304) = 1u << 6; /* END */
    enable_irq(SPI_IRQ);
    lcd_cmd(0x01, 0, 0); /* SWRESET */
    delay_us(150000);
    lcd_cmd(0x11, 0, 0); /* SLPOUT */
    delay_us(120000);
    lcd_cmd(0x20, 0, 0); /* INVOFF; panel 3 is inverted in the pixel buffer */
    lcd_cmd(0x3a, (const uint8_t[]){0x03}, 1); /* RGB444, the MakeCode shield format */
    lcd_cmd(0x36, &madctl, 1);
    if (panel == 2)
        lcd_cmd(0xb1, (const uint8_t[]){0x0e, 0x14}, 2);
    else
        lcd_cmd(0xb1, (const uint8_t[]){0, 6, 3}, 3);
    lcd_cmd(0xe0, (const uint8_t[]){2,28,7,18,55,50,41,45,41,37,43,57,0,1,3,16}, 16);
    lcd_cmd(0xe1, (const uint8_t[]){3,29,7,6,46,44,41,45,46,46,55,63,0,0,2,16}, 16);
    lcd_cmd(0x13, 0, 0); /* NORON */
    delay_us(10000);
    lcd_cmd(0x29, 0, 0); /* DISPON */
    delay_us(10000);
    lcd_cmd(0x2a, (const uint8_t[]){0, 2, 0, 2 + LCD_H - 1}, 4);
    lcd_cmd(0x2b, (const uint8_t[]){0, 0, 0, LCD_W - 1}, 4);
    lcd_cmd(0x2d, (const uint8_t[128]){[15] = 63, [47] = 63, [111] = 63}, 128);
    startup_status(4);
    return 1;
}

static void present(void)
{
    spi_send(lcd_transfer, sizeof lcd_transfer);
}

static void fill_audio(unsigned half)
{
    /* Use the full duty-cycle range and interpolate between decoded samples. */
    for (unsigned i = 0; i < AUDIO_CHUNK; ++i) {
        int sample = 0;
        if (audio_pos < SAMPLE_COUNT) {
            unsigned bit = audio_pos * 3;
            unsigned byte = bit >> 3;
            unsigned window = audio_data[byte] | (unsigned)audio_data[byte + 1] << 8;
            unsigned code = (window >> (bit & 7)) & 7u;
            ++audio_pos;
            sample = audio_sample(&audio_state, code);
        }
        audio_pwm_pair(sample, &previous_duty, &audio_dma[half][i * 2]);
    }
    dma_barrier();
}

static void pwm_irq(void)
{
    for (unsigned half = 0; half < 2; ++half) {
        if (REG(PWM0, 0x110 + 4 * half)) {
            REG(PWM0, 0x110 + 4 * half) = 0;
            fill_audio(half); /* SEQEND means EasyDMA has read the last entry. */
        }
    }
}

static void audio_prepare(void)
{
    audio_pos = 0;
    audio_state = (AudioState){0, 128};
    previous_duty = PWM_TOP / 2;
    fill_audio(0);
    fill_audio(1);
    pin_output(SPEAKER, 0);
    REG(PWM0, 0x560) = SPEAKER;
    for (unsigned channel = 1; channel < 4; ++channel)
        REG(PWM0, 0x560 + 4 * channel) = DISCONNECTED;
    REG(PWM0, 0x508) = PWM_TOP;
    REG(PWM0, 0x514) = 0xffff;
    /* Use one long hardware playback: a LOOPSDONE shortcut would shorten
       the last sample on every pair of buffers. */
    for (unsigned half = 0; half < 2; ++half) {
        const unsigned off = 0x520 + 0x20 * half;
        REG(PWM0, off) = (uintptr_t)audio_dma[half];
        REG(PWM0, off + 4) = AUDIO_CHUNK * 2;
        REG(PWM0, off + 8) = PWM_PERIODS / 2 - 1;
        REG(PWM0, 0x110 + 4 * half) = 0;
    }
    REG(PWM0, 0x304) = (1u << 4) | (1u << 5);
    REG(PWM0, 0x500) = 1;
    enable_irq(PWM_IRQ);
}

static void audio_stop(void)
{
    REG(PWM0, 0x308) = (1u << 4) | (1u << 5);
    REG(PWM0, 0x104) = 0;
    REG(PWM0, 0x004) = 1;
    while (!REG(PWM0, 0x104)) {}
    REG(PWM0, 0x500) = 0;
}

static void fault(void)
{
    for (;;)
        sleep();
}

static void play(void)
{
    const uint8_t *stream = video_data;
    const uint8_t *delta = block;
    uint32_t start = 0;
    audio_prepare();
    for (unsigned frame = 0; frame < FRAME_COUNT; ++frame) {
        if (frame % BLOCK_FRAMES == 0) {
            const unsigned len = stream[0] | (unsigned)stream[1] << 8;
            stream += 2;
            unsigned frames = FRAME_COUNT - frame;
            if (frames > BLOCK_FRAMES)
                frames = BLOCK_FRAMES;
            if (unpack_block(stream, len, block, sizeof block) != (int)(frames * FRAME_BYTES))
                fault();
            stream += len;
            delta = block;
            for (unsigned i = 0; i < FRAME_BYTES; ++i)
                packed[i] = 0;
        }
        for (unsigned i = 0; i < FRAME_BYTES; ++i)
            packed[i] ^= *delta++;
        draw_frame(packed, lcd_transfer, invert_colors);
        if (frame == 0) {
            present();
            pin_set(LCD_BL, 1);
            startup_status(0);
            start = now_us();
            REG(PWM0, 0x008) = 1;
        } else {
            wait_until(start + frame * 1000000u / FPS);
            present();
        }
    }
    wait_until(start + DURATION_US);
    audio_stop();
}

void reset_handler(void)
{
    for (uint32_t *p = &__bss_start; p < &__bss_end; ++p)
        *p = 0;
    startup_status(1);
    enable_shield_gpio();
    REG(CLOCK, 0x000) = 1; /* stable crystal clock shared by timer and PWM */
    while (!REG(CLOCK, 0x100)) {}
    REG(TIMER2, 0x508) = 3; /* 32-bit timer, 1 MHz */
    REG(TIMER2, 0x510) = 4;
    REG(TIMER2, 0x000) = 1;
    enable_irq(TIMER_IRQ);
    pin_cfg(BUTTON_A, 3u << 2);
    startup_status(2);
    if (!lcd_init())
        fault();

    for (;;) {
        play();
        while (!pin_read(BUTTON_A))
            delay_us(20000);
        do {
            while (pin_read(BUTTON_A))
                delay_us(20000);
            delay_us(20000);
        } while (pin_read(BUTTON_A));
    }
}

__attribute__((section(".vectors"), used))
static const uintptr_t vectors[16 + 48] = {
    [0] = (uintptr_t)&__stack_top,
    [1] = (uintptr_t)reset_handler,
    [2] = (uintptr_t)fault,
    [3] = (uintptr_t)fault,
    [4] = (uintptr_t)fault, /* MemManage */
    [5] = (uintptr_t)fault, /* BusFault */
    [6] = (uintptr_t)fault, /* UsageFault */
    [16 + TIMER_IRQ] = (uintptr_t)timer_irq,
    [16 + PWM_IRQ] = (uintptr_t)pwm_irq,
    [16 + SPI_IRQ] = (uintptr_t)spi_irq,
};
