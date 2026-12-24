#ifndef SOUND_CHIP_H
#define SOUND_CHIP_H

#include <stdio.h>
#include <algorithm>
#include <memory>
#include "mame_utils.h"

class SoundChip {
public:
  SoundChip(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7);

  u8 read(size_t offset);
  void write(size_t offset, u8 data);

  s32 update();

  // Decoded wave ROM (IC5/IC6/IC7) of one sound set.
  struct WaveRom {
    uint16_t samples_exp[0x20000];
    bool samples_exp_sign[0x20000];
    uint16_t samples_delta[0x20000];
    bool samples_delta_sign[0x20000];
  };
  static void decode_wave_rom(WaveRom &out, const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7);

  // Decode into this chip's own wave ROM and use it.
  void load_samples(const u8 *temp_ic5, const u8 *temp_ic6, const u8 *temp_ic7);
  // Use a wave ROM decoded elsewhere (nullptr: the chip's own). Only swaps a
  // pointer, so it is safe on the audio thread.
  void use_wave_rom(const WaveRom *rom) { wave = rom ? rom : own_wave.get(); }

  // Envelope level of a voice's loudest part (env_value >> 20, a log scale
  // of about 0.38 dB per step; 0 = silent).
  int voice_level(unsigned voice) const {
    int lv = 0;
    for (unsigned p = 0; p < PARTS_PER_VOICE; p++)
      lv = std::max<int>(lv, (int)(m_parts[voice][p].env_value >> 20));
    return lv;
  }

  // if there is an IRQ currently waiting
  bool m_irq_triggered = false;

private:
  static constexpr unsigned NUM_VOICES = 16;
  static constexpr unsigned PARTS_PER_VOICE = 10;
  static constexpr unsigned PARTS_PER_VOICE_MEM = 16;

  std::unique_ptr<WaveRom> own_wave;
  const WaveRom *wave = nullptr;

  uint32_t phase_exp_table[0x10000];
  uint16_t samples_exp_table[0x8000];

  struct SA_Part {
    uint32_t sub_phase = 0;
    uint32_t env_value = 0;

    uint16_t pitch_lut_i = 0;
    uint8_t wave_addr_loop = 0;
    uint8_t wave_addr_high = 0;
    uint8_t env_dest = 0;
    uint8_t env_speed = 0;
    bool flags_0 = false;
    bool flags_1 = false;
    uint8_t env_offset = 0;
  };

  SA_Part m_parts[NUM_VOICES][PARTS_PER_VOICE_MEM];    // channel memory
  uint8_t m_irq_id = 0;						                     // voice/part that triggered the IRQ
};

#endif
