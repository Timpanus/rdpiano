// Sound-regression test: renders fixed MIDI through the emulator and the
// chorus / phaser models (the plugin's integer signal path, before the
// resampler) and compares a hash of each case's output with a stored
// reference. Any change to the sound changes a hash.
//
//   golden --roms DIR --check librdpiano/test/golden.txt   (exit 1 on change)
//   golden --roms DIR --update librdpiano/test/golden.txt  (accept the change)
//   --simd scalar|sse2|avx2|neon  tests one sound-chip implementation (all
//   must give the same hashes; the default is the fastest available)
//
// Build (from the repository root):
//   clang++ -O2 -std=c++17 -I librdpiano/include -I rdpiano_juce/Source
//     librdpiano/test/golden.cpp librdpiano/src/mcu.cpp
//     librdpiano/src/sound_chip.cpp rdpiano_juce/Source/lsp/spaced.cpp
//     rdpiano_juce/Source/lsp/phaser.cpp -o golden.exe
//
// Cases cover all 16 patches, the sustain / sostenuto / soft pedals,
// overlapping notes, All Notes Off, master tune, the phaser, and patch
// changes with keys held (Mcu::prepareReplay / replayKeys, as the plugin).
// Patch tables and effect settings mirror rdpiano_juce/Source/PluginProcessor.cpp.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mcu.h"
#include "lsp/phaser.h"
#include "lsp/spaced.h"

static std::string g_roms = "roms";

static std::vector<u8> loadRom(const char *name, size_t size) {
  std::string path = g_roms + "/" + name;
  std::vector<u8> v(size, 0);
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) {
    fprintf(stderr, "cannot open %s\n", path.c_str());
    exit(2);
  }
  size_t got = fread(v.data(), 1, size, f);
  fclose(f);
  if (got != size) {
    fprintf(stderr, "short read %s\n", path.c_str());
    exit(2);
  }
  return v;
}

// rdpiano_juce/Source/PluginProcessor.cpp
static const char *kSetFiles[3][4] = {
    {"mks20_15179738.BIN", "mks20_15179737.BIN", "mks20_15179736.BIN", "mks20_15179757.BIN"},
    {"mks20_15179741.BIN", "mks20_15179740.BIN", "mks20_15179739.BIN", "mks20_15179757.BIN"},
    {"MK80_IC5.bin", "MK80_IC6.bin", "MK80_IC7.bin", "MK80_IC18.bin"}};
static const int kPatchSet[16] = {0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2};
static const size_t kPatchOffset[16] = {
    0x000000, 0x008000, 0x010000, 0x018000, 0x003c20, 0x00ab50, 0x014260, 0x01bef0,
    0x000020, 0x008000, 0x010000, 0x018000, 0x002c00, 0x00b1f0, 0x012910, 0x0199f0};
static const int kPatchRate[16] = {20000, 20000, 20000, 32000, 32000, 20000, 20000, 32000,
                                   20000, 20000, 20000, 32000, 20000, 20000, 32000, 20000};

struct Sounds {
  std::unique_ptr<SoundChip::WaveRom> wave[3];
  std::vector<u8> params[16];
  std::vector<u8> prog, ic[4];
  Sounds() {
    for (int s = 0; s < 3; s++) {
      auto a = loadRom(kSetFiles[s][0], 0x20000), b = loadRom(kSetFiles[s][1], 0x20000),
           c = loadRom(kSetFiles[s][2], 0x20000);
      wave[s].reset(new SoundChip::WaveRom());
      SoundChip::decode_wave_rom(*wave[s], a.data(), b.data(), c.data());
      if (s == 0) { ic[0] = a; ic[1] = b; ic[2] = c; }
    }
    for (int p = 0; p < 16; p++) {
      auto ic18 = loadRom(kSetFiles[kPatchSet[p]][3], 0x20000);
      params[p].resize(Mcu::PARAMS_IMAGE_SIZE);
      if (p >= 8)  // MK-80 firmware: the whole IC18 with its program table
        Mcu::buildFullParamsImage(params[p].data(), ic18.data());
      else
        Mcu::buildParamsImage(params[p].data(), ic18.data(), kPatchOffset[p]);
      if (p == 0) ic[3] = ic18;
    }
    prog = loadRom("RD200_B.bin", 0x2000);
    progMk80 = loadRom("MK80_B.bin", 0x4000);
  }
  std::vector<u8> progMk80;
};

// As the plugin: MK-80 patches run on the MK-80 firmware, program 0x30 + n
static bool mk80(int patch) { return patch >= 8; }
static u8 selectByte(int patch) { return mk80(patch) ? (u8)(0x30 | (patch - 8)) : (u8)0x30; }

// MK-80 tone settings (plugin parameters): brightness, punch, stretch,
// tightness, body
struct Tone { int bright = 0, punch = 8, stretch = 0, tight = 0, body = 0; };

// One rendering: emulator + chorus / phaser at the emulator rate, hashed.
struct Run {
  const Sounds &snd;
  std::unique_ptr<Mcu> mcu;
  SpaceD chorus;
  Phaser phaser;
  bool chorusOn = true, phaserOn = false;
  int patch = 0;
  uint64_t hash = 1469598103934665603ULL;  // FNV-1a 64
  long frames = 0;

  Tone tone;
  explicit Run(const Sounds &s, int startPatch, Tone t = Tone()) : snd(s), tone(t) {
    mcu.reset(new Mcu(s.ic[0].data(), s.ic[1].data(), s.ic[2].data(), s.prog.data(), s.ic[3].data()));
    mcu->loadFirmware(s.progMk80.data(), 0x4000);
    patch = startPatch;
    mcu->selectFirmware(mk80(patch));
    mcu->useSounds(s.wave[kPatchSet[patch]].get(), s.params[patch].data());
    // RdPiano_juceAudioProcessor::mcuReset (tune 0)
    mcu->reset();
    const u8 sel = selectByte(patch);
    for (u8 b : {sel, (u8)0xE0, (u8)0x00, (u8)0x00}) mcu->commands_queue.push(b);
    for (int i = 0; i < 1024; i++) mcu->generate_next_sample();
    mcu->commands_queue.push(sel ^ 1);
    mcu->commands_queue.push(sel);
    if (mk80(patch)) sendTone();
    chorus.reset();
    phaser.reset();
  }
  void sendTone() {
    for (u8 b : {(u8)0x92, (u8)tone.bright, (u8)tone.punch, (u8)0x93, (u8)tone.stretch, (u8)0,
                 (u8)0x94, (u8)tone.tight, (u8)tone.body})
      mcu->commands_queue.push(b);
  }
  bool r32() const { return kPatchRate[patch] == 32000; }
  void mix(uint32_t v) {
    for (int i = 0; i < 4; i++) {
      hash ^= (v >> (8 * i)) & 0xff;
      hash *= 1099511628211ULL;
    }
  }
  void frame() {
    // effect settings as the plugin's defaults (chorus rate 1, depth 3;
    // phaser rate 0.4, depth 0.8)
    chorus.rate = spaceDRateFromMs(1000.0f / 1380 / 4.0f);
    chorus.depth = spaceDDepth(3 / 15.0f);
    phaser.rate = phaserRateTable[(int)floor(0.4 * 0x7f)];
    phaser.depth = phaserDepthTable[(int)floor(0.8 * 0x7f)];
    int32_t sample = mcu->generate_next_sample(r32());
    int32_t in = sample << 4, l = in, r = in;
    if (chorusOn) {
      chorus.audioInL = chorus.audioInR = in;
      chorus.process();
      l = chorus.audioOutL;
      r = chorus.audioOutR;
    }
    l >>= 5;
    r >>= 5;
    if (phaserOn) {
      phaser.audioInL = l << 4;
      phaser.audioInR = r << 4;
      phaser.process();
      l = phaser.audioOutL >> 5;
      r = phaser.audioOutR >> 5;
    }
    mix((uint32_t)l);
    mix((uint32_t)r);
    frames++;
  }
  void run(double seconds) {
    long n = (long)(seconds * kPatchRate[patch]);
    for (long i = 0; i < n; i++) frame();
  }
  void midi(u8 a, u8 b, u8 c) { mcu->sendMidiCmd(a, b, c); }
  void on(int k, int v) { midi(0x90, (u8)k, (u8)v); }
  void off(int k) { midi(0x80, (u8)k, 0); }
  void cc(int n, int v) { midi(0xB0, (u8)n, (u8)v); }
  void runUntilIdle() {
    for (int i = 0; i < 20000 && mcu->commandsPending(); i++) frame();
  }
  // RdPiano_juceAudioProcessor::applyRequestedChange (no fades: they are
  // output gains, not part of this path)
  void switchPatch(int p) {
    mcu->prepareReplay();
    const bool reboot = mk80(p) != mcu->isMk80Firmware();
    if (reboot) {  // the other firmware: boot it, keeping the key state
      mcu->selectFirmware(mk80(p));
      mcu->resetCpu();
    }
    patch = p;
    mcu->useSounds(snd.wave[kPatchSet[p]].get(), snd.params[p].data());
    const u8 sel = selectByte(p);
    mcu->commands_queue.push(sel ^ 1);
    mcu->commands_queue.push(sel);
    if (reboot) {  // tune (0) and, on the MK-80 firmware, the tone settings
      int wait = kPatchRate[patch] / 200;
      frame();
      mcu->commands_queue.push(sel);
      for (int i = 0; i < wait; i++) frame();
      for (u8 b : {0xE0, 0x00, 0x00}) mcu->commands_queue.push(b);
      for (int i = 0; i < wait; i++) frame();
      mcu->commands_queue.push(sel);
      if (mk80(p)) {
        for (int i = 0; i < wait; i++) frame();
        sendTone();
      }
    }
    runUntilIdle();
    mcu->replayKeys();
  }
  void tune(int n) {  // n: 13-bit tune value, as tuneBytes() sends it
    mcu->prepareReplay();
    int wait = kPatchRate[patch] / 200;
    const u8 sel = selectByte(patch);
    mcu->commands_queue.push(sel);
    for (int i = 0; i < wait; i++) frame();
    mcu->commands_queue.push(0xE0);
    mcu->commands_queue.push((u8)((n >> 7) & 0x7f));
    mcu->commands_queue.push((u8)(n & 0x7f));
    for (int i = 0; i < wait; i++) frame();
    mcu->commands_queue.push(sel);
    runUntilIdle();
    mcu->replayKeys();
  }
};

// A phrase exercising notes, pedals and controllers.
static void phrase(Run &r) {
  r.run(0.05);
  for (int k : {36, 48, 55, 64}) r.on(k, 96);
  r.run(0.4);
  r.cc(66, 127);                                 // sostenuto catches the chord
  for (int k : {36, 48, 55, 64}) r.off(k);
  for (int i = 0; i < 10; i++) {                 // melody over it
    r.on(67 + (i * 5) % 14, 50 + i * 7);
    r.run(0.06);
    r.off(67 + (i * 5) % 14);
  }
  r.cc(66, 0);
  r.cc(64, 127);                                 // sustain
  for (int k : {41, 53, 57, 60}) r.on(k, 70);
  r.run(0.2);
  for (int k : {41, 53, 57, 60}) r.off(k);
  r.on(60, 110);                                 // same key again, overlapping
  r.run(0.1);
  r.on(60, 40);
  r.run(0.1);
  r.off(60);
  r.off(60);
  r.cc(64, 0);
  r.cc(67, 127);                                 // soft pedal
  for (int k : {72, 76, 79}) r.on(k, 100);
  r.run(0.3);
  r.cc(67, 0);
  for (int k : {72, 76, 79}) r.off(k);
  r.on(84, 90);
  r.run(0.2);
  r.cc(123, 0);                                  // all notes off
  r.run(0.6);
}

int main(int argc, char **argv) {
  std::string checkPath, updatePath;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--roms" && i + 1 < argc) g_roms = argv[++i];
    else if (a == "--check" && i + 1 < argc) checkPath = argv[++i];
    else if (a == "--update" && i + 1 < argc) updatePath = argv[++i];
    else if (a == "--simd" && i + 1 < argc) {
      // sound-chip implementation: auto (default), scalar, sse2, avx2, neon
      std::string name = argv[++i];
      bool ok = false;
      for (auto s : {SoundChip::Simd::Auto, SoundChip::Simd::Scalar, SoundChip::Simd::SSE2,
                     SoundChip::Simd::AVX2, SoundChip::Simd::Neon})
        if (name == SoundChip::simd_name(s)) ok = SoundChip::set_default_simd(s);
      if (!ok) {
        fprintf(stderr, "sound-chip implementation '%s' is not available here\n", name.c_str());
        return 2;
      }
    }
  }
  Sounds snd;
  {
    auto probe = std::make_unique<SoundChip>(snd.ic[0].data(), snd.ic[1].data(), snd.ic[2].data());
    printf("sound chip: %s\n", SoundChip::simd_name(probe->simd()));
  }
  std::vector<std::pair<std::string, uint64_t>> results;
  auto add = [&](const std::string &name, Run &r) { results.push_back({name, r.hash}); };
  // (each Run holds the chorus model's 256 KB delay memory: on the heap)

  for (int p = 0; p < 16; p++) {
    auto rp = std::make_unique<Run>(snd, p);
    Run &r = *rp;
    phrase(r);
    char name[32];
    snprintf(name, sizeof name, "patch_%02d", p);
    add(name, r);
  }
  {
    auto rp = std::make_unique<Run>(snd, 6);
    Run &r = *rp;
    r.chorusOn = false;
    r.phaserOn = true;
    phrase(r);
    add("phaser_epiano1", r);
  }
  {
    auto rp = std::make_unique<Run>(snd, 0);
    Run &r = *rp;
    r.on(57, 100);
    r.on(64, 80);
    r.run(0.3);
    r.tune(53);   // 446 Hz
    r.run(0.4);
    r.tune(-54);  // 438 Hz
    r.run(0.4);
    r.off(57);
    r.off(64);
    r.run(0.5);
    add("tune", r);
  }
  {
    auto rp = std::make_unique<Run>(snd, 0);
    Run &r = *rp;
    r.cc(64, 127);
    for (int k : {43, 50, 59, 62}) r.on(k, 90);
    r.run(0.3);
    r.off(43);
    r.off(50);                                  // held by the sustain pedal
    r.cc(66, 127);                              // sostenuto on 59, 62
    r.switchPatch(3);                           // 32 kHz harpsichord
    r.run(0.4);
    r.switchPatch(8);                           // MK-80
    r.run(0.4);
    for (int p : {12, 5, 14, 0}) {              // in quick succession
      r.switchPatch(p);
      r.run(0.02);
    }
    r.run(0.3);
    r.cc(64, 0);
    r.off(59);
    r.off(62);
    r.cc(66, 0);
    r.run(0.6);
    add("switch_held", r);
  }
  {
    // MK-80 tone settings and stretch tuning, changed while playing
    Tone t;
    t.bright = 24; t.punch = 20; t.stretch = 1; t.tight = 16; t.body = 12;
    auto rp = std::make_unique<Run>(snd, 12, t);  // A. Piano 1
    Run &r = *rp;
    phrase(r);
    r.tone.stretch = 2; r.tone.punch = 0; r.tone.tight = 32;
    r.sendTone();
    phrase(r);
    add("mk80_tone", r);
  }
  {
    // MK-80 firmware on the MK-80 patches played as the RD-1000 firmware
    // used to: guards the 16 KB ROM, the timer interrupt and the handshake
    auto rp = std::make_unique<Run>(snd, 10);
    Run &r = *rp;
    for (int k : {30, 45, 52, 61, 70, 82, 94}) r.on(k, 30 + k);
    r.run(0.5);
    for (int k : {30, 45, 52, 61, 70, 82, 94}) r.off(k);
    r.run(1.0);
    add("mk80_release", r);
  }

  FILE *out = updatePath.empty() ? nullptr : fopen(updatePath.c_str(), "w");
  if (out) fprintf(out, "# librdpiano/test/golden.cpp output hashes (FNV-1a 64)\n");
  std::map<std::string, std::string> ref;
  if (!checkPath.empty()) {
    FILE *f = fopen(checkPath.c_str(), "r");
    if (!f) {
      fprintf(stderr, "cannot open %s\n", checkPath.c_str());
      return 2;
    }
    char line[256];
    while (fgets(line, sizeof line, f)) {
      char name[128], h[64];
      if (line[0] != '#' && sscanf(line, "%127s %63s", name, h) == 2) ref[name] = h;
    }
    fclose(f);
  }
  int changed = 0;
  for (auto &[name, h] : results) {
    char hs[32];
    snprintf(hs, sizeof hs, "%016llx", (unsigned long long)h);
    const char *status = "";
    if (!checkPath.empty()) {
      auto it = ref.find(name);
      if (it == ref.end()) { status = "  NEW (not in reference)"; changed++; }
      else if (it->second != hs) { status = "  CHANGED"; changed++; }
    }
    printf("%-16s %s%s\n", name.c_str(), hs, status);
    if (out) fprintf(out, "%s %s\n", name.c_str(), hs);
  }
  if (out) fclose(out);
  if (!checkPath.empty()) {
    if (changed) {
      printf("%d of %zu cases differ from %s: the sound changed. If that is "
             "intended, run with --update.\n", changed, results.size(), checkPath.c_str());
      return 1;
    }
    printf("all %zu cases match %s\n", results.size(), checkPath.c_str());
  }
  return 0;
}
