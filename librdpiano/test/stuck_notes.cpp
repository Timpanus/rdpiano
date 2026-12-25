// Headless stuck-note (hung-note) test harness for the rdpiano emulator core.
//
// Drives the unmodified librdpiano Mcu exactly the way the JUCE plugin does:
//   - same ROM set (MKS-20 "A" wave ROMs, RD200 CPU-B program, MKS-20 params),
//   - same reset / handshake sequence as RdPiano_juceAudioProcessor::mcuReset,
//   - MIDI delivered per host audio block, every event of a block pushed into
//     the MCU command queue at the first emulated sample of that block (this is
//     what processBlock effectively does).
// After every scenario all keys are released and the sustain pedal is lifted;
// we then let the emulator run and check the sound chip: any voice whose
// envelope is still up after the settle time is reported as a hung note.
//
// Usage:
//   stuck_notes list
//   stuck_notes <scenario> [options]
//   stuck_notes fuzz [options]           random playing, many seeds
//   stuck_notes midi <file.mid> [options] replay a Standard MIDI File
// Options:
//   --seed N        first seed (fuzz) / seed (random scenarios)
//   --runs N        number of fuzz runs
//   --block N       host block size in samples (default 512)
//   --rate N        host sample rate (default 48000)
//   --exact         deliver each MIDI event at its exact emulated sample
//                   instead of at the start of its host block
//   --plugin        mirror the fixed plugin's processBlock timing exactly
//                   (frames per block, drift correction, event positions)
//   --scope T0 T1   print every voice (key:level/flags) every 10 ms
//   --dedupe-pedal  pass only sustain-pedal state changes (diagnostic; the
//                   emulator now does this itself)
//   --fast-cpu      the original CPU timing: a fixed instruction count per
//                   sample instead of the real cycle budget (Mcu::cycle_accurate)
//   --dump-raw F    write the emulator output (int32 samples) to F
//   --timing-log F  log MIDI note-on delivery, command interrupts and the
//                   firmware's first attack write, with times
// Each run also reports audible voice steals, and how many of them happened
// while another voice of the patch was silent (needless cut-offs).
//   --settle S      seconds to wait after the final release (default 3)
//   --trace         print voice levels every 100 ms after the release
//   --events        print the event list
//   --minimize      (fuzz) shrink the first failing case to a minimal repro
//   --pedal P       (fuzz) pedal usage probability 0..1 (default 0.5)
//   --dense         (fuzz) denser/faster playing
//   --overlap       (fuzz) allow re-pressing a key that is still down
//   --save-mid F    write the scenario / minimal repro as a MIDI file
//   --loud-only     only count audible hangs (ignore flag-only mismatches)
//   --level N       envelope level counted as "still sounding" (default 64)
//   --trace-voice V instruction-level trace of voice V (with --trace-from T)
//   --lo/--hi N     (fuzz) key range, default 21..108
//   --roms DIR      ROM directory (default ./roms)
// Every run also counts MIDI-command interrupts that nest inside a running
// command handler (see repro_midi/README.md, mechanism B).

#define _ALLOW_KEYWORD_MACROS
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <queue>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

// White-box access to emulator internals (RAM, sound chip voices).
#define private public
#include "mcu.h"
#undef private

// ---------------------------------------------------------------------------
// ROM loading

static std::string g_romDir = "roms";
static bool g_cycles = true;  // cycle-accurate CPU timing (--fast-cpu: off)

static std::vector<u8> loadRom(const char *name, size_t len) {
  std::string path = g_romDir + "/" + name;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) {
    fprintf(stderr, "cannot open %s (use --roms DIR)\n", path.c_str());
    exit(2);
  }
  std::vector<u8> d(len, 0xff);
  size_t n = fread(d.data(), 1, len, f);
  fclose(f);
  if (n != len) {
    fprintf(stderr, "short read %s\n", path.c_str());
    exit(2);
  }
  return d;
}

struct RomSet {
  std::vector<u8> ic5, ic6, ic7, ic18;
};

struct Roms {
  RomSet sets[3];  // 0 = MKS-20 A, 1 = MKS-20 B, 2 = MK-80 (as the plugin)
  std::vector<u8> prog;
  // the plugin always pairs patch 0's sets: ic5/ic6/ic7/ic18 of set 0
  const std::vector<u8> &ic5 = sets[0].ic5, &ic6 = sets[0].ic6,
                        &ic7 = sets[0].ic7, &ic18 = sets[0].ic18;
  Roms() {
    auto L = [](const char *n) { return loadRom(n, 0x20000); };
    sets[0] = {L("mks20_15179738.BIN"), L("mks20_15179737.BIN"),
               L("mks20_15179736.BIN"), L("mks20_15179757.BIN")};
    sets[1] = {L("mks20_15179741.BIN"), L("mks20_15179740.BIN"),
               L("mks20_15179739.BIN"), L("mks20_15179757.BIN")};
    sets[2] = {L("MK80_IC5.bin"), L("MK80_IC6.bin"), L("MK80_IC7.bin"),
               L("MK80_IC18.bin")};
    prog = loadRom("RD200_B.bin", 0x2000);
#ifndef ORIG_CORE
    progMk80 = loadRom("MK80_B.bin", 0x4000);
    mk80Params.resize(Mcu::PARAMS_IMAGE_SIZE);
    Mcu::buildFullParamsImage(mk80Params.data(), sets[2].ic18.data());
#endif
  }
  // As the plugin: MK-80 patches run on the MK-80 firmware with the whole
  // IC18 (program 0x30 + n)
  std::vector<u8> progMk80, mk80Params;
};
static bool usesMk80(int patch) { return patch >= 8; }
static u8 selectByte(int patch) { return usesMk80(patch) ? (u8)(0x30 | (patch - 8)) : (u8)0x30; }

// Patch tables from rdpiano_juce/Source/PluginProcessor.cpp
static const int kPatchRomSet[16] = {0, 0, 0, 1, 1, 1, 1, 1,
                                     2, 2, 2, 2, 2, 2, 2, 2};
static const size_t kPatchOffset[16] = {
    0x000000, 0x008000, 0x010000, 0x018000, 0x003c20, 0x00ab50,
    0x014260, 0x01bef0, 0x000020, 0x008000, 0x010000, 0x018000,
    0x002c00, 0x00b1f0, 0x012910, 0x0199f0};
static const int kPatchRate[16] = {20000, 20000, 20000, 32000, 32000, 20000,
                                   20000, 32000, 20000, 20000, 20000, 32000,
                                   20000, 20000, 32000, 20000};
static const char *kPatchName[16] = {
    "MKS-20 Piano 1",    "MKS-20 Piano 2",    "MKS-20 Piano 3",
    "MKS-20 Harpsichord", "MKS-20 Clavi",     "MKS-20 Vibraphone",
    "MKS-20 E-Piano 1",  "MKS-20 E-Piano 2",  "MK-80 Classic",
    "MK-80 Special",     "MK-80 Blend",       "MK-80 Contemporary",
    "MK-80 A. Piano 1",  "MK-80 A. Piano 2",  "MK-80 Clavi",
    "MK-80 Vibraphone"};

// Pseudo status bytes for host actions (never sent to the MCU as MIDI):
static const u8 EV_HOST_RESET = 0xF1;    // prepareToPlay -> mcuReset()
static const u8 EV_HOST_PROGRAM = 0xF2;  // setCurrentProgram(d1)
static const u8 EV_HOST_TUNE = 0xF3;     // setMasterTune((d1 - 64) * 512)

// ---------------------------------------------------------------------------
// Events

struct Ev {
  double t;  // seconds
  u8 st, d1, d2;
  int unit;  // grouping id for minimisation (note-on/off pair, pedal pair)
};

static void printEvents(const std::vector<Ev> &evs) {
  for (auto &e : evs) {
    const char *what = "";
    u8 c = e.st >> 4;
    if (c == 0x9 && e.d2) what = "note on ";
    else if (c == 0x8 || (c == 0x9 && !e.d2)) what = "note off";
    else if (c == 0xB && e.d1 == 64) what = e.d2 >= 64 ? "pedal DN" : "pedal UP";
    else if (c == 0xB && e.d1 == 123) what = "all notes off";
    else if (c == 0xB && e.d1 == 120) what = "all sound off";
    else if (c == 0xC) what = "program change";
    else if (e.st == EV_HOST_RESET) what = "HOST: plugin reset (prepareToPlay)";
    else if (e.st == EV_HOST_PROGRAM) what = "HOST: switch patch";
    else if (e.st == EV_HOST_TUNE) what = "HOST: master tune";
    printf("  t=%8.4f  %02X %02X %02X  %s\n", e.t, e.st, e.d1, e.d2, what);
  }
}

// ---------------------------------------------------------------------------
// Emulator wrapper mimicking the JUCE processor

struct Sim {
  Mcu *mcu;
  const Roms &roms;
  int srcRate = 20000;  // emulator sample rate of the current patch
  int patch = 0;
  int16_t masterTune = 0;
  bool exact = false;
  bool pluginFixed = false;  // --plugin: mirror the fixed processBlock timing
  double samplesError = 0;
  int hostBlock = 512;
  int hostRate = 48000;
  uint64_t samples = 0;    // emulated samples produced
  double hostPos = 0;      // host samples consumed (fractional source frames)
  std::vector<float> out;  // recorded output (source rate)
  bool record = false;

  explicit Sim(const Roms &r, int startPatch = 0) : roms(r) {
    mcu = new Mcu(r.ic5.data(), r.ic6.data(), r.ic7.data(), r.prog.data(),
                  r.ic18.data());
#ifndef ORIG_CORE  // -DORIG_CORE: build against the unfixed upstream core
    mcu->cycle_accurate = g_cycles;
    mcu->loadFirmware(r.progMk80.data(), 0x4000);
#endif
    pluginReset();  // constructor
    pluginReset();  // prepareToPlay
    if (startPatch) setProgram(startPatch);
  }
  ~Sim() { delete mcu; }

  // as RdPiano_juceAudioProcessor::tuneBytes: 438..446 Hz in 0.1 Hz steps
  void tuneBytes(u8 &msb, u8 &lsb) const {
    double t = std::max(-1.0, std::min(1.0, masterTune / 32767.0));
    double hz = 442.0 + std::round(t * 40.0) / 10.0;
    int n = (int)std::lround(4096.0 * std::log2(hz / 442.0));
    msb = (u8)((n >> 7) & 0x7f);
    lsb = (u8)(n & 0x7f);
  }

  // RdPiano_juceAudioProcessor::mcuReset (constructor and prepareToPlay)
  bool mk80fw() const {
#ifndef ORIG_CORE
    return mcu->isMk80Firmware();
#else
    return false;
#endif
  }
  void pluginReset() {
    u8 msb, lsb;
    tuneBytes(msb, lsb);
#ifndef ORIG_CORE
    mcu->selectFirmware(usesMk80(patch));
#endif
    mcu->reset();
    const u8 sel = mk80fw() ? selectByte(patch) : 0x30;
    mcu->commands_queue.push(sel);
    mcu->commands_queue.push(0xE0);
    mcu->commands_queue.push(msb);
    mcu->commands_queue.push(lsb);
    for (int i = 0; i < 1024; i++) mcu->generate_next_sample();
    mcu->commands_queue.push(sel ^ 1);
    mcu->commands_queue.push(sel);
    if (mk80fw())  // the plugin's MK-80 tone defaults
      for (u8 b : {0x92, 0x00, 0x08, 0x93, 0x00, 0x00, 0x94, 0x00, 0x00})
        mcu->commands_queue.push(b);
  }

  // RdPiano_juceAudioProcessor::setCurrentProgram
  void setProgram(int index) {
    index &= 15;
    const RomSet &rs = roms.sets[kPatchRomSet[index]];
#ifndef ORIG_CORE
    // the other firmware: boot it, keeping the key state for the replay
    const bool reboot = usesMk80(index) != mcu->isMk80Firmware();
    if (reboot) {
      mcu->prepareReplay();
      mcu->selectFirmware(usesMk80(index));
      mcu->resetCpu();
    }
#endif
    mcu->loadSounds(rs.ic5.data(), rs.ic6.data(), rs.ic7.data(),
                    rs.ic18.data(), kPatchOffset[index]);
#ifndef ORIG_CORE
    if (usesMk80(index)) mcu->useSounds(nullptr, roms.mk80Params.data());
#endif
    patch = index;
    const u8 sel = mk80fw() ? selectByte(index) : 0x30;
    mcu->commands_queue.push(sel ^ 1);
    mcu->commands_queue.push(sel);
    srcRate = kPatchRate[index];
#ifndef ORIG_CORE
    if (reboot) {  // tune and tone settings, then replay the keys
      u8 msb, lsb;
      tuneBytes(msb, lsb);
      for (int i = 0; i < 100; i++) mcu->generate_next_sample();
      for (u8 b : {sel, (u8)0xE0, msb, lsb}) mcu->commands_queue.push(b);
      for (int i = 0; i < 100; i++) mcu->generate_next_sample();
      mcu->commands_queue.push(sel);
      if (mk80fw())
        for (u8 b : {0x92, 0x00, 0x08, 0x93, 0x00, 0x00, 0x94, 0x00, 0x00})
          mcu->commands_queue.push(b);
      for (int i = 0; i < 20000 && mcu->commandsPending(); i++) mcu->generate_next_sample();
      mcu->replayKeys();
    }
#endif
  }

  // RdPiano_juceAudioProcessor::setMasterTune (runs the MCU on the caller's
  // thread, between audio blocks)
  void setMasterTune(int16_t tune) {
    masterTune = tune;
    u8 msb, lsb;
    tuneBytes(msb, lsb);
    const u8 sel = mk80fw() ? selectByte(patch) : 0x30;
    mcu->commands_queue.push(sel);
    for (int i = 0; i < 100; i++) mcu->generate_next_sample();
    mcu->commands_queue.push(0xE0);
    mcu->commands_queue.push(msb);
    mcu->commands_queue.push(lsb);
    for (int i = 0; i < 100; i++) mcu->generate_next_sample();
    mcu->commands_queue.push(sel);
  }

  // --dedupe-pedal: pass only sustain-pedal state changes to the MCU
  bool dedupePedal = false;
  int lastPedal = -1;
  void deliver(const Ev &e) {
    if (dedupePedal && (e.st >> 4) == 0xB && e.d1 == 64) {
      int st = e.d2 >= 64;
      if (st == lastPedal) return;
      lastPedal = st;
    }
    if (e.st == EV_HOST_RESET) pluginReset();
    else if (e.st == EV_HOST_PROGRAM) setProgram(e.d1);
    else if (e.st == EV_HOST_TUNE) setMasterTune((int16_t)((e.d1 - 64) * 512));
    else {
      if (timingLog && (e.st >> 4) == 9 && e.d2)
        fprintf(timingLog, "noteon %.7f\n", simT);
      mcu->sendMidiCmd(e.st, e.d1, e.d2);
    }
  }

  // --trace-voice V: instruction-level trace of one voice (envelope register
  // changes, sound-chip IRQs taken for it, "stop voice" path, voice-steal wait)
  int traceVoice = -1;
  double traceFrom = 0;
  struct PartSnap { u8 dest, speed; };
  PartSnap snap[10] = {};
  u16 ptrSnap[10] = {};

  void traceCheck(u16 pc) {
    auto &sc = mcu->sound_chip;
    int v = traceVoice;
    double t = simT;
    if (t < traceFrom) {
      for (int p = 0; p < 10; p++)
        snap[p] = {sc.part_state(v, p).env_dest, sc.part_state(v, p).env_speed};
      return;
    }
    u16 now = (u16)mcu->m_pc.d;
    if (now == 0xED1A && (sc.m_irq_id >> 4) == v)
      printf("    t=%.5f IRQ taken  voice %d part %d  (env lvl %u dst %u spd %02X)\n",
             t, v, sc.m_irq_id & 15,
             sc.part_state(v, sc.m_irq_id & 15).env_value >> 20,
             sc.part_state(v, sc.m_irq_id & 15).env_dest,
             sc.part_state(v, sc.m_irq_id & 15).env_speed);
    if (now == 0xED00 && (mcu->ram[0xD0] >> 4) == v)
      printf("    t=%.5f IRQ -> STOP-VOICE path, part %d, cnt70 %d\n", t,
             mcu->ram[0xD0] & 15, mcu->ram[0x70 + v]);
    if (now == 0xECAB && mcu->ram[0x91] == v)
      printf("    t=%.5f note-on steals busy voice %d (cnt70 %d): ZECAB wait\n",
             t, v, mcu->ram[0x70 + v]);
    if (now == 0xECE2 && mcu->ram[0x91] == v)
      printf("    t=%.5f   ZECAB first wait TIMED OUT (cnt70 %d)\n", t,
             mcu->ram[0x70 + v]);
    if (now == 0xECFE && mcu->ram[0x91] == v)
      printf("    t=%.5f   ZECAB done (cnt70 %d)\n", t, mcu->ram[0x70 + v]);
    for (int p = 0; p < 10; p++) {
      // firmware envelope-program pointer for this part: RAM $200+v*$3C+p*6+2
      int pa = 0x200 + v * 0x3C + p * 6 + 2;
      u16 ptr = (u16)(mcu->ram[pa] << 8 | mcu->ram[pa + 1]);
      if (ptr != ptrSnap[p]) {
        printf("    t=%.5f pc=%04X part %d env-program ptr %04X->%04X  I=%d\n",
               t, pc, p, ptrSnap[p], ptr, (mcu->m_cc >> 4) & 1);
        ptrSnap[p] = ptr;
      }
    }
    for (int p = 0; p < 10; p++) {
      auto pt = sc.part_state(v, p);
      if (pt.env_dest != snap[p].dest || pt.env_speed != snap[p].speed) {
        printf("    t=%.5f pc=%04X part %d env dst %3u->%3u spd %02X->%02X  "
               "(lvl %u) cnt70=%d flg=%02X key=%d\n",
               t, pc, p, snap[p].dest, pt.env_dest, snap[p].speed,
               pt.env_speed, pt.env_value >> 20, mcu->ram[0x70 + v],
               mcu->ram[0x50 + v], mcu->ram[0x30 + v]);
        snap[p] = {pt.env_dest, pt.env_speed};
      }
    }
  }

  // Count MIDI-command (timer input-capture) interrupts that start while a
  // previous command handler is still running (hdlr_TMR_IC at $E121, which
  // always leaves through the RTI at $E156).
  FILE *rawDump = nullptr;  // --dump-raw F: emulator output as int32 samples
  FILE *timingLog = nullptr;  // --timing-log F: MIDI delivery / firmware events
  int cmdDepth = 0;
  int64_t peakAbs = 0;
  uint64_t over24 = 0, overInt32 = 0;
  int steals = 0, needlessSteals = 0;
  uint64_t nestedCmds = 0;
  double firstNestT = -1;

  // --scope T0 T1: print every voice's level, key and flags every 10 ms
  double scopeFrom = -1, scopeTo = -1, nextScope = 0;
  void scopeLine() {
    if (simT < scopeFrom || simT > scopeTo || simT < nextScope) return;
    nextScope = simT + 0.01;
    printf("  %7.3f", simT);
    for (int v = 0; v < 16; v++) {
      int lv = 0;
      for (int q = 0; q < 10; q++)
        lv = std::max<int>(lv, (int)(mcu->sound_chip.part_state(v, q).env_value >> 20));
      if (lv) printf(" %3d:%3d/%02X", mcu->ram[0x30 + v], lv, mcu->ram[0x50 + v]);
      else printf("     .     ");
    }
    printf("\n");
  }

  void step() {
    // identical to Mcu::generate_next_sample(srcRate == 32000), instrumented
    s32 s = mcu->sound_chip.update();
    // mirrors Mcu::run_sample_period (both timing modes), one instruction at
    // a time so it can be observed
    int ipf = srcRate == 32000 ? 62 : 100;
#ifdef ORIG_CORE
    const bool cycleMode = false;
#else
    const bool cycleMode = mcu->cycle_accurate;
    if (cycleMode) {
      int budget = 100;
      if (srcRate == 32000) {
        budget = mcu->m_half_cycle ? 63 : 62;
        mcu->m_half_cycle = !mcu->m_half_cycle;
      }
      mcu->m_icount += budget;
      ipf = 1 << 30;
    }
#endif
    for (int c = 0; c < ipf; c++) {
      if (cycleMode && mcu->m_icount <= 0) break;
      u16 pc = (u16)mcu->m_pc.d;
      mcu->execute_run();
      // instruction just executed (the hooks below are RD-200 firmware
      // addresses: off on the MK-80 firmware)
      u16 ppc = mk80fw() ? 0 : (u16)mcu->m_ppc.d;
      if (timingLog && ppc == 0xE957)  // first attack envelope write of a note-on
        fprintf(timingLog, "attack %.7f\n", simT);
      if (ppc == 0xE121 && timingLog)  // command interrupt taken
        fprintf(timingLog, "cmdirq %.7f\n", simT);
      if (ppc == 0xECAB) {
        // voice-steal routine entered: was another voice completely idle?
        // count it only when the chosen voice is audible and another voice
        // is silent (what a listener hears as a needless cut-off)
        auto audible = [&](int v) {
          for (int q = 0; q < 10; q++)
            if (mcu->sound_chip.part_state(v, q).env_value >> 20) return true;
          return false;
        };
        int chosen = mcu->ram[0x91] & 15;
        if (audible(chosen)) {
          steals++;
          // only the voices this patch uses (RAM $93: 10 or 16)
          int nv = std::min<int>(16, mcu->ram[0x93] ? mcu->ram[0x93] : 16);
          for (int v = 0; v < nv; v++)
            if (v != chosen && !audible(v)) { needlessSteals++; break; }
        }
      }
      if (ppc == 0xE121) {
        if (cmdDepth > 0) {
          nestedCmds++;
          if (firstNestT < 0) firstNestT = simT;
          if (traceVoice >= 0)
            printf("    t=%.5f !! MIDI command interrupt NESTED inside a "
                   "running command handler\n", simT);
        }
        cmdDepth++;
      } else if (ppc == 0xE156 && cmdDepth > 0) {
        cmdDepth--;
      }
      if (traceVoice >= 0) traceCheck(pc);
    }
    if (!cycleMode) mcu->m_icount = 0;
    if (rawDump) fwrite(&s, sizeof s, 1, rawDump);
    samples++;
    simT += 1.0 / srcRate;
    {
      // headroom statistics against the plugin's chorus (SpaceD): its input
      // is sample << 5 in a 24-bit DSP, and its first multiply is int32 * 127
      int64_t a = s < 0 ? -(int64_t)s : s;
      if (a > peakAbs) peakAbs = a;
      if ((a << 5) > 0x7fffff) over24++;
      if ((a << 5) * 127 > 0x7fffffffLL) overInt32++;
    }
    if (scopeTo > 0) scopeLine();
    if (record) out.push_back((float)s);
  }

  // Run the given events (sorted by time) and then `tail` more seconds.
  // Time is accumulated per emulated sample so it stays right when a patch
  // switch changes the emulator sample rate.
  double simT = 0;
  void run(const std::vector<Ev> &evs, double tail) {
    size_t ei = 0;
    double t0 = simT;
    double endT = (evs.empty() ? 0 : evs.back().t) + tail;
    auto traceEv = [&](const Ev &e) {
      if (traceVoice >= 0 && e.t >= traceFrom)
        printf("  t=%.5f MIDI %02X %02X %02X\n", simT, e.st, e.d1, e.d2);
    };
    if (exact) {
      while (simT - t0 < endT || ei < evs.size()) {
        while (ei < evs.size() && evs[ei].t <= simT - t0) {
          traceEv(evs[ei]);
          deliver(evs[ei++]);
        }
        step();
      }
      return;
    }
    if (pluginFixed) {
      // Mirrors the fixed RdPiano_juceAudioProcessor::processBlock: frames
      // per block with its drift correction, events at their block position
      // scaled to emulator samples, unrenderable blocks still deliver MIDI.
      int64_t hostPos = (int64_t)llround(t0 * hostRate);
      auto hostSample = [&](const Ev &e) {
        return (int64_t)llround(e.t * hostRate) + (int64_t)llround(t0 * hostRate);
      };
      while (simT - t0 < endT || ei < evs.size()) {
        int64_t B = hostBlock;
        double f = (double)B / hostRate * srcRate;
        unsigned r = (unsigned)ceil(f);
        double ce = r - f;
        int64_t limit = B / 4;
        if (samplesError > limit && r > limit) { r -= (unsigned)limit; ce -= limit; }
        else if (-samplesError > limit) { r += (unsigned)limit; ce += limit; }
        if (r < 2) {
          while (ei < evs.size() && hostSample(evs[ei]) < hostPos + B) {
            traceEv(evs[ei]);
            deliver(evs[ei++]);
          }
          samplesError -= f;
          hostPos += B;
          continue;
        }
        double srcPerDest = (double)srcRate / hostRate;
        for (unsigned i = 0; i < r; i++) {
          while (ei < evs.size() && hostSample(evs[ei]) < hostPos + B &&
                 std::max<int64_t>(0, hostSample(evs[ei]) - hostPos) * srcPerDest <= i) {
            traceEv(evs[ei]);
            deliver(evs[ei++]);
          }
          step();
        }
        while (ei < evs.size() && hostSample(evs[ei]) < hostPos + B) {
          traceEv(evs[ei]);
          deliver(evs[ei++]);
        }
        samplesError += ce;
        hostPos += B;
      }
      return;
    }
    // Block mode (original plugin behaviour): host block k spans
    // [k*B, (k+1)*B) host samples; all its events reach the MCU at its start.
    uint64_t block = 0;
    double frac = 0;
    while (simT - t0 < endT || ei < evs.size()) {
      double blkEnd = (double)(block + 1) * hostBlock / hostRate;
      while (ei < evs.size() && evs[ei].t < blkEnd) {
        traceEv(evs[ei]);
        deliver(evs[ei++]);
      }
      frac += (double)hostBlock * srcRate / hostRate;
      int n = (int)frac;
      frac -= n;
      for (int i = 0; i < n; i++) step();
      block++;
    }
  }

  // Per-voice envelope level (max of the parts' current env, 0..255).
  int voiceLevel(int v) const {
    int lv = 0;
    for (int p = 0; p < 10; p++) {
      auto part = mcu->sound_chip.part_state(v, p);
      int e = (int)(part.env_value >> 20);
      if (e > lv) lv = e;
    }
    return lv;
  }
  // Every sounding part is moving down towards 0 (a release tail that will
  // end by itself, e.g. the long vibraphone release), as opposed to a part
  // that holds its level or heads for a non-zero target.
  bool voiceFading(int v) const {
    for (int p = 0; p < 10; p++) {
      auto part = mcu->sound_chip.part_state(v, p);
      if ((part.env_value >> 20) == 0) continue;
      bool moving = (part.env_speed & 0x7f) != 0;
      bool down = (part.env_speed & 0x80) != 0;
      if (part.env_dest != 0 || !moving || !down) return false;
    }
    return true;
  }
  int voiceDest(int v) const {
    int lv = 0;
    for (int p = 0; p < 10; p++)
      lv = std::max<int>(lv, mcu->sound_chip.part_state(v, p).env_dest);
    return lv;
  }
  u8 ram(int a) const { return mcu->ram[a]; }

  void dumpVoices(const char *title) const {
    printf("%s\n", title);
    printf("  v  lvl dst  key  flg50 cnt70 vel40 st60\n");
    for (int v = 0; v < 16; v++) {
      printf("  %2d %4d %3d  %3d   %02X    %02X    %02X   %02X\n", v,
             voiceLevel(v), voiceDest(v), ram(0x30 + v), ram(0x50 + v),
             ram(0x70 + v), ram(0x40 + v), ram(0x60 + v));
    }
  }
};

// A voice counts as "hung" if its envelope is still above this level after
// the settle time. Calibrated with the "single" scenario (see --trace).
static int g_hungLevel = 0x40;
static bool g_loudOnly = false;  // --loud-only: ignore flag-only mismatches

struct Result {
  std::vector<int> hungVoices;
  std::vector<int> hungKeys;
  std::vector<int> stuckFlagVoices;  // firmware still thinks key/pedal holds it
  uint64_t nestedCmds = 0;            // MIDI command handler re-entered
  int idleCountMismatch = 0;  // silent voices the firmware still counts active
  int steals = 0, needlessSteals = 0;  // note-ons that took a sounding voice
  int64_t peakAbs = 0;
  uint64_t over24 = 0, overInt32 = 0, totalSamples = 0;
  double firstNestT = -1;
  double rmsTail = 0;
  bool failed() const {
    return !hungVoices.empty() || (!g_loudOnly && !stuckFlagVoices.empty());
  }
};

// Firmware voice flags at RAM $50+v: bit7 = key down, bit5/bit4 = held by
// sustain pedal, bit6 = held by sostenuto. After every key and the pedal are
// released none of these may remain set.
static Result evaluate(Sim &s) {
  Result r;
  for (int v = 0; v < 16; v++) {
    if (s.voiceLevel(v) >= g_hungLevel) {
      r.hungVoices.push_back(v);
      r.hungKeys.push_back(s.mk80fw() ? s.ram(0x20 + v) + 15 : s.ram(0x30 + v));
    }
    // The flag checks read the RD-200 firmware's voice table (the MK-80
    // firmware keeps other flags there): its voices are judged by level only
    if (s.mk80fw()) continue;
    // key-down flag left set: stuck whatever the envelope does; pedal flags:
    // only if the voice is not simply finishing its release
    u8 flg = s.ram(0x50 + v);
    if (s.voiceLevel(v) > 0 &&
        ((flg & 0x80) || ((flg & 0x70) && !s.voiceFading(v))))
      r.stuckFlagVoices.push_back(v);
    if (s.voiceLevel(v) == 0 && s.ram(0x70 + v) != 0) r.idleCountMismatch++;
  }
  return r;
}

static double tailRms(Sim &s, double secs) {
  bool old = s.record;
  s.record = true;
  s.out.clear();
  s.run({}, secs);
  double acc = 0;
  for (float x : s.out) acc += (double)x * x;
  s.record = old;
  return s.out.empty() ? 0 : std::sqrt(acc / s.out.size());
}

// ---------------------------------------------------------------------------
// Scenario helpers

struct Builder {
  std::vector<Ev> evs;
  int unit = 0;
  void on(double t, int n, int v = 100, int u = -1) {
    evs.push_back({t, 0x90, (u8)n, (u8)v, u < 0 ? unit : u});
  }
  void off(double t, int n, int u = -1, bool runningStatusZeroVel = false) {
    if (runningStatusZeroVel)
      evs.push_back({t, 0x90, (u8)n, 0, u < 0 ? unit : u});
    else
      evs.push_back({t, 0x80, (u8)n, 64, u < 0 ? unit : u});
  }
  void note(double t, double dur, int n, int v = 100) {
    on(t, n, v, unit);
    off(t + dur, n, unit);
    unit++;
  }
  void pedal(double t, bool down, int u = -1) {
    evs.push_back({t, 0xB0, 64, (u8)(down ? 127 : 0), u < 0 ? unit : u});
  }
  void pedalSpan(double t0, double t1) {
    pedal(t0, true, unit);
    pedal(t1, false, unit);
    unit++;
  }
  std::vector<Ev> sorted() {
    std::stable_sort(evs.begin(), evs.end(),
                     [](const Ev &a, const Ev &b) { return a.t < b.t; });
    return evs;
  }
};

// Make sure everything is released at the end: note-offs for any held key
// and pedal up, after the last event.
static std::vector<Ev> withFinalRelease(std::vector<Ev> evs) {
  double t = evs.empty() ? 0 : evs.back().t + 0.05;
  int held[128] = {0};
  bool pedal = false;
  for (auto &e : evs) {
    u8 c = e.st >> 4;
    if (c == 0x9 && e.d2) held[e.d1 & 0x7f]++;
    else if ((c == 0x8 || (c == 0x9 && !e.d2)) && held[e.d1 & 0x7f])
      held[e.d1 & 0x7f]--;
    else if (c == 0xB && e.d1 == 64) pedal = e.d2 >= 64;
    else if (c == 0xB && (e.d1 == 123 || e.d1 == 120))
      std::fill(held, held + 128, 0);
    if (c == 0xB && (e.d1 == 120 || e.d1 == 121)) pedal = false;
  }
  for (int n = 0; n < 128; n++)
    for (int k = 0; k < held[n]; k++) evs.push_back({t, 0x80, (u8)n, 0, -1});
  if (pedal) evs.push_back({t, 0xB0, 64, 0, -1});
  return evs;
}

// ---------------------------------------------------------------------------
// Scenarios

typedef std::function<std::vector<Ev>(std::mt19937 &)> ScenarioFn;
struct Scenario {
  const char *name;
  const char *desc;
  ScenarioFn fn;
};

static std::vector<Scenario> scenarios() {
  std::vector<Scenario> s;
  s.push_back({"single", "one note, 1 s, released (calibration)",
               [](std::mt19937 &) {
                 Builder b;
                 b.note(0.1, 1.0, 60);
                 return b.sorted();
               }});
  s.push_back({"pedal", "note under sustain pedal, key up then pedal up",
               [](std::mt19937 &) {
                 Builder b;
                 b.pedalSpan(0.05, 1.5);
                 b.note(0.1, 0.5, 60);
                 return b.sorted();
               }});
  s.push_back({"chord16", "16-note chord, held 1 s",
               [](std::mt19937 &) {
                 Builder b;
                 for (int i = 0; i < 16; i++) b.note(0.1, 1.0, 40 + i * 3);
                 return b.sorted();
               }});
  s.push_back({"chord24", "24-note chord (voice stealing), held 1 s",
               [](std::mt19937 &) {
                 Builder b;
                 for (int i = 0; i < 24; i++) b.note(0.1, 1.0, 30 + i * 3);
                 return b.sorted();
               }});
  s.push_back({"gliss", "fast glissando up and down, 15 ms per key",
               [](std::mt19937 &) {
                 Builder b;
                 double t = 0.1;
                 for (int n = 36; n <= 96; n++, t += 0.015) b.note(t, 0.03, n);
                 for (int n = 96; n >= 36; n--, t += 0.015) b.note(t, 0.03, n);
                 return b.sorted();
               }});
  s.push_back({"glisspedal", "fast glissando with sustain pedal held",
               [](std::mt19937 &) {
                 Builder b;
                 double t = 0.1;
                 b.pedalSpan(0.05, 2.5);
                 for (int n = 36; n <= 96; n++, t += 0.015) b.note(t, 0.03, n);
                 for (int n = 96; n >= 36; n--, t += 0.015) b.note(t, 0.03, n);
                 return b.sorted();
               }});
  s.push_back({"repeat", "same key hammered 30x, 40 ms apart, overlapping",
               [](std::mt19937 &) {
                 Builder b;
                 for (int i = 0; i < 30; i++) b.note(0.1 + i * 0.04, 0.035, 60);
                 return b.sorted();
               }});
  s.push_back({"trill", "two-key trill, 20 ms per note, legato overlap",
               [](std::mt19937 &) {
                 Builder b;
                 for (int i = 0; i < 80; i++)
                   b.note(0.1 + i * 0.02, 0.03, (i & 1) ? 62 : 60);
                 return b.sorted();
               }});
  s.push_back({"pedalrepedal", "chords with pedal changes (re-pedalling)",
               [](std::mt19937 &) {
                 Builder b;
                 double t = 0.1;
                 for (int c = 0; c < 8; c++) {
                   int root = 48 + (c * 5) % 12;
                   for (int k : {0, 4, 7, 12}) b.note(t, 0.4, root + k, 90);
                   b.pedalSpan(t + 0.05, t + 0.48);
                   t += 0.5;
                 }
                 return b.sorted();
               }});
  // --- Same key struck again while still down (no note-off in between). ---
  // Typical of DAW playback (overlapping clips / notes, or a host that
  // orders note-on before note-off when both fall on the same tick).
  for (int key : {50, 80}) {
    static char nm[2][32], ds[2][96];
    int i = key == 50 ? 0 : 1;
    snprintf(nm[i], sizeof nm[i], "retrig%d", key);
    snprintf(ds[i], sizeof ds[i],
             "key %d: on, on again 0.3 s later, off, off (overlap)", key);
    s.push_back({nm[i], ds[i], [key](std::mt19937 &) {
                   Builder b;
                   b.on(0.10, key, 100, 0);
                   b.on(0.40, key, 100, 1);
                   b.off(0.70, key, 0);
                   b.off(0.75, key, 1);
                   return b.sorted();
                 }});
  }
  s.push_back({"dawlegato",
               "repeated key, each note-off on the same tick as the next "
               "note-on but ordered AFTER it",
               [](std::mt19937 &) {
                 Builder b;
                 for (int i = 0; i < 8; i++) {
                   double t = 0.1 + i * 0.25;
                   b.on(t, 76, 100, i);
                   b.off(t + 0.25, 76, i);  // sorted() keeps insertion order:
                 }                          // next note-on comes first
                 b.evs.push_back({2.1, 0x80, 76, 0, 99});
                 // reorder so that at equal t the note-on precedes the off
                 std::stable_sort(b.evs.begin(), b.evs.end(),
                                  [](const Ev &a, const Ev &c) {
                                    if (a.t != c.t) return a.t < c.t;
                                    return (a.st >> 4) == 0x9 && (c.st >> 4) == 0x8;
                                  });
                 return b.evs;
               }});
  s.push_back({"dawlegato_ok",
               "same as dawlegato but note-off ordered BEFORE the note-on",
               [](std::mt19937 &) {
                 Builder b;
                 for (int i = 0; i < 8; i++) {
                   double t = 0.1 + i * 0.25;
                   b.on(t, 76, 100, i);
                   b.off(t + 0.25, 76, i);
                 }
                 std::stable_sort(b.evs.begin(), b.evs.end(),
                                  [](const Ev &a, const Ev &c) {
                                    if (a.t != c.t) return a.t < c.t;
                                    return (a.st >> 4) == 0x8 && (c.st >> 4) == 0x9;
                                  });
                 return b.evs;
               }});
  // --- More varied triggers -------------------------------------------
  auto add = [&](const char *n, const char *d, std::function<void(Builder &)> f) {
    s.push_back({n, d, [f](std::mt19937 &) {
                   Builder b;
                   f(b);
                   return b.sorted();
                 }});
  };
  auto ev = [](Builder &b, double t, u8 st, u8 d1, u8 d2) {
    b.evs.push_back({t, st, d1, d2, b.unit++});
  };
  add("midiprog_held", "notes held across a MIDI program change, then released",
      [ev](Builder &b) {
        for (int k : {48, 60, 64, 67}) b.note(0.1, 1.0, k, 100);
        ev(b, 0.5, 0xC0, 0x02, 0);
      });
  add("midiprog_sustain", "sustained notes, MIDI program change, pedal up",
      [ev](Builder &b) {
        b.pedalSpan(0.05, 1.5);
        for (int k : {48, 60, 64, 67}) b.note(0.1, 0.3, k, 100);
        ev(b, 0.8, 0xC0, 0x01, 0);
      });
  add("hostpatch_held", "host switches patch (to 32 kHz Harpsichord) mid-note",
      [ev](Builder &b) {
        for (int k : {48, 60, 64}) b.note(0.1, 1.0, k, 100);
        ev(b, 0.5, EV_HOST_PROGRAM, 3, 0);
      });
  add("hostpatch_mk80", "host switches to MK-80 Classic mid-note, then back",
      [ev](Builder &b) {
        for (int k : {48, 60, 64}) b.note(0.1, 1.0, k, 100);
        ev(b, 0.4, EV_HOST_PROGRAM, 8, 0);
        b.note(0.6, 0.5, 72, 90);
        ev(b, 0.9, EV_HOST_PROGRAM, 0, 0);
      });
  add("hostreset_held", "plugin reset (prepareToPlay) while notes sound",
      [ev](Builder &b) {
        for (int k : {48, 60, 64}) b.note(0.1, 1.0, k, 100);
        ev(b, 0.5, EV_HOST_RESET, 0, 0);
      });
  add("hostreset_sustain", "plugin reset while notes are held by the pedal",
      [ev](Builder &b) {
        b.pedalSpan(0.05, 1.5);
        for (int k : {48, 60, 64}) b.note(0.1, 0.3, k, 100);
        ev(b, 0.8, EV_HOST_RESET, 0, 0);
      });
  add("tune_held", "master tune changed while notes sound",
      [ev](Builder &b) {
        for (int k : {48, 60, 64}) b.note(0.1, 1.0, k, 100);
        ev(b, 0.5, EV_HOST_TUNE, 80, 0);
      });
  add("allnotesoff", "notes held, then All Notes Off (CC123) instead of note-offs",
      [ev](Builder &b) {
        for (int k : {48, 60, 64, 67}) b.on(0.1, k, 100);
        ev(b, 0.8, 0xB0, 123, 0);
      });
  add("allsoundoff_pedal", "pedal down + notes held, then All Sound Off (CC120)",
      [ev](Builder &b) {
        ev(b, 0.05, 0xB0, 64, 127);
        for (int k : {48, 60, 64, 67}) b.on(0.1, k, 100);
        ev(b, 0.8, 0xB0, 120, 0);
      });
  add("sostenuto", "sostenuto catches a chord, other notes played over it, pedal up",
      [ev](Builder &b) {
        for (int k : {36, 43, 48}) b.note(0.1, 0.5, k, 90);
        ev(b, 0.3, 0xB0, 66, 127);
        for (int i = 0; i < 12; i++) b.note(0.7 + i * 0.08, 0.06, 60 + i, 80);
        ev(b, 0.75, 0xB0, 64, 127);  // sustain over part of it
        ev(b, 1.2, 0xB0, 64, 0);
        ev(b, 1.8, 0xB0, 66, 0);
      });
  add("sostenuto_soft", "sostenuto + soft pedal, continuous controllers, CC121 reset",
      [ev](Builder &b) {
        b.note(0.1, 0.4, 50, 100);
        for (int i = 0; i <= 20; i++) ev(b, 0.2 + i * 0.01, 0xB0, 66, (u8)(i * 6));
        for (int i = 0; i <= 20; i++) ev(b, 0.2 + i * 0.01, 0xB0, 67, (u8)(i * 6));
        for (int i = 0; i < 8; i++) b.note(0.6 + i * 0.05, 0.04, 62 + i, 70);
        ev(b, 1.2, 0xB0, 121, 0);
      });
  add("halfpedal", "chords under a continuous pedal sweeping 0..127..0",
      [ev](Builder &b) {
        for (int c = 0; c < 6; c++)
          for (int k : {0, 4, 7}) b.note(0.1 + c * 0.3, 0.2, 55 + c + k, 90);
        for (int i = 0; i <= 64; i++)
          ev(b, 0.05 + i * 0.03, 0xB0, 64, (u8)(i < 32 ? i * 4 : (64 - i) * 4));
      });
  add("outofrange", "keys outside the 88-key range (0..20, 109..127)",
      [](Builder &b) {
        double t = 0.1;
        for (int k = 0; k <= 20; k++, t += 0.03) b.note(t, 0.2, k, 100);
        for (int k = 109; k <= 127; k++, t += 0.03) b.note(t, 0.2, k, 100);
      });
  add("multichannel", "same key on channels 1 and 2, overlapping",
      [ev](Builder &b) {
        ev(b, 0.10, 0x90, 60, 100);
        ev(b, 0.30, 0x91, 60, 100);
        ev(b, 0.60, 0x80, 60, 0);
        ev(b, 0.90, 0x81, 60, 0);
      });
  add("burst64", "64 note-ons on the same tick, 64 note-offs on the same tick",
      [](Builder &b) {
        for (int k = 30; k < 94; k++) b.note(0.1, 0.8, k, 100);
      });
  add("vel0off", "note-offs sent as note-on velocity 0 (running-status style)",
      [ev](Builder &b) {
        for (int i = 0; i < 20; i++) {
          ev(b, 0.1 + i * 0.05, 0x90, (u8)(50 + i), 100);
          ev(b, 0.2 + i * 0.05, 0x90, (u8)(50 + i), 0);
        }
      });
  return s;
}

// Random "pianist": overlapping notes, random velocities, pedal changes.
struct FuzzOpts {
  double pedalProb = 0.5;
  bool dense = false;
  double length = 6.0;
  bool physical = true;  // no re-press of a key that is still down
  int lo = 21, hi = 108;  // 88-key range
  // --wild: all 128 keys, all 16 channels, note-off as note-on vel 0,
  //   sostenuto and soft pedal,
  // overlapping same-key notes, continuous (half-)pedal sweeps, all-notes-off
  // / all-sound-off, MIDI program changes, ignored controllers/pitch bend.
  bool wild = false;
  // --host-events: plugin reset (prepareToPlay), patch switches and master
  // tune changes in the middle of the performance.
  bool hostEvents = false;
};

static std::vector<Ev> randomPlaying(std::mt19937 &rng, const FuzzOpts &o) {
  Builder b;
  std::uniform_real_distribution<double> U(0, 1);
  double t = 0.05;
  double gapMax = o.dense ? 0.03 : 0.15;
  double durMax = o.dense ? 0.4 : 1.2;
  bool pedalDown = false;
  double keyFree[128] = {0};
  double pedalT = 0;
  int pedalUnit = -1;
  while (t < o.length) {
    // pedal changes
    if (U(rng) < o.pedalProb * 0.08) {
      if (!pedalDown) {
        pedalUnit = b.unit++;
        b.pedal(t, true, pedalUnit);
        pedalDown = true;
        pedalT = t;
      } else if (t - pedalT > 0.05) {
        b.pedal(t, false, pedalUnit);
        pedalDown = false;
      }
    }
    if (o.wild) {
      double r = U(rng);
      if (r < 0.01) {  // all notes off / all sound off (DAW stop, panic)
        b.evs.push_back({t, (u8)(0xB0 | (int)(U(rng) * 16)),
                         (u8)(U(rng) < 0.5 ? 123 : 120), 0, b.unit++});
      } else if (r < 0.02) {  // MIDI program change
        b.evs.push_back({t, 0xC0, (u8)(U(rng) * 8), 0, b.unit++});
      } else if (r < 0.06) {  // controllers / bend / aftertouch (ignored)
        static const u8 st[] = {0xB0, 0xE0, 0xD0, 0xA0};
        b.evs.push_back({t, st[(int)(U(rng) * 4)], (u8)(U(rng) * 120),
                         (u8)(U(rng) * 128), b.unit++});
      } else if (r < 0.09) {  // continuous pedal sweep (half-pedalling)
        int u = b.unit++;
        int from = (int)(U(rng) * 128), to = (int)(U(rng) * 128);
        int steps = 3 + (int)(U(rng) * 20);
        for (int k = 0; k <= steps; k++)
          b.evs.push_back({t + k * 0.004, 0xB0, 64,
                           (u8)(from + (to - from) * k / steps), u});
      } else if (r < 0.11) {  // sostenuto (CC66) or soft pedal (CC67)
        b.evs.push_back({t, 0xB0, (u8)(U(rng) < 0.5 ? 66 : 67),
                         (u8)(U(rng) < 0.5 ? 0 : 127), b.unit++});
      }
    }
    if (o.hostEvents && U(rng) < 0.01) {
      double r = U(rng);
      u8 st = r < 0.34 ? EV_HOST_RESET : r < 0.67 ? EV_HOST_PROGRAM : EV_HOST_TUNE;
      b.evs.push_back({t, st, (u8)(U(rng) * (st == EV_HOST_PROGRAM ? 16 : 128)),
                       0, b.unit++});
    }
    int chord = U(rng) < 0.2 ? 1 + (int)(U(rng) * 5) : 1;
    if (o.wild && U(rng) < 0.02) chord = 10 + (int)(U(rng) * 30);  // smash
    for (int c = 0; c < chord; c++) {
      int n = o.lo + (int)(U(rng) * (o.hi - o.lo + 1));
      int v = 1 + (int)(U(rng) * 126);
      double d = 0.005 + U(rng) * durMax;
      double on = t + U(rng) * 0.01;
      // A physical key cannot be pressed again before it was released.
      bool overlapOk = !o.physical || (o.wild && U(rng) < 0.15);
      if (!overlapOk && on < keyFree[n]) continue;
      keyFree[n] = std::max(keyFree[n], on + d + 0.002);
      if (o.wild) {
        u8 ch = (u8)(U(rng) < 0.7 ? 0 : (int)(U(rng) * 16));
        bool vel0Off = U(rng) < 0.3;
        b.evs.push_back({on, (u8)(0x90 | ch), (u8)n, (u8)v, b.unit});
        b.evs.push_back({on + d, (u8)((vel0Off ? 0x90 : 0x80) | ch), (u8)n,
                         (u8)(vel0Off ? 0 : (int)(U(rng) * 128)), b.unit});
        b.unit++;
      } else {
        b.note(on, d, n, v);
      }
    }
    t += U(rng) * gapMax;
  }
  if (pedalDown) b.pedal(t + durMax, false, pedalUnit);
  if (o.wild) {  // lift the sostenuto and soft pedals at the end, too
    b.evs.push_back({t + durMax, 0xB0, 66, 0, b.unit++});
    b.evs.push_back({t + durMax, 0xB0, 67, 0, b.unit++});
  }
  return b.sorted();
}

// ---------------------------------------------------------------------------
// Minimal Standard MIDI File reader (all tracks merged, tempo map honoured)

static std::vector<Ev> readMidiFile(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "cannot open %s\n", path);
    exit(2);
  }
  std::vector<u8> d;
  int c;
  while ((c = fgetc(f)) != EOF) d.push_back((u8)c);
  fclose(f);
  size_t p = 0;
  auto rd32 = [&](size_t q) {
    return (u32)d[q] << 24 | (u32)d[q + 1] << 16 | (u32)d[q + 2] << 8 | d[q + 3];
  };
  auto rd16 = [&](size_t q) { return (u32)d[q] << 8 | d[q + 1]; };
  if (d.size() < 14 || memcmp(d.data(), "MThd", 4)) {
    fprintf(stderr, "not a MIDI file\n");
    exit(2);
  }
  int ntrk = rd16(10), div = rd16(12);
  p = 8 + rd32(4);
  struct Raw {
    uint64_t tick;
    int order;
    u8 st, d1, d2;
    bool tempo;
    u32 uspq;
  };
  std::vector<Raw> raws;
  int order = 0;
  for (int tr = 0; tr < ntrk && p + 8 <= d.size(); tr++) {
    u32 len = rd32(p + 4);
    size_t q = p + 8, end = q + len;
    p = end;
    uint64_t tick = 0;
    u8 run = 0;
    while (q < end) {
      u32 dt = 0;
      do { dt = (dt << 7) | (d[q] & 0x7f); } while (d[q++] & 0x80);
      tick += dt;
      u8 st = d[q];
      if (st & 0x80) q++; else st = run;
      if (st == 0xFF) {
        u8 type = d[q++];
        u32 l = 0;
        do { l = (l << 7) | (d[q] & 0x7f); } while (d[q++] & 0x80);
        if (type == 0x51 && l == 3)
          raws.push_back({tick, order++, 0, 0, 0, true,
                          (u32)d[q] << 16 | (u32)d[q + 1] << 8 | d[q + 2]});
        q += l;
        continue;
      }
      if (st == 0xF0 || st == 0xF7) {
        u32 l = 0;
        do { l = (l << 7) | (d[q] & 0x7f); } while (d[q++] & 0x80);
        q += l;
        continue;
      }
      run = st;
      u8 hi = st >> 4;
      u8 a = d[q++], bb = 0;
      if (hi != 0xC && hi != 0xD) bb = d[q++];
      raws.push_back({tick, order++, st, a, bb, false, 0});
    }
  }
  std::stable_sort(raws.begin(), raws.end(), [](const Raw &a, const Raw &b) {
    return a.tick < b.tick;
  });
  std::vector<Ev> evs;
  double uspq = 500000, t = 0;
  uint64_t last = 0;
  for (auto &r : raws) {
    t += (double)(r.tick - last) * uspq / 1e6 / div;
    last = r.tick;
    if (r.tempo) {
      uspq = r.uspq;
      continue;
    }
    evs.push_back({t, r.st, r.d1, r.d2, -1});
  }
  return evs;
}

// Write events as a format-0 SMF (960 ticks/s: 480 PPQ at 120 BPM). Events
// keep their order, so same-tick orderings (e.g. note-on before note-off) are
// preserved for hosts that respect file order.
static void writeMidiFile(const char *path, const std::vector<Ev> &evs) {
  std::vector<u8> trk;
  auto vlq = [&](u32 v) {
    u8 buf[5];
    int n = 0;
    buf[n++] = v & 0x7f;
    while (v >>= 7) buf[n++] = 0x80 | (v & 0x7f);
    while (n) trk.push_back(buf[--n]);
  };
  // tempo 120 BPM
  vlq(0);
  trk.insert(trk.end(), {0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20});
  u32 last = 0;
  for (auto &e : evs) {
    if (e.st >= 0xF0) continue;  // host actions are not MIDI
    u32 tick = (u32)llround(e.t * 960.0);
    if (tick < last) tick = last;
    vlq(tick - last);
    last = tick;
    trk.push_back(e.st);
    trk.push_back(e.d1);
    // program change and channel pressure have one data byte (a second one
    // would throw the rest of the file out of step)
    if ((e.st & 0xF0) != 0xC0 && (e.st & 0xF0) != 0xD0)
      trk.push_back(e.d2);
  }
  vlq(960);
  trk.insert(trk.end(), {0xFF, 0x2F, 0x00});
  FILE *f = fopen(path, "wb");
  if (!f) {
    fprintf(stderr, "cannot write %s\n", path);
    return;
  }
  u32 len = (u32)trk.size();
  u8 hdr[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0,
              'M', 'T', 'r', 'k', (u8)(len >> 24), (u8)(len >> 16),
              (u8)(len >> 8), (u8)len};
  fwrite(hdr, 1, sizeof hdr, f);
  fwrite(trk.data(), 1, trk.size(), f);
  fclose(f);
  printf("wrote %s (%zu events)\n", path, evs.size());
}

// ---------------------------------------------------------------------------

struct Opts {
  std::string saveMid;
  bool pluginFixed = false;
  std::string dumpRaw, timingLog;
  bool dedupePedal = false;
  double scopeFrom = -1, scopeTo = -1;
  int patch = 0;
  int traceVoice = -1;
  double traceFrom = 0;
  uint32_t seed = 1;
  int runs = 200;
  int block = 512;
  int rate = 48000;
  bool exact = false;
  double settle = 3.0;
  bool trace = false;
  bool events = false;
  bool minimize = false;
  FuzzOpts fuzz;
};

static Result runCase(const Roms &roms, const Opts &o,
                      const std::vector<Ev> &evsIn, bool verbose,
                      double *rmsOut = nullptr) {
  Sim s(roms, o.patch);
  s.exact = o.exact;
  s.pluginFixed = o.pluginFixed;
  if (!o.dumpRaw.empty()) s.rawDump = fopen(o.dumpRaw.c_str(), "wb");
  if (!o.timingLog.empty()) s.timingLog = fopen(o.timingLog.c_str(), "w");
  s.dedupePedal = o.dedupePedal;
  s.hostBlock = o.block;
  s.hostRate = o.rate;
  s.traceVoice = verbose ? o.traceVoice : -1;
  s.traceFrom = o.traceFrom;
  s.scopeFrom = o.scopeFrom;
  s.scopeTo = o.scopeTo;
  std::vector<Ev> evs = withFinalRelease(evsIn);
  s.run(evs, 0.0);
  if (verbose && o.trace) {
    printf("after final release (t = %.3f s):\n", evs.back().t);
    printf("   t(s)  levels per voice 0..15\n");
    for (int k = 0; k <= (int)(o.settle * 10); k++) {
      printf("  %5.2f ", k * 0.1);
      for (int v = 0; v < 16; v++) printf(" %3d", s.voiceLevel(v));
      printf("\n");
      s.run({}, 0.1);
    }
  } else {
    s.run({}, o.settle);
  }
  if (s.rawDump) { fclose(s.rawDump); s.rawDump = nullptr; }
  if (s.timingLog) { fclose(s.timingLog); s.timingLog = nullptr; }
  Result r = evaluate(s);
  r.nestedCmds = s.nestedCmds;
  r.peakAbs = s.peakAbs;
  r.over24 = s.over24;
  r.overInt32 = s.overInt32;
  r.totalSamples = s.samples;
  r.steals = s.steals;
  r.needlessSteals = s.needlessSteals;
  r.firstNestT = s.firstNestT;
  if (verbose) s.dumpVoices("voice state after settle:");
  r.rmsTail = tailRms(s, 0.25);
  if (rmsOut) *rmsOut = r.rmsTail;
  return r;
}

static void printResult(const Result &r) {
  printf("emulator peak %lld (plugin output %.1f dBFS dry); samples past the "
         "chorus 24-bit range: %llu, past its int32 multiply: %llu, of %llu\n",
         (long long)r.peakAbs,
         r.peakAbs ? 20 * log10(r.peakAbs / 262144.0) : -999.0,
         (unsigned long long)r.over24, (unsigned long long)r.overInt32,
         (unsigned long long)r.totalSamples);
  printf("audible voice steals: %d, of which %d while another voice was silent\n",
         r.steals, r.needlessSteals);
  if (r.nestedCmds)
    printf("note: %llu nested MIDI-command interrupt(s), first at t=%.4f\n",
           (unsigned long long)r.nestedCmds, r.firstNestT);
  if (!r.failed()) {
    printf("RESULT: OK, no hung voices (tail RMS %.1f)\n", r.rmsTail);
    return;
  }
  printf("RESULT: HUNG %zu loud voice(s):", r.hungVoices.size());
  for (size_t i = 0; i < r.hungVoices.size(); i++)
    printf(" v%d(key %d)", r.hungVoices[i], r.hungKeys[i]);
  printf("; %zu voice(s) still flagged held:", r.stuckFlagVoices.size());
  for (int v : r.stuckFlagVoices) printf(" v%d", v);
  printf("  tail RMS %.1f\n", r.rmsTail);
}

// ddmin over "units" (note-on/off pairs, pedal down/up pairs).
static std::vector<Ev> minimize(const Roms &roms, const Opts &o,
                                std::vector<Ev> evs) {
  auto fails = [&](const std::vector<Ev> &e) {
    return runCase(roms, o, e, false).failed();
  };
  std::vector<int> units;
  for (auto &e : evs)
    if (std::find(units.begin(), units.end(), e.unit) == units.end())
      units.push_back(e.unit);
  auto subset = [&](const std::vector<int> &keep) {
    std::vector<Ev> r;
    for (auto &e : evs)
      if (std::find(keep.begin(), keep.end(), e.unit) != keep.end())
        r.push_back(e);
    return r;
  };
  size_t n = 2;
  while (units.size() >= 2) {
    size_t chunk = (units.size() + n - 1) / n;
    bool reduced = false;
    for (size_t i = 0; i < units.size(); i += chunk) {
      std::vector<int> comp;
      for (size_t j = 0; j < units.size(); j++)
        if (j < i || j >= i + chunk) comp.push_back(units[j]);
      if (!comp.empty() && fails(subset(comp))) {
        units = comp;
        n = std::max<size_t>(n - 1, 2);
        reduced = true;
        printf("  minimize: %zu units left\n", units.size());
        fflush(stdout);
        break;
      }
    }
    if (!reduced) {
      if (n >= units.size()) break;
      n = std::min(units.size(), n * 2);
    }
  }
  return subset(units);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    printf("usage: stuck_notes list | <scenario> | fuzz | midi FILE [opts]\n");
    return 1;
  }
  std::string cmd = argv[1];
  std::string midiPath;
  Opts o;
  int argi = 2;
  if (cmd == "midi" && argc > 2) midiPath = argv[argi++];
  for (int i = argi; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? argv[++i] : (char *)"0"; };
    if (a == "--seed") o.seed = (uint32_t)atoll(next());
    else if (a == "--runs") o.runs = atoi(next());
    else if (a == "--block") o.block = atoi(next());
    else if (a == "--rate") o.rate = atoi(next());
    else if (a == "--exact") o.exact = true;
    else if (a == "--plugin") o.pluginFixed = true;
    else if (a == "--dump-raw") o.dumpRaw = next();
    else if (a == "--timing-log") o.timingLog = next();
    else if (a == "--dedupe-pedal") o.dedupePedal = true;
    else if (a == "--scope") { o.scopeFrom = atof(next()); o.scopeTo = atof(next()); }
    else if (a == "--settle") o.settle = atof(next());
    else if (a == "--trace") o.trace = true;
    else if (a == "--events") o.events = true;
    else if (a == "--minimize") o.minimize = true;
    else if (a == "--pedal") o.fuzz.pedalProb = atof(next());
    else if (a == "--dense") o.fuzz.dense = true;
    else if (a == "--length") o.fuzz.length = atof(next());
    else if (a == "--overlap") o.fuzz.physical = false;
    else if (a == "--lo") o.fuzz.lo = atoi(next());
    else if (a == "--hi") o.fuzz.hi = atoi(next());
    else if (a == "--level") g_hungLevel = atoi(next());
    else if (a == "--roms") g_romDir = next();
    else if (a == "--save-mid") o.saveMid = next();
    else if (a == "--loud-only") g_loudOnly = true;
    else if (a == "--patch") o.patch = atoi(next()) & 15;
    else if (a == "--wild") { o.fuzz.wild = true; o.fuzz.lo = 0; o.fuzz.hi = 127; }
    else if (a == "--host-events") o.fuzz.hostEvents = true;
    else if (a == "--cycles") g_cycles = true;  // (the default)
    else if (a == "--fast-cpu") g_cycles = false;
    else if (a == "--trace-voice") o.traceVoice = atoi(next());
    else if (a == "--trace-from") o.traceFrom = atof(next());
    else {
      fprintf(stderr, "unknown option %s\n", a.c_str());
      return 1;
    }
  }

  auto scs = scenarios();
  if (cmd == "list") {
    for (auto &s : scs) printf("  %-14s %s\n", s.name, s.desc);
    return 0;
  }

  Roms roms;
  printf("mode: %s, host block %d @ %d Hz, settle %.1f s, hung level >= %d, "
         "patch %d (%s)\n",
         o.pluginFixed ? "fixed-plugin timing" : o.exact ? "exact-sample" : "plugin-block",
         o.block, o.rate, o.settle,
         g_hungLevel, o.patch, kPatchName[o.patch]);

  if (cmd == "midi") {
    auto evs = readMidiFile(midiPath.c_str());
    printf("%zu events, %.2f s\n", evs.size(), evs.empty() ? 0 : evs.back().t);
    if (o.events) printEvents(evs);
    printResult(runCase(roms, o, evs, true));
    return 0;
  }

  if (cmd == "fuzz") {
    int fails = 0, nestRuns = 0, failNest = 0, mismatchRuns = 0;
    for (int r = 0; r < o.runs; r++) {
      uint32_t seed = o.seed + r;
      std::mt19937 rng(seed);
      auto evs = randomPlaying(rng, o.fuzz);
      if (o.runs == 1 && o.events) printEvents(evs);
      if (o.runs == 1 && !o.saveMid.empty() && !o.minimize)
        writeMidiFile(o.saveMid.c_str(), withFinalRelease(evs));
      Result res = runCase(roms, o, evs, o.runs == 1);
      if (res.nestedCmds) nestRuns++;
      if (res.idleCountMismatch) mismatchRuns++;
      if (res.failed() && res.nestedCmds) failNest++;
      if (res.failed()) {
        fails++;
        printf("seed %u: ", seed);
        printResult(res);
        fflush(stdout);
        if (o.minimize) {
          auto m = minimize(roms, o, evs);
          printf("minimal repro for seed %u (%zu events):\n", seed, m.size());
          printEvents(m);
          if (!o.saveMid.empty()) writeMidiFile(o.saveMid.c_str(), withFinalRelease(m));
          Opts ov = o;
          ov.trace = true;
          printResult(runCase(roms, ov, m, true));
          return 0;
        }
      }
    }
    printf("fuzz: %d/%d runs had hung voices; %d runs had nested command "
           "interrupts (%d of the failing runs); %d runs left silent voices "
           "the firmware still counts as active\n",
           fails, o.runs, nestRuns, failNest, mismatchRuns);
    return fails ? 3 : 0;
  }

  for (auto &s : scs) {
    if (cmd != s.name && cmd != "all") continue;
    std::mt19937 rng(o.seed);
    auto evs = s.fn(rng);
    printf("== %s: %s (%zu events)\n", s.name, s.desc, evs.size());
    if (o.events) printEvents(evs);
    if (!o.saveMid.empty() && cmd != "all")
      writeMidiFile(o.saveMid.c_str(), withFinalRelease(evs));
    printResult(runCase(roms, o, evs, cmd != "all"));
    if (cmd != "all") return 0;
  }
  if (cmd != "all") {
    fprintf(stderr, "unknown scenario %s\n", cmd.c_str());
    return 1;
  }
  return 0;
}
