/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin processor.

  ==============================================================================
*/

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

const char *rd200PatchNames[] = {"MKS-20: Piano 1",   "MKS-20: Piano 2",
                                 "MKS-20: Piano 3",   "MKS-20: Harpsichord",
                                 "MKS-20: Clavi",     "MKS-20: Vibraphone",
                                 "MKS-20: E-Piano 1", "MKS-20: E-Piano 2"};

const char *mk80PatchNames[] = {"MK-80: Classic",    "MK-80: Special",
                                "MK-80: Blend",      "MK-80: Contemporary",
                                "MK-80: A. Piano 1", "MK-80: A. Piano 2",
                                "MK-80: Clavi",      "MK-80: Vibraphone"};

struct RomSet {
  const uint8_t *ic5;
  const uint8_t *ic6;
  const uint8_t *ic7;
  const uint8_t *ic18;
};

const RomSet mks20ARomSet = {(const uint8_t *)BinaryData::mks20_15179738_BIN,
                             (const uint8_t *)BinaryData::mks20_15179737_BIN,
                             (const uint8_t *)BinaryData::mks20_15179736_BIN,
                             (const uint8_t *)BinaryData::mks20_15179757_BIN};
const RomSet mks20BRomSet = {(const uint8_t *)BinaryData::mks20_15179741_BIN,
                             (const uint8_t *)BinaryData::mks20_15179740_BIN,
                             (const uint8_t *)BinaryData::mks20_15179739_BIN,
                             (const uint8_t *)BinaryData::mks20_15179757_BIN};
const RomSet mk80RomSet = {(const uint8_t *)BinaryData::MK80_IC5_bin,
                           (const uint8_t *)BinaryData::MK80_IC6_bin,
                           (const uint8_t *)BinaryData::MK80_IC7_bin,
                           (const uint8_t *)BinaryData::MK80_IC18_bin};

const RomSet *patchToRomSet[] = {
    &mks20ARomSet, &mks20ARomSet, &mks20ARomSet, &mks20BRomSet,
    &mks20BRomSet, &mks20BRomSet, &mks20BRomSet, &mks20BRomSet,
    &mk80RomSet,   &mk80RomSet,   &mk80RomSet,   &mk80RomSet,
    &mk80RomSet,   &mk80RomSet,   &mk80RomSet,   &mk80RomSet};

const size_t patchToOffset[] = {
    // MKS-20
    0x000000, // Piano 1
    0x008000, // Piano 2
    0x010000, // Piano 3
    0x018000, // Harpsichord
    0x003c20, // Clavi
    0x00ab50, // Vibraphone
    0x014260, // E-Piano 1
    0x01bef0, // E-Piano 2

    // MK80
    0x000020, // Classic
    0x008000, // Special
    0x010000, // Blend
    0x018000, // Contemporary
    0x002c00, // A. Piano 1
    0x00b1f0, // A. Piano 2
    0x012910, // Clavi
    0x0199f0, // Vibraphone
};

const int sampleRates[] = {
    // MKS-20
    20000, 20000, 20000, 32000, 32000, 20000, 20000, 32000,
    // MK80
    20000, 20000, 20000, 32000, 20000, 20000, 32000, 20000};

const int chorusRateToMsPeriod[] = {
    2700, // 1
    1380, // 2
    910,  // 3
    680,  // 4
    540,  // 5
    450,  // 6
    385,  // 7
    335,  // 8
    300,  // 9
    265,  // 10
    245,  // 11
    220,  // 12
    205,  // 13
    190,  // 14
    175,  // 15
};

const int chorusRateToDepthChange[] = {
    11200, // 1
    5600,  // 2
    3700,  // 3
    2700,  // 4
    2200,  // 5
    1800,  // 6
    1520,  // 7
    1360,  // 8
    1200,  // 9
    1040,  // 10
    960,   // 11
    880,   // 12
    800,   // 13
    720,   // 14
    680,   // 15
};

//==============================================================================
RdPiano_juceAudioProcessor::RdPiano_juceAudioProcessor()
    : AudioProcessor(
          BusesProperties()
              .withInput("Input", juce::AudioChannelSet::stereo(), true)
              .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
  mcu = new Mcu(
      patchToRomSet[0]->ic5, patchToRomSet[0]->ic6, patchToRomSet[0]->ic7,
      // (const uint8_t *)BinaryData::mks20_cpub_1_0_bin,
      (const uint8_t *)BinaryData::RD200_B_bin, patchToRomSet[0]->ic18);
  mcu->loadFirmware((const uint8_t *)BinaryData::MK80_B_bin,
                    BinaryData::MK80_B_binSize);

  // Decode every sound set and build every patch's params image now, so a
  // patch change on the audio thread only swaps pointers.
  const RomSet *romSets[3] = {&mks20ARomSet, &mks20BRomSet, &mk80RomSet};
  for (int i = 0; i < 3; i++) {
    waveRoms[i].reset(new SoundChip::WaveRom());
    SoundChip::decode_wave_rom(*waveRoms[i], romSets[i]->ic5, romSets[i]->ic6,
                               romSets[i]->ic7);
  }
  for (int p = 0; p < getNumPrograms(); p++) {
    paramsImages[p].resize(Mcu::PARAMS_IMAGE_SIZE);
    if (usesMk80Firmware(p))
      Mcu::buildFullParamsImage(paramsImages[p].data(), patchToRomSet[p]->ic18);
    else
      Mcu::buildParamsImage(paramsImages[p].data(), patchToRomSet[p]->ic18,
                            patchToOffset[p]);
  }

  spaceD = new SpaceD();
  phaser = new Phaser();

  mcuReset();
  spaceD->reset();
  phaser->reset();

  sourceSampleRate = sampleRates[0];

  // DAW parameters
  addParameter(volume = new juce::AudioParameterFloat(
                   juce::ParameterID{"volume", 1}, // parameterID
                   "Volume",                       // parameter name
                   0.0f,                           // minimum value
                   1.0f,                           // maximum value
                   1.0));                          // default value
  addParameter(chorusEnabled = new juce::AudioParameterBool(
                   juce::ParameterID{"chorusEnabled", 1}, // parameterID
                   "Chorus Enabled",                      // parameter name
                   true));                                // default value
  addParameter(chorusRate = new juce::AudioParameterInt(
                   juce::ParameterID{"chorusRate", 1}, // parameterID
                   "Chorus Rate",                      // parameter name
                   0,                                  // minimum value
                   14,                                 // maximum value
                   5));                                // default value
  addParameter(chorusDepth = new juce::AudioParameterInt(
                   juce::ParameterID{"chorusDepth", 1}, // parameterID
                   "Chorus Depth",                      // parameter name
                   0,                                   // minimum value
                   14,                                  // maximum value
                   14));                                // default value
  addParameter(tremoloEnabled = new juce::AudioParameterBool(
                   juce::ParameterID{"tremoloEnabled", 1}, // parameterID
                   "Tremolo Enabled",                      // parameter name
                   false));                                // default value
  addParameter(tremoloRate = new juce::AudioParameterInt(
                   juce::ParameterID{"tremoloRate", 1}, // parameterID
                   "Tremolo Rate",                      // parameter name
                   0,                                   // minimum value
                   14,                                  // maximum value
                   6));                                 // default value
  addParameter(tremoloDepth = new juce::AudioParameterInt(
                   juce::ParameterID{"tremoloDepth", 1}, // parameterID
                   "Tremolo Depth",                      // parameter name
                   0,                                    // minimum value
                   14,                                   // maximum value
                   6));                                  // default value
  addParameter(efxEnabled = new juce::AudioParameterBool(
                   juce::ParameterID{"efxEnabled", 1}, "EFX Enabled", false));
  addParameter(levelPatches = new juce::AudioParameterBool(
                   juce::ParameterID{"levelPatches", 1}, "Level Patches", false));
  addParameter(mk80Punch = new juce::AudioParameterInt(
                   juce::ParameterID{"mk80Punch", 1}, "MK-80 Punch", 0, 32, 8));
  addParameter(mk80Tightness = new juce::AudioParameterInt(
                   juce::ParameterID{"mk80Tightness", 1}, "MK-80 Tightness", 0,
                   32, 0));
  addParameter(mk80Body = new juce::AudioParameterInt(
                   juce::ParameterID{"mk80Body", 1}, "MK-80 Body", 0, 32, 0));
  addParameter(mk80Brightness = new juce::AudioParameterInt(
                   juce::ParameterID{"mk80Brightness", 1}, "MK-80 Brightness",
                   0, 32, 0));
  addParameter(mk80Stretch = new juce::AudioParameterChoice(
                   juce::ParameterID{"mk80Stretch", 1}, "MK-80 Stretch",
                   juce::StringArray{"Off", "1", "2"}, 0));
  // addParameter(
  //     efxPhaserOnOff = new juce::AudioParameterBool(
  //         juce::ParameterID{"efxPhaserOnOff", 1}, "Phaser Enabled", false));
  addParameter(
      efxPhaserRate = new juce::AudioParameterFloat(
          juce::ParameterID{"efxPhaserRate", 1}, "Phaser Rate", 0, 1, 0.4));
  addParameter(
      efxPhaserDepth = new juce::AudioParameterFloat(
          juce::ParameterID{"efxPhaserDepth", 1}, "Phaser Depth", 0, 1, 0.8));
  // addParameter(
  //     efxReverbOnOff = new juce::AudioParameterBool(
  //         juce::ParameterID{"efxReverbOnOff", 1}, "Reverb Enabled", true));
  // addParameter(
  //     efxReverbType = new juce::AudioParameterInt(
  //         juce::ParameterID{"efxReverbType", 1}, "Reverb Type", 0, 1, 0));
  // addParameter(
  //     efxReverbBalance = new juce::AudioParameterFloat(
  //         juce::ParameterID{"efxReverbBalance", 1}, "Reverb Balance", 0, 1,
  //         0));

  volume->addListener(this);
  chorusEnabled->addListener(this);
  chorusRate->addListener(this);
  chorusDepth->addListener(this);
  tremoloEnabled->addListener(this);
  tremoloRate->addListener(this);
  tremoloDepth->addListener(this);
  efxEnabled->addListener(this);
  // efxPhaserOnOff->addListener(this);
  efxPhaserRate->addListener(this);
  efxPhaserDepth->addListener(this);
  mk80Punch->addListener(this);
  mk80Tightness->addListener(this);
  mk80Body->addListener(this);
  mk80Brightness->addListener(this);
  mk80Stretch->addListener(this);

  chorusMix = *chorusEnabled ? 1.0f : 0.0f;
  phaserMix = *efxEnabled ? 1.0f : 0.0f;

  startTimerHz(20);  // see timerCallback
  // efxReverbOnOff->addListener(this);
  // efxReverbType->addListener(this);
  // efxReverbBalance->addListener(this);
}

RdPiano_juceAudioProcessor::~RdPiano_juceAudioProcessor() {
  stopTimer();
  releaseResources();
  if (resampleL)
    resample_close(resampleL);
  if (resampleR)
    resample_close(resampleR);
  resampleL = resampleR = 0;
  delete mcu;
  mcu = 0;
  delete spaceD;
  spaceD = 0;
  delete phaser;
  phaser = 0;
}

// Message thread: a MIDI program change was applied on the audio thread.
void RdPiano_juceAudioProcessor::timerCallback() {
  if (programChangedByMidi.exchange(false)) {
    sendChangeMessage();  // editor
    updateHostDisplay(ChangeDetails().withProgramChanged(true));
  }
}

// Patch levelling: each patch brought down to the loudness of the quietest
// (MKS-20 Harpsichord). Measured with chorus on and off (the chorus adds the
// same ~4.3 dB to every patch): K-weighted loudness of a fixed phrase of
// chords and a melody at three velocities. Attenuation only, so levelling
// never adds level.
float RdPiano_juceAudioProcessor::patchLevelGain() const {
  static const float trimDb[16] = {
      -8.17f, -5.27f, -4.37f, 0.00f,  -6.14f, -6.66f, -7.16f, -7.14f,  // MKS-20
      -2.76f, -2.37f, -1.75f, -0.79f, -5.29f, -2.86f, -0.10f, -3.39f}; // MK-80
  if (!*levelPatches || activePatch < 0 || activePatch > 15)
    return 1.0f;
  return juce::Decibels::decibelsToGain(trimDb[activePatch]);
}

//==============================================================================
void RdPiano_juceAudioProcessor::parameterValueChanged(int parameterIndex,
                                                       float newValue) {
  sendChangeMessage();
}

void RdPiano_juceAudioProcessor::parameterGestureChanged(
    int parameterIndex, bool gestureIsStarting) {}

//==============================================================================
const juce::String RdPiano_juceAudioProcessor::getName() const {
  return JucePlugin_Name;
}

bool RdPiano_juceAudioProcessor::acceptsMidi() const { return true; }

bool RdPiano_juceAudioProcessor::producesMidi() const { return false; }

bool RdPiano_juceAudioProcessor::isMidiEffect() const { return false; }

double RdPiano_juceAudioProcessor::getTailLengthSeconds() const { return 0.0; }

int RdPiano_juceAudioProcessor::getNumPrograms() { return 8 + 8; }

int RdPiano_juceAudioProcessor::getCurrentProgram() { return currentPatch; }

void RdPiano_juceAudioProcessor::setCurrentProgram(int index) {
  if (index < 0 || index >= getNumPrograms())
    return;

  // Applied by processBlock (see applyRequestedChange)
  currentPatch = index;
  requestedPatch = index;
  changeSerial++;

  sendChangeMessage();
}

const juce::String RdPiano_juceAudioProcessor::getProgramName(int index) {
  if (index >= getNumPrograms())
    return juce::String();

  return juce::String(index >= 8 ? mk80PatchNames[index - 8]
                                 : rd200PatchNames[index]);
}

void RdPiano_juceAudioProcessor::changeProgramName(
    int index, const juce::String &newName) {}

void RdPiano_juceAudioProcessor::setMasterTune(int16_t tune) {
  // Applied by processBlock (see applyRequestedChange)
  masterTune = tune;
  requestedTune = tune;
  changeSerial++;

  sendChangeMessage();
}

// Master tune as the MKS-20 offers it: A = 438.0 to 446.0 Hz in 0.1 Hz
// steps, 442 Hz (the instrument's own pitch) at 0. masterTune spans
// -32767..32767 over that range.
double RdPiano_juceAudioProcessor::tuneHz(int tune) {
  const double t = juce::jlimit(-1.0, 1.0, tune / 32767.0);
  return 442.0 + std::round(t * 40.0) / 10.0;
}

// CPU-B's tune command (handler at $E18E) takes two 7-bit bytes forming a
// 13-bit two's complement number n, and adds 2n to every pitch, in units of
// 1/8192 octave (as CPU-A sends it: knob position * 8). The old encoding
// (0x48 + x for negative values) made flat tuning wrong: -max was -36 cents.
void RdPiano_juceAudioProcessor::tuneBytes(int tune, u8 &msb, u8 &lsb) {
  const int n = (int)std::lround(4096.0 * std::log2(tuneHz(tune) / 442.0));
  msb = (u8)((n >> 7) & 0x7f);
  lsb = (u8)(n & 0x7f);
}

const SoundChip::WaveRom *RdPiano_juceAudioProcessor::patchWave(int patch) const {
  const RomSet *set = patchToRomSet[patch];
  return waveRoms[set == &mks20ARomSet ? 0 : set == &mks20BRomSet ? 1 : 2].get();
}

// Constructor and prepareToPlay (audio stopped): reset the emulator straight
// into the requested patch and tuning.
void RdPiano_juceAudioProcessor::mcuReset() {
  mcuLock.enter();

  const unsigned serial = changeSerial.load();
  activePatch = requestedPatch.load();
  activeTune = requestedTune.load();
  handledSerial = serial;
  transition = Transition::Idle;
  transitionGain = 1.0f;
  mcu->selectFirmware(usesMk80Firmware(activePatch));
  mcu->useSounds(patchWave(activePatch), paramsImages[activePatch].data());
  sourceSampleRate = sampleRates[activePatch];

  mcu->reset();

  u8 tuneMsb, tuneLsb;
  tuneBytes(activeTune, tuneMsb, tuneLsb);
  const u8 select = programSelect(activePatch);

  // MCU handshake
  mcu->commands_queue.push(select);
  mcu->commands_queue.push(0xE0);
  mcu->commands_queue.push(tuneMsb);
  mcu->commands_queue.push(tuneLsb);
  for (size_t cycle = 0; cycle < 1024; cycle++) {
    mcu->generate_next_sample();
  }
  mcu->commands_queue.push(select ^ 1);
  mcu->commands_queue.push(select);
  for (int &v : sentMk80)
    v = -1;
  if (mcu->isMk80Firmware())
    sendMk80Changes();

  mcuLock.exit();
}

// Audio thread, at a block start, once the old sound has faded out: switch to
// the requested patch and tuning. The firmware drops every voice on a program
// select; the keys still down (and those held by the pedal) are struck again
// once it has taken the commands in (nextTransitionGain).
void RdPiano_juceAudioProcessor::applyRequestedChange(int &emuRate) {
  handledSerial = changeSerial.load();
  const int patch = requestedPatch.load();
  const int tune = requestedTune.load();
  transitionStepCount = 0;

  if (patch != activePatch || tune != activeTune)
    mcu->prepareReplay();  // before any program select drops the voices
  bool rebooted = false;
  if (patch != activePatch) {
    // RD-1000 and MK-80 patches run on different CPU-B firmware: boot the
    // other one (the key state is kept for the replay).
    if (usesMk80Firmware(patch) != mcu->isMk80Firmware()) {
      mcu->selectFirmware(usesMk80Firmware(patch));
      mcu->resetCpu();
      rebooted = true;
      for (int &v : sentMk80)
        v = -1;
    }
    mcu->useSounds(patchWave(patch), paramsImages[patch].data());
    activePatch = patch;
    emuRate = sampleRates[patch];
    sourceSampleRate = emuRate;
    const u8 select = programSelect(patch);
    transitionSteps[transitionStepCount++] = {0, {(u8)(select ^ 1), select, 0}, 2};
  }
  if (tune != activeTune || rebooted) {
    // The firmware needs time between these (the old message-thread version
    // ran 100 frames at the 20 kHz pace, 5 ms): without it CPU-B goes astray.
    activeTune = tune;
    u8 msb, lsb;
    tuneBytes(tune, msb, lsb);
    const int wait = emuRate / 200;  // 5 ms
    const u8 select = programSelect(activePatch);
    transitionSteps[transitionStepCount++] = {0, {select, 0, 0}, 1};
    transitionSteps[transitionStepCount++] = {wait, {0xE0, msb, lsb}, 3};
    transitionSteps[transitionStepCount++] = {wait, {select, 0, 0}, 1};
  }
  if (rebooted && mcu->isMk80Firmware())
    addMk80Steps(emuRate / 200);

  if (transitionStepCount == 0) {  // changed back meanwhile: voices kept
    transition = Transition::FadeIn;
    return;
  }

  transitionStepIndex = 0;
  transitionWait = transitionStepCount ? transitionSteps[0].waitBefore : 0;
  transitionTimeout = emuRate / 4;  // give up waiting for CPU-B after 0.25 s
  transition = Transition::Commands;
}

// Audio thread, once per emulator frame: advance a patch / tune change and
// return the gain for this frame.
float RdPiano_juceAudioProcessor::nextTransitionGain(int emuRate) {
  switch (transition) {
  case Transition::Idle:
    return 1.0f;
  case Transition::FadeOut:  // 10 ms
    transitionGain -= 1.0f / (0.010f * emuRate);
    if (transitionGain <= 0.0f) {
      transitionGain = 0.0f;
      transitionMutedFrames = 0;
      transitionWaitedFrames = 0;
      transition = Transition::WaitApply;
    }
    return transitionGain;
  case Transition::WaitApply:  // applied at the next block start
    transitionMutedFrames++;
    return 0.0f;
  case Transition::Commands:
    if (transitionStepIndex < transitionStepCount) {
      if (transitionWait > 0) {
        transitionWait--;
      } else {
        const CommandStep &st = transitionSteps[transitionStepIndex++];
        for (int b = 0; b < st.count; b++)
          mcu->commands_queue.push(st.bytes[b]);
        if (transitionStepIndex < transitionStepCount)
          transitionWait = transitionSteps[transitionStepIndex].waitBefore;
      }
    } else if (!mcu->commandsPending() || --transitionTimeout <= 0) {
      mcu->replayKeys();
      transitionGain = 0.0f;
      transition = Transition::FadeIn;
    }
    return 0.0f;
  case Transition::FadeIn:  // 15 ms
    transitionGain += 1.0f / (0.015f * emuRate);
    if (transitionGain >= 1.0f) {
      transitionGain = 1.0f;
      transition = Transition::Idle;
    }
    return transitionGain;
  }
  return 1.0f;
}

// MK-80 tone settings in CPU-B's order: brightness, punch (command 0x92),
// stretch (0x93), tightness, body (0x94).
int RdPiano_juceAudioProcessor::mk80Settings(int *out) const {
  out[0] = *mk80Brightness;
  out[1] = *mk80Punch;
  out[2] = mk80Stretch->getIndex();
  out[3] = *mk80Tightness;
  out[4] = *mk80Body;
  return 5;
}

// After the MK-80 firmware was booted within a transition: send every
// setting (its power-on values may differ from the parameters).
int RdPiano_juceAudioProcessor::addMk80Steps(int waitBefore) {
  int v[5];
  mk80Settings(v);
  const CommandStep steps[3] = {
      {waitBefore, {0x92, (u8)v[0], (u8)v[1]}, 3},
      {0, {0x93, (u8)v[2], 0}, 3},
      {0, {0x94, (u8)v[3], (u8)v[4]}, 3}};
  int added = 0;
  for (const CommandStep &st : steps)
    if (transitionStepCount < (int)(sizeof(transitionSteps) / sizeof(transitionSteps[0]))) {
      transitionSteps[transitionStepCount++] = st;
      added++;
    }
  for (int i = 0; i < 5; i++)
    sentMk80[i] = v[i];
  return added;
}

// Audio thread: send the MK-80 settings that changed (each command only
// stores values; notes struck from then on use them).
void RdPiano_juceAudioProcessor::sendMk80Changes() {
  int v[5];
  mk80Settings(v);
  auto &q = mcu->commands_queue;
  if ((v[0] != sentMk80[0] || v[1] != sentMk80[1]) && q.space() >= 3) {
    q.push(0x92); q.push((u8)v[0]); q.push((u8)v[1]);
    sentMk80[0] = v[0];
    sentMk80[1] = v[1];
  }
  if (v[2] != sentMk80[2] && q.space() >= 3) {
    q.push(0x93); q.push((u8)v[2]); q.push(0);
    sentMk80[2] = v[2];
  }
  if ((v[3] != sentMk80[3] || v[4] != sentMk80[4]) && q.space() >= 3) {
    q.push(0x94); q.push((u8)v[3]); q.push((u8)v[4]);
    sentMk80[3] = v[3];
    sentMk80[4] = v[4];
  }
}

//==============================================================================
void RdPiano_juceAudioProcessor::prepareToPlay(double sampleRate,
                                               int samplesPerBlock) {
  // Free the buffers of a previous prepareToPlay (it can be called again
  // without releaseResources in between).
  releaseResources();

  // Emulator frames needed per block: at most 32 kHz worth of the host block
  // (+1 for the fractional frame position). This used to be
  // samplesPerBlock * sampleRate / 32000 (inverted), which is too small below
  // 32 kHz: every block was skipped and the plugin was silent.
  double ratio = 32000.0 / sampleRate;
  emu_sample_buffer_size = (size_t)ceil(samplesPerBlock * ratio) + 2;
  emu_sample_bufferL = new float[emu_sample_buffer_size];
  emu_sample_bufferR = new float[emu_sample_buffer_size];
  emu_resampled_sample_bufferL = new float[samplesPerBlock];
  emu_resampled_sample_bufferR = new float[samplesPerBlock];
  maxBlockSize = samplesPerBlock;

  mcuReset();

  spaceD->reset();
  phaser->reset();
  chorusMix = *chorusEnabled ? 1.0f : 0.0f;
  phaserMix = *efxEnabled ? 1.0f : 0.0f;
  phaserDcL.Reset();
  phaserDcR.Reset();
  volumeSmoothed.reset(sampleRate, 0.02);
  volumeSmoothed.setCurrentAndTargetValue(*volume);
  levelSmoothed.reset(sampleRate, 0.02);
  levelSmoothed.setCurrentAndTargetValue(patchLevelGain());

  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate;
  spec.maximumBlockSize = samplesPerBlock;
  spec.numChannels = getTotalNumOutputChannels();

  midEQ.prepare(spec);

  // mid EQ (tuned by ear listening to the MKS-20); computed here rather than
  // in every processBlock call, which allocated on the audio thread.
  const float midFreq = 350.0f; // Hz
  const float q = 0.2f;
  const float gainDB = 8;
  *midEQ.state = *juce::dsp::IIR::Coefficients<float>::makePeakFilter(
      sampleRate, midFreq, q, juce::Decibels::decibelsToGain(gainDB));

  // Timing: one fixed latency for every patch (20 and 32 kHz), just above the
  // resampler's lookahead, so note timing never depends on block size.
  rsOutL.assign((size_t)ceil(emu_sample_buffer_size * sampleRate / 20000.0) + 256, 0.0f);
  rsOutR.assign(rsOutL.size(), 0.0f);
  fifoL.assign((size_t)samplesPerBlock * 2 + 8192, 0.0f);
  fifoR.assign(fifoL.size(), 0.0f);
  double lag = std::max(resamplerLag(sampleRate, 20000),
                        resamplerLag(sampleRate, 32000));
  timingLatency = (int)ceil(lag) + 4;
  setLatencySamples(timingLatency);
  resetTiming(sampleRate, sourceSampleRate.load());
}

// Output samples the resampler holds back (its lookahead) when it is fed a
// stream: the most the produced output ever trails input * ratio.
double RdPiano_juceAudioProcessor::resamplerLag(double destRate, int srcRate) {
  double ratio = destRate / srcRate;
  void *h = resample_open(1, ratio, ratio);
  std::vector<float> in(64, 0.0f), out(4096);
  double fed = 0, produced = 0, worst = 0;
  for (int k = 0; k < 200; k++) {
    int n = 1 + (k * 37) % 64;  // varied feed sizes, like host blocks
    int consumed = 0;
    while (consumed < n) {
      int used = 0;
      int got = resample_process(h, ratio, in.data() + consumed, n - consumed,
                                 0, &used, out.data(), (int)out.size());
      if (got < 0) break;
      produced += got;
      consumed += used;
      if (used == 0 && got == 0) break;
    }
    fed += n;
    if (k > 20) worst = std::max(worst, fed * ratio - produced);
  }
  resample_close(h);
  return worst;
}

// (Re)start the resamplers for a source/destination rate pair and prime the
// output FIFO with exactly timingLatency samples of silence.
void RdPiano_juceAudioProcessor::resetTiming(double destRate, int srcRate) {
  if (resampleL)
    resample_close(resampleL);
  if (resampleR)
    resample_close(resampleR);
  double ratio = destRate / srcRate;
  resampleL = resample_open(1, ratio, ratio);
  resampleR = resample_open(1, ratio, ratio);
  savedDestSampleRate = (int)destRate;
  savedSourceSampleRate = srcRate;
  emuFrac = 0;
  fifoRead = 0;
  fifoCount = 0;
  std::fill(fifoL.begin(), fifoL.end(), 0.0f);
  std::fill(fifoR.begin(), fifoR.end(), 0.0f);
  fifoCount = std::min((size_t)timingLatency, fifoL.size());
}

void RdPiano_juceAudioProcessor::fifoPush(const float *l, const float *r,
                                          int n) {
  const size_t cap = fifoL.size();
  for (int i = 0; i < n && fifoCount < cap; i++) {
    size_t w = (fifoRead + fifoCount) % cap;
    fifoL[w] = l[i];
    fifoR[w] = r[i];
    fifoCount++;
  }
}

void RdPiano_juceAudioProcessor::releaseResources() {
  if (emu_sample_bufferL) {
    delete[] emu_sample_bufferL;
    emu_sample_bufferL = 0;
  }
  if (emu_sample_bufferR) {
    delete[] emu_sample_bufferR;
    emu_sample_bufferR = 0;
  }
  if (emu_resampled_sample_bufferL) {
    delete[] emu_resampled_sample_bufferL;
    emu_resampled_sample_bufferL = 0;
  }
  if (emu_resampled_sample_bufferR) {
    delete[] emu_resampled_sample_bufferR;
    emu_resampled_sample_bufferR = 0;
  }
}

bool RdPiano_juceAudioProcessor::isBusesLayoutSupported(
    const BusesLayout &layouts) const {
  if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
    return false;

  return true;
}

void RdPiano_juceAudioProcessor::processBlock(juce::AudioBuffer<float> &buffer,
                                              juce::MidiBuffer &midiMessages) {
  juce::ScopedNoDenormals noDenormals;
  auto totalNumInputChannels = getTotalNumInputChannels();
  auto totalNumOutputChannels = getTotalNumOutputChannels();

  bool hasMidi = false;

  for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
    buffer.clear(i, 0, buffer.getNumSamples());

  double destSampleRate = getSampleRate();

  // Patch / tune change requests: fade out, switch at a block start (the
  // emulator rate may change with the patch), fade in.
  if (handledSerial != changeSerial.load()) {
    if (requestedPatch.load() == activePatch &&
        requestedTune.load() == activeTune &&
        transition != Transition::WaitApply &&
        transition != Transition::Commands) {
      handledSerial = changeSerial.load();  // nothing to change (any more)
      if (transition == Transition::FadeOut)
        transition = Transition::FadeIn;
    } else if (transition == Transition::Idle ||
             transition == Transition::FadeIn)
      transition = Transition::FadeOut;
  }
  // switch once the output has been silent for 5 ms, or at the latest 60 ms
  // after the emulator was muted (any effect tail is gone by then)
  if (transition == Transition::WaitApply &&
      (transitionMutedFrames >= this->sourceSampleRate.load() / 200 ||
       transitionWaitedFrames >= this->sourceSampleRate.load() * 3 / 50)) {
    int rate = this->sourceSampleRate.load();
    mcuLock.enter();
    applyRequestedChange(rate);
    mcuLock.exit();
  }

  // MK-80 tone settings changed (not while a change is switching patch)
  if (mcu->isMk80Firmware() && (transition == Transition::Idle ||
                                transition == Transition::FadeIn)) {
    mcuLock.enter();
    sendMk80Changes();
    mcuLock.exit();
  }

  // one consistent value for the whole block
  const int sourceSampleRate = this->sourceSampleRate.load();

  const int numSamples = buffer.getNumSamples();
  const double srcPerDest = (double)sourceSampleRate / destSampleRate;

  auto sendToMcu = [this](const juce::MidiMessageMetadata &metadata) {
    const juce::uint8 *raw = metadata.data;
    int size = metadata.numBytes;
    // MIDI program change: programs 0-15 select the 16 patches (higher
    // numbers wrap), with the same fade as any patch change; of several in a
    // row only the last is applied.
    if (size >= 2 && (raw[0] & 0xF0) == 0xC0) {
      const int patch = raw[1] % 16;
      currentPatch = patch;
      requestedPatch = patch;
      changeSerial++;
      programChangedByMidi = true;
      return;
    }
    mcu->sendMidiCmd(size > 0 ? raw[0] : 0, size > 1 ? raw[1] : 0,
                     size > 2 ? raw[2] : 0);
  };
  // A block we cannot render must still deliver its MIDI: dropping it here
  // would lose note-offs (stuck notes), e.g. with very small host blocks.
  auto skipBlock = [&]() {
    mcuLock.enter();
    for (const auto metadata : midiMessages)
      sendToMcu(metadata);
    mcuLock.exit();
    buffer.clear();
  };

  if (!emu_sample_bufferL || numSamples > maxBlockSize || fifoL.empty()) {
    skipBlock();
    return;
  }

  // A patch with another emulator rate (20 / 32 kHz): restart the
  // resamplers and the latency FIFO for it.
  if (savedDestSampleRate != (int)destSampleRate ||
      savedSourceSampleRate != sourceSampleRate)
    resetTiming(destSampleRate, sourceSampleRate);

  // Emulator frames for this block, exactly tracking host time: emuFrac is
  // the fractional frame position at the block start. Small blocks simply
  // render 0 or 1 frames; the FIFO keeps the output going.
  const int renderBufferFrames =
      (int)floor(emuFrac + numSamples * srcPerDest);
  if (renderBufferFrames > (int)emu_sample_buffer_size) {
    skipBlock();
    return;
  }

  // MIDI events go to the emulator frame matching their exact host sample
  // position: event at host sample p belongs before emulator frame
  // ceil(emuFrac + p * srcPerDest).
  auto midiIt = midiMessages.cbegin();
  const auto midiEnd = midiMessages.cend();
  auto eventFrame = [&](int samplePosition) {
    return (int)ceil(emuFrac + samplePosition * srcPerDest - 1e-9);
  };

  bool mode32khz = sourceSampleRate == 32000;

  // Chorus and phaser are crossfaded in and out over 10 ms. An effect that is
  // fully off is not run, so its delay lines still hold the sound from when
  // it was last on: clear them before fading it back in.
  const bool chorusOn = *chorusEnabled;
  const bool phaserOn = *efxEnabled;
  if (chorusOn && chorusMix <= 0.0f)
    spaceD->reset();
  if (phaserOn && phaserMix <= 0.0f) {
    phaser->reset();
    phaserDcL.Reset();
    phaserDcR.Reset();
  }
  const float fxStep = 1.0f / (0.010f * sourceSampleRate);

  spaceD->rate =
      spaceDRateFromMs(1000.0f / chorusRateToMsPeriod[*chorusRate] / 4.0f);
  spaceD->depth = spaceDDepth(*chorusDepth / 15.0f);

  phaser->rate = phaserRateTable[(int)floor(*efxPhaserRate * 0x7f)];
  phaser->depth = phaserDepthTable[(int)floor(*efxPhaserDepth * 0x7f)];

  mcuLock.enter();
  for (int i = 0; i < renderBufferFrames; i++) {
    while (midiIt != midiEnd && eventFrame((*midiIt).samplePosition) <= i) {
      sendToMcu(*midiIt);
      ++midiIt;
      hasMidi = true;
    }

    const float gain = nextTransitionGain(sourceSampleRate);
    int32_t sample = mcu->generate_next_sample(mode32khz);
    if (gain != 1.0f)
      sample = (int32_t)lrintf(sample * gain);

    // The chorus and phaser model 24-bit fixed-point DSPs with a x4 stage
    // and saturation. Feed them 6 dB below the original << 5 / >> 6 staging
    // (same overall gain): loud chords used to clip inside the chorus.
    const int32_t chorusIn = sample << 4;
    int32_t outL = chorusIn, outR = chorusIn;
    if (chorusOn ? chorusMix < 1.0f : chorusMix > 0.0f)
      chorusMix = chorusOn ? std::min(1.0f, chorusMix + fxStep)
                           : std::max(0.0f, chorusMix - fxStep);
    if (chorusMix > 0.0f) {
      spaceD->audioInL = chorusIn;
      spaceD->audioInR = chorusIn;
      spaceD->process();
      outL = spaceD->audioOutL;
      outR = spaceD->audioOutR;
      if (chorusMix < 1.0f) {
        outL = chorusIn + (int32_t)lrintf((float)(outL - chorusIn) * chorusMix);
        outR = chorusIn + (int32_t)lrintf((float)(outR - chorusIn) * chorusMix);
      }
    }
    outL >>= 5;
    outR >>= 5;

    // Waiting to switch patch: the sound (chorus tail included) must have
    // died away first, as a switch to another emulator rate restarts the
    // resamplers and the output FIFO. Checked before the phaser, whose output
    // never returns to 0 (its DC, removed below); the chorus can also settle
    // a few units off 0, so +-16 units (-84 dB) counts as silent.
    if (transition == Transition::WaitApply) {
      transitionWaitedFrames++;
      if (std::abs(outL) > 16 || std::abs(outR) > 16)
        transitionMutedFrames = 0;
    }

    float mixL = (float)outL, mixR = (float)outR;
    if (phaserOn ? phaserMix < 1.0f : phaserMix > 0.0f)
      phaserMix = phaserOn ? std::min(1.0f, phaserMix + fxStep)
                           : std::max(0.0f, phaserMix - fxStep);
    if (phaserMix > 0.0f) {
      phaser->audioInL = outL << 4;
      phaser->audioInR = outR << 4;
      phaser->process();
      double wetL = phaser->audioOutL >> 5;
      double wetR = phaser->audioOutR >> 5;
      phaserDcL.Process(&wetL, &wetL, 1);
      phaserDcR.Process(&wetR, &wetR, 1);
      mixL = (float)(outL + (wetL - outL) * phaserMix);
      mixR = (float)(outR + (wetR - outR) * phaserMix);
    }

    // volume is applied (smoothed) at the output
    emu_sample_bufferL[i] = mixL / 65536.0f;
    emu_sample_bufferR[i] = mixR / 65536.0f;
  }
  mcuLock.exit();

  emuFrac = emuFrac + numSamples * srcPerDest - renderBufferFrames;

  // Resample every emulator frame (the resampler may stop early when its
  // output scratch is full, so keep feeding it the rest) into the FIFO.
  const double ratio = destSampleRate / sourceSampleRate;
  int consumed = 0;
  for (int guard = 0; guard < 64; guard++) {
    int usedL = 0, usedR = 0;
    int gotL = resample_process(resampleL, ratio, emu_sample_bufferL + consumed,
                                renderBufferFrames - consumed, 0, &usedL,
                                rsOutL.data(), (int)rsOutL.size());
    int gotR = resample_process(resampleR, ratio, emu_sample_bufferR + consumed,
                                renderBufferFrames - consumed, 0, &usedR,
                                rsOutR.data(), (int)rsOutR.size());
    if (gotL < 0 || gotR < 0)
      break;
    fifoPush(rsOutL.data(), rsOutR.data(), std::min(gotL, gotR));
    consumed += usedL;
    if (consumed >= renderBufferFrames && gotL < (int)rsOutL.size())
      break;
  }

  // This block's output: the oldest samples in the FIFO.
  for (int i = 0; i < numSamples; i++) {
    if (fifoCount > 0) {
      emu_resampled_sample_bufferL[i] = fifoL[fifoRead];
      emu_resampled_sample_bufferR[i] = fifoR[fifoRead];
      fifoRead = (fifoRead + 1) % fifoL.size();
      fifoCount--;
    } else {
      emu_resampled_sample_bufferL[i] = 0;
      emu_resampled_sample_bufferR[i] = 0;
      fifoUnderflows++;
    }
  }

  float *channelDataL = buffer.getWritePointer(0);
  float *channelDataR = buffer.getWritePointer(1);

  const float scaling = 0.5f;
  volumeSmoothed.setTargetValue(*volume);  // smoothed over 20 ms
  levelSmoothed.setTargetValue(patchLevelGain());
  for (int i = 0; i < buffer.getNumSamples(); i++) {
    const float gain =
        volumeSmoothed.getNextValue() * levelSmoothed.getNextValue() * scaling;
    channelDataL[i] = emu_resampled_sample_bufferL[i] * gain;
    channelDataR[i] = emu_resampled_sample_bufferR[i] * gain;

    tremoloPhase = (tremoloPhase + 1) & 0xffffffff;
    if (*tremoloEnabled) {
      float tremoloL = (0.5f + 0.5f * sin(*tremoloRate * 3.14159265359 *
                                          tremoloPhase / destSampleRate));
      float tremoloR =
          (0.5f + 0.5f * sin(3.1415926535 + *tremoloRate * 3.14159265359 *
                                                tremoloPhase / destSampleRate));
      float depth = *tremoloDepth / 14.0f;
      channelDataL[i] *= (1.0f - depth) + (tremoloL * depth);
      channelDataR[i] *= (1.0f - depth) + (tremoloR * depth);
    }
  }

  // mid EQ (coefficients set in prepareToPlay)
  juce::dsp::AudioBlock<float> block(buffer);
  juce::dsp::ProcessContextReplacing<float> context(block);
  midEQ.process(context);

  // flush midi
  // events positioned after the last rendered emulator sample
  mcuLock.enter();
  for (; midiIt != midiEnd; ++midiIt) {
    sendToMcu(*midiIt);
    hasMidi = true;
  }
  mcuLock.exit();

  if (hasMidi) {
    midiMessageCount++;
    // sendChangeMessage();
  }
}

//==============================================================================
bool RdPiano_juceAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor *RdPiano_juceAudioProcessor::createEditor() {
  return new RdPiano_juceAudioProcessorEditor(*this);
}

//==============================================================================
void RdPiano_juceAudioProcessor::getStateInformation(
    juce::MemoryBlock &destData) {
  std::unique_ptr<juce::XmlElement> xml(new juce::XmlElement("RdPiano"));
  xml->setAttribute("masterTune", masterTune);
  xml->setAttribute("currentPatch", currentPatch);
  xml->setAttribute("volume", (double)*volume);
  xml->setAttribute("chorusEnabled", (bool)*chorusEnabled);
  xml->setAttribute("chorusRate", (int)*chorusRate);
  xml->setAttribute("chorusDepth", (int)*chorusDepth);
  xml->setAttribute("tremoloEnabled", (bool)*tremoloEnabled);
  xml->setAttribute("tremoloRate", (int)*tremoloRate);
  xml->setAttribute("tremoloDepth", (int)*tremoloDepth);
  xml->setAttribute("efxEnabled", (bool)*efxEnabled);
  xml->setAttribute("efxPhaserRate", (float)*efxPhaserRate);
  xml->setAttribute("efxPhaserDepth", (float)*efxPhaserDepth);
  xml->setAttribute("levelPatches", (bool)*levelPatches);
  xml->setAttribute("mk80Punch", (int)*mk80Punch);
  xml->setAttribute("mk80Tightness", (int)*mk80Tightness);
  xml->setAttribute("mk80Body", (int)*mk80Body);
  xml->setAttribute("mk80Brightness", (int)*mk80Brightness);
  xml->setAttribute("mk80Stretch", mk80Stretch->getIndex());
  copyXmlToBinary(*xml, destData);
}

void RdPiano_juceAudioProcessor::setStateInformation(const void *data,
                                                     int sizeInBytes) {
  std::unique_ptr<juce::XmlElement> xmlState(
      getXmlFromBinary(data, sizeInBytes));

  if (xmlState.get() != nullptr) {
    if (xmlState->hasTagName("RdPiano")) {
      masterTune = xmlState->getIntAttribute("masterTune", 0);
      currentPatch = xmlState->getIntAttribute("currentPatch", 0);
      *volume = (float)xmlState->getDoubleAttribute("volume", 1.0);
      *chorusEnabled = (bool)xmlState->getBoolAttribute("chorusEnabled", true);
      *chorusRate = (int)xmlState->getIntAttribute("chorusRate", 1);
      *chorusDepth = (int)xmlState->getIntAttribute("chorusDepth", 3);
      *tremoloEnabled =
          (bool)xmlState->getBoolAttribute("tremoloEnabled", false);
      *tremoloRate = (int)xmlState->getIntAttribute("tremoloRate", 6);
      *tremoloDepth = (int)xmlState->getIntAttribute("tremoloDepth", 6);
      *efxEnabled = (bool)xmlState->getBoolAttribute("efxEnabled", false);
      *efxPhaserRate =
          (float)xmlState->getDoubleAttribute("efxPhaserRate", 0.4);
      *efxPhaserDepth =
          (float)xmlState->getDoubleAttribute("efxPhaserDepth", 0.8);
      *levelPatches = (bool)xmlState->getBoolAttribute("levelPatches", false);
      *mk80Punch = juce::jlimit(0, 32, xmlState->getIntAttribute("mk80Punch", 8));
      *mk80Tightness =
          juce::jlimit(0, 32, xmlState->getIntAttribute("mk80Tightness", 0));
      *mk80Body = juce::jlimit(0, 32, xmlState->getIntAttribute("mk80Body", 0));
      *mk80Brightness =
          juce::jlimit(0, 32, xmlState->getIntAttribute("mk80Brightness", 0));
      *mk80Stretch = juce::jlimit(0, 2, xmlState->getIntAttribute("mk80Stretch", 0));
    }
  }

  if (currentPatch < 0 || currentPatch >= getNumPrograms())
    currentPatch = 0;
  if (*volume < 0 || *volume > 1)
    *volume = 1;
  if (*chorusRate > 14)
    *chorusRate = 1;
  if (*chorusDepth > 14)
    *chorusDepth = 3;
  if (*tremoloRate > 14)
    *tremoloRate = 6;
  if (*tremoloDepth > 14)
    *tremoloDepth = 6;
  if (*efxPhaserRate > 1)
    *efxPhaserRate = 0.4;
  if (*efxPhaserDepth > 1)
    *efxPhaserDepth = 0.8;

  // Applied by processBlock, or by prepareToPlay if audio is not running
  requestedPatch = currentPatch;
  requestedTune = masterTune;
  changeSerial++;
  sendChangeMessage();
}

//==============================================================================
// This creates new instances of the plugin..
juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() {
  return new RdPiano_juceAudioProcessor();
}
