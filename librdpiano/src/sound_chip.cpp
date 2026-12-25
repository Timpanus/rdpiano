#include "../include/sound_chip.h"

#include <cmath>
#include <vector>

#if (defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86))
#define RD_X86 1
#include <immintrin.h>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define RD_SSE2 1
#endif
#if !defined(_M_ARM64EC)
#define RD_AVX2 1
#endif
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#define RD_NEON 1
#include <arm_neon.h>
#endif

// GCC and clang compile AVX2 code only in functions marked for it (MSVC
// takes the intrinsics anywhere); it runs only after a CPU check.
#if defined(__GNUC__) || defined(__clang__)
#define RD_TARGET_AVX2 __attribute__((target("avx2")))
#else
#define RD_TARGET_AVX2
#endif

// update() implementation that new chips start with
static SoundChip::Simd g_default_simd = SoundChip::Simd::Auto;

// LUT for the address speed
alignas(32) static const uint32_t env_table[256] = {
    0x000000, 0x000023, 0x000026, 0x000029, 0x00002d, 0x000031, 0x000036,
    0x00003b, 0x000040, 0x000046, 0x00004c, 0x000052, 0x00005a, 0x000062,
    0x00006c, 0x000076, 0x000080, 0x00008c, 0x000098, 0x0000a4, 0x0000b4,
    0x0000c4, 0x0000d8, 0x0000ec, 0x000104, 0x00011c, 0x000134, 0x00014c,
    0x00016c, 0x00018c, 0x0001b4, 0x0001dc, 0x000200, 0x000230, 0x000260,
    0x000290, 0x0002d0, 0x000310, 0x000360, 0x0003b0, 0x000400, 0x000460,
    0x0004c0, 0x000520, 0x0005a0, 0x000620, 0x0006c0, 0x000760, 0x000800,
    0x0008c0, 0x000980, 0x000a40, 0x000b40, 0x000c40, 0x000d80, 0x000ec0,
    0x001000, 0x001180, 0x001300, 0x001480, 0x001680, 0x001880, 0x001b00,
    0x001d80, 0x002000, 0x002300, 0x002600, 0x002900, 0x002d00, 0x003100,
    0x003600, 0x003b00, 0x004000, 0x004600, 0x004c00, 0x005200, 0x005a00,
    0x006200, 0x006c00, 0x007600, 0x008000, 0x008c00, 0x009800, 0x00a400,
    0x00b400, 0x00c400, 0x00d800, 0x00ec00, 0x010000, 0x011800, 0x013000,
    0x014800, 0x016800, 0x018800, 0x01b000, 0x01d800, 0x020000, 0x023000,
    0x026000, 0x029000, 0x02d000, 0x031000, 0x036000, 0x03b000, 0x040000,
    0x046000, 0x04c000, 0x052000, 0x05a000, 0x062000, 0x06c000, 0x076000,
    0x080000, 0x08c000, 0x098000, 0x0a4000, 0x0b4000, 0x0c4000, 0x0d8000,
    0x0ec000, 0x100000, 0x118000, 0x130000, 0x148000, 0x168000, 0x188000,
    0x1b0000, 0x1d8000, 0x000000, 0x1fffdc, 0x1fffd9, 0x1fffd6, 0x1fffd2,
    0x1fffce, 0x1fffc9, 0x1fffc4, 0x1fffbf, 0x1fffb9, 0x1fffb3, 0x1fffad,
    0x1fffa5, 0x1fff9d, 0x1fff93, 0x1fff89, 0x1fff7f, 0x1fff73, 0x1fff67,
    0x1fff5b, 0x1fff4b, 0x1fff3b, 0x1fff27, 0x1fff13, 0x1ffefb, 0x1ffee3,
    0x1ffecb, 0x1ffeb3, 0x1ffe93, 0x1ffe73, 0x1ffe4b, 0x1ffe23, 0x1ffdff,
    0x1ffdcf, 0x1ffd9f, 0x1ffd6f, 0x1ffd2f, 0x1ffcef, 0x1ffc9f, 0x1ffc4f,
    0x1ffbff, 0x1ffb9f, 0x1ffb3f, 0x1ffadf, 0x1ffa5f, 0x1ff9df, 0x1ff93f,
    0x1ff89f, 0x1ff7ff, 0x1ff73f, 0x1ff67f, 0x1ff5bf, 0x1ff4bf, 0x1ff3bf,
    0x1ff27f, 0x1ff13f, 0x1fefff, 0x1fee7f, 0x1fecff, 0x1feb7f, 0x1fe97f,
    0x1fe77f, 0x1fe4ff, 0x1fe27f, 0x1fdfff, 0x1fdcff, 0x1fd9ff, 0x1fd6ff,
    0x1fd2ff, 0x1fceff, 0x1fc9ff, 0x1fc4ff, 0x1fbfff, 0x1fb9ff, 0x1fb3ff,
    0x1fadff, 0x1fa5ff, 0x1f9dff, 0x1f93ff, 0x1f89ff, 0x1f7fff, 0x1f73ff,
    0x1f67ff, 0x1f5bff, 0x1f4bff, 0x1f3bff, 0x1f27ff, 0x1f13ff, 0x1effff,
    0x1ee7ff, 0x1ecfff, 0x1eb7ff, 0x1e97ff, 0x1e77ff, 0x1e4fff, 0x1e27ff,
    0x1dffff, 0x1dcfff, 0x1d9fff, 0x1d6fff, 0x1d2fff, 0x1cefff, 0x1c9fff,
    0x1c4fff, 0x1bffff, 0x1b9fff, 0x1b3fff, 0x1adfff, 0x1a5fff, 0x19dfff,
    0x193fff, 0x189fff, 0x17ffff, 0x173fff, 0x167fff, 0x15bfff, 0x14bfff,
    0x13bfff, 0x127fff, 0x113fff, 0x0fffff, 0x0e7fff, 0x0cffff, 0x0b7fff,
    0x097fff, 0x077fff, 0x04ffff, 0x027fff};

// LUT for bits 5/6/7/8 of the subphase
alignas(32) static const uint32_t addr_table[16] = {0x1e0, 0x080, 0x060, 0x04d, 0x040, 0x036, 0x02d, 0x026,
                                          0x020, 0x01b, 0x016, 0x011, 0x00d, 0x00a, 0x006, 0x003};

#define UNSCRAMBLE_ADDR_WAVE(i) \
	((BIT(i, 16) << 16) | (BIT(i, 15) << 15) | (BIT(i, 14) << 14) | \
	(BIT(i, 1) << 13)   | (BIT(i, 4) << 12)  | (BIT(i, 9) << 11)  | \
	(BIT(i, 5) << 10)   | (BIT(i, 10) << 9)  | (BIT(i, 3) << 8)   | \
	(BIT(i, 0) << 7)    | (BIT(i, 6) << 6)   | (BIT(i, 11) << 5)  | \
	(BIT(i, 7) << 4)    | (BIT(i, 2) << 3)   | (BIT(i, 12) << 2)  | \
	(BIT(i, 8) << 1)    | (BIT(i, 13) << 0))
#define UNSCRAMBLE_DATA_WAVE(_data) \
	bitswap<8>(_data,7,6,5,4,3,2,1,0)

SoundChip::SoundChip(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7)
{
    load_samples(temp_ic5, temp_ic6, temp_ic7);

    // Exp table to for the subphase
    // TODO: This is bit accurate, but I want to believe there is a better way to compute this function
    for (size_t i = 0; i < 0x10000; i++)
    {
        // ROM IC11
        uint16_t r11_pos = i % 4096;
        uint16_t r11 = (uint16_t)round(exp2f(13.0 + r11_pos / 4096.0) - 4096 * 2);
        bool r11_12 = !((r11 >> 12) & 1);
        bool r11_11 = !((r11 >> 11) & 1);
        bool r11_10 = !((r11 >> 10) & 1);
        bool r11_9 =  !((r11 >> 9) & 1);
        bool r11_8 =  !((r11 >> 8) & 1);
        bool r11_7 =  !((r11 >> 7) & 1);
        bool r11_6 =  !((r11 >> 6) & 1);
        bool r11_5 =  !((r11 >> 5) & 1);
        bool r11_4 =  (r11 >> 4) & 1;
        bool r11_3 =  (r11 >> 3) & 1;
        bool r11_2 =  (r11 >> 2) & 1;
        bool r11_1 =  (r11 >> 1) & 1;
        bool r11_0 =  (r11 >> 0) & 1;

        uint8_t param_bus_0 = ((i / 0x1000) >> 0) & 1;
        uint8_t param_bus_1 = ((i / 0x1000) >> 1) & 1;
        uint8_t param_bus_2 = ((i / 0x1000) >> 2) & 1;
        uint8_t param_bus_3 = ((i / 0x1000) >> 3) & 1;

        // Copy pasted from silicon
        bool result_b0 = (!r11_6 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_5 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (r11_4 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (r11_3 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (r11_2 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_1 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_0 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3);
        bool result_b1 = (!r11_7 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_6 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_5 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (r11_4 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (r11_3 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_2 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_1 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (r11_0 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3);
        bool result_b2 = !(!((!r11_8 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_7 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_6 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_5 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (r11_4 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_3 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_2 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (r11_1 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !(r11_0 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3));
        bool result_b3 = !(!((!r11_9 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_8 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_7 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_6 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_5 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_4 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_3 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (r11_2 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !((r11_1 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_0 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b4 = !(!((!r11_10 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_9 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_8 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_7 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_6 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_5 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (r11_4 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (r11_3 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !((r11_2 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_1 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_0 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (0 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b5 = !(!((!r11_11 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_10 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_9 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_8 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_7 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_6 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_5 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (r11_4 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !((r11_3 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_2 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_1 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (r11_0 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b6 = !(!((!r11_12 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_11 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_10 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_9 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_8 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_7 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_6 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_5 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !((r11_4 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_3 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_2 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (r11_1 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b7 = !(!((1 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_12 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_11 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_10 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_9 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_8 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_7 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_6 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !((!r11_5 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_4 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_3 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (r11_2 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b8 = !(!((0 && !param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (1 && param_bus_0 && !param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_12 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_11 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_10 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_9 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_8 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_7 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3)) && !((!r11_6 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_5 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (r11_4 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (r11_3 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b9 = !(!((1 && !param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_12 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_11 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_10 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_9 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_8 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_7 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_6 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3)) && !((!r11_5 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (r11_4 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)));
        bool result_b10 = !(!((1 && param_bus_0 && param_bus_1 && !param_bus_2 && !param_bus_3) || (!r11_12 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_11 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_10 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_9 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_8 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_7 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_6 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3)) && !(!r11_5 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3));
        bool result_b11 = (1 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_12 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_11 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_10 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_9 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_8 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_7 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_6 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3);
        bool result_b12 = (0 && !param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (1 && param_bus_0 && !param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_12 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_11 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_10 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_9 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_8 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_7 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3);
        bool result_b13 = (1 && !param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_12 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) || (!r11_11 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_10 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_9 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) || (!r11_8 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3);
        bool result_b14 = !(1 && !(1 && param_bus_0 && param_bus_1 && param_bus_2 && !param_bus_3) && !(!r11_12 && !param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_11 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_10 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_9 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3));
        bool result_b15 = !(!(!param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_12 && param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_11 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_10 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3));
        bool result_b16 = !(!(param_bus_0 && !param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_12 && !param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_11 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3));
        bool result_b17 = !(!(!param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3) && !(!r11_12 && param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3));
        bool result_b18 = param_bus_0 && param_bus_1 && !param_bus_2 && param_bus_3;
        
        uint32_t result =
            result_b18 << 18 | result_b17 << 17 | result_b16 << 16 | result_b15 << 15 | result_b14 << 14 | result_b13 << 13 |
            result_b12 << 12 | result_b11 << 11 | result_b10 << 10 | result_b9 << 9 | result_b8 << 8 | result_b7 << 7 |
            result_b6 << 6 | result_b5 << 5 | result_b4 << 4 | result_b3 << 3 | result_b2 << 2 | result_b1 << 1 | result_b0 << 0;
        phase_exp_table[i] = result;
    }

    // Exp table to decode samples
    // TODO: This is bit accurate, but I want to believe there is a better way to compute this function
    for (size_t i = 0; i < 0x8000; i++)
    {
        // ROM IC10
        uint16_t r10_pos = i % 1024;
        uint16_t r10 = (uint16_t)round(exp2f(11.0 + ~r10_pos / 1024.0) - 1024);
        bool r10_9 = (r10 >> 0) & 1;
        bool r10_8 = (r10 >> 1) & 1;
        bool r10_0 = (r10 >> 2) & 1;
        bool r10_1 = (r10 >> 3) & 1;
        bool r10_2 = (r10 >> 4) & 1;
        bool r10_3 = !((r10 >> 5) & 1);
        bool r10_4 = !((r10 >> 6) & 1);
        bool r10_5 = !((r10 >> 7) & 1);
        bool r10_6 = !((r10 >> 8) & 1);
        bool r10_7 = !((r10 >> 9) & 1);

        bool wavein_sign = i >= 0x4000;
        uint8_t add_r_0 = ((i / 0x400) >> 0) & 1;
        uint8_t add_r_1 = ((i / 0x400) >> 1) & 1;
        uint8_t add_r_2 = ((i / 0x400) >> 2) & 1;
        uint8_t add_r_3 = ((i / 0x400) >> 3) & 1;

        // Copy pasted from silicon
        bool result_b14 = !((!(!add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) && !wavein_sign) || (!add_r_3 && !add_r_2 && !add_r_1 && !add_r_0 && wavein_sign));
        bool result_b13 = !((((!r10_7 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && wavein_sign) || (!((!r10_7 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !wavein_sign));
        bool result_b12 = !((((!r10_6 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!add_r_3 && !add_r_2 && add_r_1 && !add_r_0)) && wavein_sign) || (!((!r10_6 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!add_r_3 && !add_r_2 && add_r_1 && !add_r_0)) && !wavein_sign));
        bool result_b11 = !((((!r10_5 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_7 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (1 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0)) && wavein_sign) || (!((!r10_5 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_7 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (1 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0)) && !wavein_sign));
        bool result_b10 = !((!((!r10_7 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_6 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && !(!add_r_3 && add_r_2 && !add_r_1 && !add_r_0) && !wavein_sign) || (!(!((!r10_7 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_6 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && !(!add_r_3 && add_r_2 && !add_r_1 && !add_r_0)) && wavein_sign));
        bool result_b9 = !((((1 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_5 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && wavein_sign) || (!((1 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_5 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && !wavein_sign));
        bool result_b8 = !((((1 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (1 && 0)) && wavein_sign) || (!((1 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (1 && 0)) && !wavein_sign));
        bool result_b7 = !((((1 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && wavein_sign) || (!((1 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && !wavein_sign));
        bool result_b6 = !((!((1 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !(r10_0 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) && !wavein_sign) || (!(!((1 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !(r10_0 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && wavein_sign));
        bool result_b5 = !((!((!r10_7 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_0 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !((r10_9 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !wavein_sign) || (!(!((!r10_7 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_6 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_0 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !((r10_9 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (add_r_3 && !add_r_2 && !add_r_1 && add_r_0))) && wavein_sign));
        bool result_b4 = !((!((r10_8 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (r10_9 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_0 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_2 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && add_r_1 && add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (add_r_3 && !add_r_2 && add_r_1 && !add_r_0)) && !wavein_sign) || (!(!((r10_8 && !add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (r10_9 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_0 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_2 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && !add_r_3 && add_r_2 && add_r_1 && add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (add_r_3 && !add_r_2 && add_r_1 && !add_r_0))) && wavein_sign));
        bool result_b3 = !((!((r10_8 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_9 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_0 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_1 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_7 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (add_r_3 && !add_r_2 && add_r_1 && add_r_0)) && !wavein_sign) || (!(!((r10_8 && !add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (r10_9 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_0 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_1 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_4 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_7 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (add_r_3 && !add_r_2 && add_r_1 && add_r_0))) && wavein_sign));
        bool result_b2 = !((!((r10_8 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_9 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_0 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (r10_2 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_4 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_7 && add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (add_r_3 && add_r_2 && !add_r_1 && !add_r_0)) && !wavein_sign) || (!(!((r10_8 && !add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (r10_9 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_0 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (r10_2 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (!r10_3 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_4 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_7 && add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (add_r_3 && add_r_2 && !add_r_1 && !add_r_0))) && wavein_sign));
        bool result_b1 = !((!((r10_8 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_9 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_0 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (r10_1 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_3 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_4 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_7 && add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (add_r_3 && add_r_2 && !add_r_1 && add_r_0)) && !wavein_sign) || (!(!((r10_8 && !add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (r10_9 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_0 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (r10_1 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (r10_2 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (!r10_3 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_4 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0)) && !((!r10_6 && add_r_3 && !add_r_2 && add_r_1 && add_r_0) || (!r10_7 && add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (add_r_3 && add_r_2 && !add_r_1 && add_r_0))) && wavein_sign));
        bool result_b0 = !((!((r10_8 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_9 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (r10_0 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (r10_2 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_3 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && add_r_1 && add_r_0)) && !((!r10_6 && add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (add_r_3 && add_r_2 && add_r_1 && !add_r_0)) && !wavein_sign) || (!(!((r10_8 && !add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (r10_9 && !add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (r10_0 && !add_r_3 && add_r_2 && add_r_1 && !add_r_0) || (r10_1 && !add_r_3 && add_r_2 && add_r_1 && add_r_0) || (r10_2 && add_r_3 && !add_r_2 && !add_r_1 && !add_r_0) || (!r10_3 && add_r_3 && !add_r_2 && !add_r_1 && add_r_0) || (!r10_4 && add_r_3 && !add_r_2 && add_r_1 && !add_r_0) || (!r10_5 && add_r_3 && !add_r_2 && add_r_1 && add_r_0)) && !((!r10_6 && add_r_3 && add_r_2 && !add_r_1 && !add_r_0) || (!r10_7 && add_r_3 && add_r_2 && !add_r_1 && add_r_0) || (add_r_3 && add_r_2 && add_r_1 && !add_r_0))) && wavein_sign));
        
        uint16_t result =
            result_b14 << 14 | result_b13 << 13 | result_b12 << 12 | result_b11 << 11 | result_b10 << 10 |
            result_b9 << 9 | result_b8 << 8 | result_b7 << 7 | result_b6 << 6 | result_b5 << 5 |
            result_b4 << 4 | result_b3 << 3 | result_b2 << 2 | result_b1 << 1 | result_b0 << 0;
        samples_exp_table[i] = result;
    }
    samples_exp_table[0x8000] = samples_exp_table[0x8001] = 0;

    // (pitch registers start at 0)
    for (unsigned i = 0; i < NUM_LANES; i++)
        m_lanes.phase_inc[i] = phase_exp_table[0];

    if (!set_simd(g_default_simd))
        set_simd(Simd::Auto);
}

u8 SoundChip::read(size_t offset)
{
    return m_irq_id;
}

void SoundChip::write(size_t offset, u8 data)
{
    unsigned voiceI = (unsigned)(offset / 0x100);
    unsigned partI = (unsigned)(offset % 0x100 / 0x10);
    unsigned field = (unsigned)(offset % 8);

    if (voiceI >= NUM_VOICES || partI >= PARTS_PER_VOICE_MEM || field >= 8)
    {
        printf("ERROR: received invalid SA write %02x %02x %02x %02x\n", voiceI, partI, field, data);
        return;
    }

    // flags seems to be common for all parts?
    if (field == 0x6)
    {
        for (unsigned p = 0; p < PARTS_PER_VOICE; p++)
        {
            m_lanes.flags_0_mask[voiceI * PARTS_PER_VOICE + p] = (data & 1) ? 0xffffffffu : 0;
            m_lanes.flags_1_mask[voiceI * PARTS_PER_VOICE + p] = (data & 2) ? 0xffffffffu : 0;
        }
        return;
    }
    // (parts 10 to 15 of a voice's register memory do not sound)
    if (partI >= PARTS_PER_VOICE)
        return;
    const unsigned lane = voiceI * PARTS_PER_VOICE + partI;

    if (field == 0x0 || field == 0x1)
    {
        uint16_t &pitch = m_pitch[lane];
        pitch = field == 0x0 ? (uint16_t)((pitch & 0x00FF) | (data << 8)) : (uint16_t)((pitch & 0xFF00) | data);
        m_lanes.phase_inc[lane] = phase_exp_table[pitch];
        m_lanes.pitch_hi_mask[lane] = (pitch & 0xC000) == 0xC000 ? 0xffffffffu : 0;
    }
    else if (field == 0x2)
        m_lanes.wave_addr_loop[lane] = data;
    else if (field == 0x3)
        m_lanes.wave_addr_high[lane] = data;
    else if (field == 0x4)
        m_lanes.env_dest[lane] = data;
    else if (field == 0x5)
        m_lanes.env_speed[lane] = data;
    else if (field == 0x7)
        m_lanes.env_offset[lane] = data;
}

// ---------------------------------------------------------------------------
// update(): the same kernel (sound_chip_kernel.inc) for each instruction set

// Portable: one part at a time.
namespace sa_scalar {
#define KFN
typedef uint32_t V;
static const unsigned W = 1;
static inline V load(const uint32_t *p) { return *p; }
static inline void store(uint32_t *p, V v) { *p = v; }
static inline V set1(uint32_t v) { return v; }
static inline V add(V a, V b) { return a + b; }
static inline V sub(V a, V b) { return a - b; }
static inline V and_(V a, V b) { return a & b; }
static inline V or_(V a, V b) { return a | b; }
static inline V xor_(V a, V b) { return a ^ b; }
static inline V andnot(V a, V b) { return ~a & b; }
template <int n> static inline V srl(V a) { return a >> n; }
template <int n> static inline V sll(V a) { return a << n; }
static inline V eq(V a, V b) { return a == b ? 0xffffffffu : 0; }
static inline V gt(V a, V b) { return (int32_t)a > (int32_t)b ? 0xffffffffu : 0; }
static inline V sel(V m, V a, V b) { return (m & a) | (~m & b); }
static inline unsigned lanes(V m) { return m & 1; }
static inline V gather32(const uint32_t *t, V i) { return t[i]; }
static inline V gather16(const uint16_t *t, V i) { return t[i]; }
static inline void gather_wave(const SoundChip::WaveSample *w, V addr, V &w0, V &w1)
{
    w0 = w[addr].exp | (uint32_t)w[addr].delta << 16;
    w1 = w[addr].exp_sign | (uint32_t)w[addr].delta_sign << 8;
}
static inline s32 hsum(V a) { return (s32)a; }
#include "sound_chip_kernel.inc"
#undef KFN
}

#if RD_SSE2
// SSE2 (every x86-64 CPU): 4 parts at a time; table lookups one by one.
namespace sa_sse2 {
#define KFN
typedef __m128i V;
static const unsigned W = 4;
static inline V load(const uint32_t *p) { return _mm_loadu_si128((const __m128i *)p); }
static inline void store(uint32_t *p, V v) { _mm_storeu_si128((__m128i *)p, v); }
static inline V set1(uint32_t v) { return _mm_set1_epi32((int)v); }
static inline V add(V a, V b) { return _mm_add_epi32(a, b); }
static inline V sub(V a, V b) { return _mm_sub_epi32(a, b); }
static inline V and_(V a, V b) { return _mm_and_si128(a, b); }
static inline V or_(V a, V b) { return _mm_or_si128(a, b); }
static inline V xor_(V a, V b) { return _mm_xor_si128(a, b); }
static inline V andnot(V a, V b) { return _mm_andnot_si128(a, b); }
template <int n> static inline V srl(V a) { return _mm_srli_epi32(a, n); }
template <int n> static inline V sll(V a) { return _mm_slli_epi32(a, n); }
static inline V eq(V a, V b) { return _mm_cmpeq_epi32(a, b); }
static inline V gt(V a, V b) { return _mm_cmpgt_epi32(a, b); }
static inline V sel(V m, V a, V b) { return _mm_or_si128(_mm_and_si128(m, a), _mm_andnot_si128(m, b)); }
static inline unsigned lanes(V m) { return (unsigned)_mm_movemask_ps(_mm_castsi128_ps(m)); }
static inline V gather32(const uint32_t *t, V idx)
{
    alignas(16) uint32_t i[4];
    _mm_store_si128((__m128i *)i, idx);
    return _mm_set_epi32((int)t[i[3]], (int)t[i[2]], (int)t[i[1]], (int)t[i[0]]);
}
static inline V gather16(const uint16_t *t, V idx)
{
    alignas(16) uint32_t i[4];
    _mm_store_si128((__m128i *)i, idx);
    return _mm_set_epi32(t[i[3]], t[i[2]], t[i[1]], t[i[0]]);
}
static inline void gather_wave(const SoundChip::WaveSample *w, V addr, V &w0, V &w1)
{
    alignas(16) uint32_t a[4];
    _mm_store_si128((__m128i *)a, addr);
    const SoundChip::WaveSample &s0 = w[a[0]], &s1 = w[a[1]], &s2 = w[a[2]], &s3 = w[a[3]];
    w0 = _mm_set_epi32((int)(s3.exp | (uint32_t)s3.delta << 16), (int)(s2.exp | (uint32_t)s2.delta << 16),
                       (int)(s1.exp | (uint32_t)s1.delta << 16), (int)(s0.exp | (uint32_t)s0.delta << 16));
    w1 = _mm_set_epi32(s3.exp_sign | s3.delta_sign << 8, s2.exp_sign | s2.delta_sign << 8,
                       s1.exp_sign | s1.delta_sign << 8, s0.exp_sign | s0.delta_sign << 8);
}
static inline s32 hsum(V a)
{
    a = _mm_add_epi32(a, _mm_shuffle_epi32(a, 0x4e));
    a = _mm_add_epi32(a, _mm_shuffle_epi32(a, 0xb1));
    return _mm_cvtsi128_si32(a);
}
#include "sound_chip_kernel.inc"
#undef KFN
}
#endif

#if RD_AVX2
// AVX2 (most x86 CPUs since 2013, checked at run time): 8 parts at a time,
// table lookups with gather instructions.
namespace sa_avx2 {
#define KFN RD_TARGET_AVX2
typedef __m256i V;
static const unsigned W = 8;
KFN static inline V load(const uint32_t *p) { return _mm256_loadu_si256((const __m256i *)p); }
KFN static inline void store(uint32_t *p, V v) { _mm256_storeu_si256((__m256i *)p, v); }
KFN static inline V set1(uint32_t v) { return _mm256_set1_epi32((int)v); }
KFN static inline V add(V a, V b) { return _mm256_add_epi32(a, b); }
KFN static inline V sub(V a, V b) { return _mm256_sub_epi32(a, b); }
KFN static inline V and_(V a, V b) { return _mm256_and_si256(a, b); }
KFN static inline V or_(V a, V b) { return _mm256_or_si256(a, b); }
KFN static inline V xor_(V a, V b) { return _mm256_xor_si256(a, b); }
KFN static inline V andnot(V a, V b) { return _mm256_andnot_si256(a, b); }
template <int n> KFN static inline V srl(V a) { return _mm256_srli_epi32(a, n); }
template <int n> KFN static inline V sll(V a) { return _mm256_slli_epi32(a, n); }
KFN static inline V eq(V a, V b) { return _mm256_cmpeq_epi32(a, b); }
KFN static inline V gt(V a, V b) { return _mm256_cmpgt_epi32(a, b); }
KFN static inline V sel(V m, V a, V b) { return _mm256_blendv_epi8(b, a, m); }
KFN static inline unsigned lanes(V m) { return (unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(m)); }
KFN static inline V gather32(const uint32_t *t, V idx) { return _mm256_i32gather_epi32((const int *)t, idx, 4); }
// (reads 32 bits at each 16-bit entry: the table has 2 spare entries)
KFN static inline V gather16(const uint16_t *t, V idx)
{
    return _mm256_and_si256(_mm256_i32gather_epi32((const int *)t, idx, 2), _mm256_set1_epi32(0xffff));
}
// (x86 is little-endian: the first word of a WaveSample is exp | delta << 16)
KFN static inline void gather_wave(const SoundChip::WaveSample *w, V addr, V &w0, V &w1)
{
    const int *base = (const int *)w;
    V idx = _mm256_slli_epi32(addr, 1);
    w0 = _mm256_i32gather_epi32(base, idx, 4);
    w1 = _mm256_i32gather_epi32(base + 1, idx, 4);
}
KFN static inline s32 hsum(V a)
{
    __m128i s = _mm_add_epi32(_mm256_castsi256_si128(a), _mm256_extracti128_si256(a, 1));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0x4e));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0xb1));
    return _mm_cvtsi128_si32(s);
}
#include "sound_chip_kernel.inc"
#undef KFN
}

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static void cpuid(unsigned leaf, unsigned subleaf, unsigned r[4])
{
    int x[4];
    __cpuidex(x, (int)leaf, (int)subleaf);
    for (int i = 0; i < 4; i++)
        r[i] = (unsigned)x[i];
}
static unsigned long long xgetbv0() { return _xgetbv(0); }
#else
static void cpuid(unsigned leaf, unsigned subleaf, unsigned r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(subleaf));
}
static unsigned long long xgetbv0()
{
    unsigned lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((unsigned long long)hi << 32) | lo;
}
#endif

// AVX2 in the CPU, and the OS saving the YMM registers
static bool cpu_has_avx2()
{
    static const bool has = [] {
        unsigned r[4];
        cpuid(0, 0, r);
        if (r[0] < 7)
            return false;
        cpuid(1, 0, r);
        const bool osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
        if (!osxsave || !avx || (xgetbv0() & 6) != 6)
            return false;
        cpuid(7, 0, r);
        return ((r[1] >> 5) & 1) != 0;
    }();
    return has;
}
#endif

#if RD_NEON
// Neon (every ARM64 CPU): 4 parts at a time; table lookups one by one.
namespace sa_neon {
#define KFN
typedef uint32x4_t V;
static const unsigned W = 4;
static inline V load(const uint32_t *p) { return vld1q_u32(p); }
static inline void store(uint32_t *p, V v) { vst1q_u32(p, v); }
static inline V set1(uint32_t v) { return vdupq_n_u32(v); }
static inline V add(V a, V b) { return vaddq_u32(a, b); }
static inline V sub(V a, V b) { return vsubq_u32(a, b); }
static inline V and_(V a, V b) { return vandq_u32(a, b); }
static inline V or_(V a, V b) { return vorrq_u32(a, b); }
static inline V xor_(V a, V b) { return veorq_u32(a, b); }
static inline V andnot(V a, V b) { return vbicq_u32(b, a); }
template <int n> static inline V srl(V a) { return vshrq_n_u32(a, n); }
template <int n> static inline V sll(V a) { return vshlq_n_u32(a, n); }
static inline V eq(V a, V b) { return vceqq_u32(a, b); }
static inline V gt(V a, V b) { return vcgtq_s32(vreinterpretq_s32_u32(a), vreinterpretq_s32_u32(b)); }
static inline V sel(V m, V a, V b) { return vbslq_u32(m, a, b); }
static inline unsigned lanes(V m)
{
    static const uint32_t bit[4] = {1, 2, 4, 8};
    return vaddvq_u32(vandq_u32(m, vld1q_u32(bit)));
}
static inline V gather32(const uint32_t *t, V idx)
{
    uint32_t i[4];
    vst1q_u32(i, idx);
    const uint32_t r[4] = {t[i[0]], t[i[1]], t[i[2]], t[i[3]]};
    return vld1q_u32(r);
}
static inline V gather16(const uint16_t *t, V idx)
{
    uint32_t i[4];
    vst1q_u32(i, idx);
    const uint32_t r[4] = {t[i[0]], t[i[1]], t[i[2]], t[i[3]]};
    return vld1q_u32(r);
}
static inline void gather_wave(const SoundChip::WaveSample *w, V addr, V &w0, V &w1)
{
    uint32_t a[4], r0[4], r1[4];
    vst1q_u32(a, addr);
    for (int k = 0; k < 4; k++)
    {
        const SoundChip::WaveSample &s = w[a[k]];
        r0[k] = s.exp | (uint32_t)s.delta << 16;
        r1[k] = s.exp_sign | (uint32_t)s.delta_sign << 8;
    }
    w0 = vld1q_u32(r0);
    w1 = vld1q_u32(r1);
}
static inline s32 hsum(V a) { return (s32)vaddvq_u32(a); }
#include "sound_chip_kernel.inc"
#undef KFN
}
#endif

static SoundChip::Kernel kernel_for(SoundChip::Simd s)
{
    switch (s)
    {
    case SoundChip::Simd::Scalar:
        return sa_scalar::update;
#if RD_SSE2
    case SoundChip::Simd::SSE2:
        return sa_sse2::update;
#endif
#if RD_AVX2
    case SoundChip::Simd::AVX2:
        return cpu_has_avx2() ? sa_avx2::update : nullptr;
#endif
#if RD_NEON
    case SoundChip::Simd::Neon:
        return sa_neon::update;
#endif
    default:
        return nullptr;
    }
}

static SoundChip::Simd best_simd()
{
    for (SoundChip::Simd s : {SoundChip::Simd::AVX2, SoundChip::Simd::SSE2, SoundChip::Simd::Neon})
        if (kernel_for(s))
            return s;
    return SoundChip::Simd::Scalar;
}

bool SoundChip::simd_available(Simd s)
{
    return s == Simd::Auto || kernel_for(s) != nullptr;
}

const char *SoundChip::simd_name(Simd s)
{
    switch (s)
    {
    case Simd::Auto: return "auto";
    case Simd::Scalar: return "scalar";
    case Simd::SSE2: return "sse2";
    case Simd::AVX2: return "avx2";
    case Simd::Neon: return "neon";
    }
    return "?";
}

bool SoundChip::set_simd(Simd s)
{
    if (s == Simd::Auto)
        s = best_simd();
    Kernel k = kernel_for(s);
    if (!k)
        return false;
    m_kernel = k;
    m_simd = s;
    return true;
}

bool SoundChip::set_default_simd(Simd s)
{
    if (!simd_available(s))
        return false;
    g_default_simd = s;
    return true;
}

s32 SoundChip::update()
{
    int irq_lane;
    s32 result = m_kernel(m_lanes, samples_exp_table, wave->s, &irq_lane);

    if (irq_lane >= 0 && !m_irq_triggered)
    {
        m_irq_id = (uint8_t)((irq_lane % PARTS_PER_VOICE) | ((irq_lane / PARTS_PER_VOICE) << 4));
        m_irq_triggered = true;
    }
    return result;
}

void SoundChip::load_samples(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7)
{
    if (!own_wave)
        own_wave.reset(new WaveRom());
    decode_wave_rom(*own_wave, temp_ic5, temp_ic6, temp_ic7);
    wave = own_wave.get();
}

void SoundChip::decode_wave_rom(WaveRom &out, const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7)
{
    // 3 x 128 KB: on the heap, not the stack (host threads that call
    // setCurrentProgram/setStateInformation may have small stacks)
    std::vector<u8> ic5(0x20000), ic6(0x20000), ic7(0x20000);
    for (size_t srcpos = 0x00; srcpos < 0x20000; srcpos++) {
		ic5[srcpos] = UNSCRAMBLE_DATA_WAVE(temp_ic5[UNSCRAMBLE_ADDR_WAVE(srcpos)]);
	}
	for (size_t srcpos = 0x00; srcpos < 0x20000; srcpos++) {
		ic6[srcpos] = UNSCRAMBLE_DATA_WAVE(temp_ic6[UNSCRAMBLE_ADDR_WAVE(srcpos)]);
	}
	for (size_t srcpos = 0x00; srcpos < 0x20000; srcpos++) {
		ic7[srcpos] = UNSCRAMBLE_DATA_WAVE(temp_ic7[UNSCRAMBLE_ADDR_WAVE(srcpos)]);
	}

    // Wave rom values
    for (size_t i = 0; i < 0x20000; i++)
    {
        size_t descrambled_i = (
            ((i >> 0) & 1) << 0 |
            ((~i >> 1) & 1) << 1 |
            ((i >> 2) & 1) << 2 |
            ((~i >> 3) & 1) << 3 |
            ((i >> 4) & 1) << 4 |
            ((~i >> 5) & 1) << 5 |
            ((i >> 6) & 1) << 6 |
            ((i >> 7) & 1) << 7 |
            ((~i >> 8) & 1) << 8 |
            ((~i >> 9) & 1) << 9 |
            ((i >> 10) & 1) << 10 |
            ((i >> 11) & 1) << 11 |
            ((i >> 12) & 1) << 12 |
            ((i >> 13) & 1) << 13 |
            ((i >> 14) & 1) << 14 |
            ((i >> 15) & 1) << 15 |
            ((i >> 16) & 1) << 16
        );

        uint16_t exp_sample = (
            ((ic5[descrambled_i] >> 0) & 1) << 13 |
            ((ic6[descrambled_i] >> 4) & 1) << 12 |
            ((ic7[descrambled_i] >> 4) & 1) << 11 |
            ((~ic6[descrambled_i] >> 0) & 1) << 10 |
            ((ic7[descrambled_i] >> 7) & 1) << 9 |
            ((ic5[descrambled_i] >> 7) & 1) << 8 |
            ((~ic5[descrambled_i] >> 5) & 1) << 7 |
            ((ic6[descrambled_i] >> 2) & 1) << 6 |
            ((ic7[descrambled_i] >> 2) & 1) << 5 |
            ((ic7[descrambled_i] >> 1) & 1) << 4 |
            ((~ic5[descrambled_i] >> 1) & 1) << 3 |
            ((ic5[descrambled_i] >> 3) & 1) << 2 |
            ((ic6[descrambled_i] >> 5) & 1) << 1 |
            ((~ic6[descrambled_i] >> 7) & 1) << 0
        );
        bool exp_sign = (~ic7[descrambled_i] >> 3) & 1;
        out.s[i].exp = exp_sample;
        out.s[i].exp_sign = exp_sign;

        uint16_t delta_sample = (
            ((~ic7[descrambled_i] >> 6) & 1) << 8 |
            ((ic5[descrambled_i] >> 4) & 1) << 7 |
            ((ic7[descrambled_i] >> 0) & 1) << 6 |
            ((~ic6[descrambled_i] >> 3) & 1) << 5 |
            ((ic5[descrambled_i] >> 2) & 1) << 4 |
            ((~ic5[descrambled_i] >> 6) & 1) << 3 |
            ((ic6[descrambled_i] >> 6) & 1) << 2 |
            ((ic7[descrambled_i] >> 5) & 1) << 1 |
            ((~ic6[descrambled_i] >> 7) & 1) << 0
        );
        bool delta_sign = (ic6[descrambled_i] >> 1) & 1;
        out.s[i].delta = delta_sample;
        out.s[i].delta_sign = delta_sign;
        out.s[i].pad = 0;
    }
}
