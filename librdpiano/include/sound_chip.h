#ifndef SOUND_CHIP_H
#define SOUND_CHIP_H

#include <stdio.h>
#include <stdint.h>
#include <algorithm>
#include <memory>
#include "mame_utils.h"

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // padding for the SIMD arrays' alignment
#endif

class SoundChip {
public:
  SoundChip(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7);

  u8 read(size_t offset);
  void write(size_t offset, u8 data);

  s32 update();

  // Decoded wave ROM (IC5/IC6/IC7) of one sound set. One 8-byte record per
  // sample, so that a part reads a single cache line per step; the AVX2
  // update reads each record as two 32-bit words (sound_chip_kernel.inc).
  struct WaveSample {
    uint16_t exp;          // log magnitude
    uint16_t delta;        // log difference to the next sample (9 bits)
    uint8_t exp_sign;
    uint8_t delta_sign;
    uint16_t pad;
  };
  struct WaveRom {
    WaveSample s[0x20000];
  };
  static void decode_wave_rom(WaveRom &out, const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7);

  // Decode into this chip's own wave ROM and use it.
  void load_samples(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7);
  // Use a wave ROM decoded elsewhere (nullptr: the chip's own). Only swaps a
  // pointer, so it is safe on the audio thread.
  void use_wave_rom(const WaveRom *rom) { wave = rom ? rom : own_wave.get(); }

  static constexpr unsigned NUM_VOICES = 16;
  static constexpr unsigned PARTS_PER_VOICE = 10;
  static constexpr unsigned NUM_LANES = NUM_VOICES * PARTS_PER_VOICE;

  // Envelope state of one part (for diagnostics; env_value has 28 bits, the
  // top 8 a log level of about 0.38 dB per step)
  struct PartState {
    uint32_t env_value;
    uint8_t env_dest;
    uint8_t env_speed;
  };
  PartState part_state(unsigned voice, unsigned part) const {
    const unsigned i = voice * PARTS_PER_VOICE + part;
    return {m_lanes.env_value[i], (uint8_t)m_lanes.env_dest[i], (uint8_t)m_lanes.env_speed[i]};
  }

  // Envelope level of a voice's loudest part (env_value >> 20, a log scale
  // of about 0.38 dB per step; 0 = silent).
  int voice_level(unsigned voice) const {
    int lv = 0;
    for (unsigned p = 0; p < PARTS_PER_VOICE; p++)
      lv = std::max<int>(lv, (int)(m_lanes.env_value[voice * PARTS_PER_VOICE + p] >> 20));
    return lv;
  }

  // Implementations of update(). They give the same output, bit for bit;
  // Auto picks the fastest that this build and CPU support (AVX2 is checked
  // at run time; SSE2 is part of x86-64 and Neon of ARM64).
  enum class Simd { Auto, Scalar, SSE2, AVX2, Neon };
  static bool simd_available(Simd s);
  static const char *simd_name(Simd s);
  Simd simd() const { return m_simd; }
  // Choose the implementation (for testing and benchmarks). Returns false,
  // and changes nothing, if it is not available.
  bool set_simd(Simd s);
  // The implementation that chips created from now on start with.
  static bool set_default_simd(Simd s);

  // if there is an IRQ currently waiting
  bool m_irq_triggered = false;

  // State of the 160 parts that sound (lane = voice * 10 + part), one array
  // per register so that update() can work on 4 or 8 parts at a time. Masks
  // hold 0 or 0xffffffff; the flags register, one per voice, is copied into
  // the lanes of all its parts.
  struct Lanes {
    alignas(32) uint32_t sub_phase[NUM_LANES];
    alignas(32) uint32_t env_value[NUM_LANES];
    alignas(32) uint32_t phase_inc[NUM_LANES];       // phase_exp_table[pitch]
    alignas(32) uint32_t pitch_hi_mask[NUM_LANES];   // pitch bits 15 and 14 set
    alignas(32) uint32_t wave_addr_loop[NUM_LANES];
    alignas(32) uint32_t wave_addr_high[NUM_LANES];
    alignas(32) uint32_t env_dest[NUM_LANES];
    alignas(32) uint32_t env_speed[NUM_LANES];
    alignas(32) uint32_t env_offset[NUM_LANES];
    alignas(32) uint32_t flags_0_mask[NUM_LANES];
    alignas(32) uint32_t flags_1_mask[NUM_LANES];
  };
  // One implementation of update(): returns the sample and sets *irq_lane to
  // the first lane whose envelope segment ended (-1 if none).
  using Kernel = s32 (*)(Lanes &lanes, const uint16_t *exp_table, const WaveSample *wave, int *irq_lane);

private:
  static constexpr unsigned PARTS_PER_VOICE_MEM = 16;

  std::unique_ptr<WaveRom> own_wave;
  const WaveRom *wave = nullptr;

  uint32_t phase_exp_table[0x10000];
  // (+2: the AVX2 update reads 32 bits at each 16-bit entry)
  alignas(32) uint16_t samples_exp_table[0x8000 + 2];

  Lanes m_lanes = {};
  uint16_t m_pitch[NUM_LANES] = {};   // pitch registers, written a byte at a time
  Kernel m_kernel = nullptr;
  Simd m_simd = Simd::Scalar;
  uint8_t m_irq_id = 0;               // voice/part that triggered the IRQ
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#endif
