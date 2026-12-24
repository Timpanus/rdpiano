/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin processor.

  ==============================================================================
*/

#pragma once

#include "../../librdpiano/include/mcu.h"
#include "lsp/spaced.h"
#include "lsp/phaser.h"
#include "DCBlocker.hpp"
#include "resample/libresample.h"
#include <JuceHeader.h>
#include <atomic>
#include <vector>

//==============================================================================
/**
 */
class RdPiano_juceAudioProcessor
    : public juce::AudioProcessor,
      public juce::ChangeBroadcaster,
      public juce::AudioProcessorParameter::Listener,
      private juce::Timer {
public:
  //==============================================================================
  RdPiano_juceAudioProcessor();
  ~RdPiano_juceAudioProcessor() override;

  //==============================================================================
  void parameterValueChanged(int parameterIndex, float newValue) override;
  void parameterGestureChanged(int parameterIndex,
                               bool gestureIsStarting) override;

  //==============================================================================
  void prepareToPlay(double sampleRate, int samplesPerBlock) override;
  void releaseResources() override;

  bool isBusesLayoutSupported(const BusesLayout &layouts) const override;

  void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;

  //==============================================================================
  juce::AudioProcessorEditor *createEditor() override;
  bool hasEditor() const override;

  //==============================================================================
  const juce::String getName() const override;

  bool acceptsMidi() const override;
  bool producesMidi() const override;
  bool isMidiEffect() const override;
  double getTailLengthSeconds() const override;

  //==============================================================================
  int getNumPrograms() override;
  int getCurrentProgram() override;
  void setCurrentProgram(int index) override;
  const juce::String getProgramName(int index) override;
  void changeProgramName(int index, const juce::String &newName) override;

  //==============================================================================
  void getStateInformation(juce::MemoryBlock &destData) override;
  void setStateInformation(const void *data, int sizeInBytes) override;

  //==============================================================================

  juce::AudioParameterFloat *volume;
  juce::AudioParameterBool *chorusEnabled;
  juce::AudioParameterInt *chorusRate;
  juce::AudioParameterInt *chorusDepth;
  juce::AudioParameterBool *tremoloEnabled;
  juce::AudioParameterInt *tremoloRate;
  juce::AudioParameterInt *tremoloDepth;
  juce::AudioParameterBool *efxEnabled;
  // Optional: bring every patch down to the loudness of the quietest one
  // (off by default: the original instruments' patches differ by up to 8 dB)
  juce::AudioParameterBool *levelPatches;
  // juce::AudioParameterBool *efxPhaserOnOff;
  juce::AudioParameterFloat *efxPhaserRate;
  juce::AudioParameterFloat *efxPhaserDepth;
  // juce::AudioParameterBool *efxReverbOnOff;
  // juce::AudioParameterInt *efxReverbType;
  // juce::AudioParameterFloat *efxReverbBalance;

  // MK-80 patches play on the MK-80's own CPU-B firmware, which has these
  // tone controls (0-32 like the instrument's panel; the firmware's own
  // power-on values as defaults). Punch speeds up the damping when a key is
  // released or struck again; Tightness, Body and Brightness raise the
  // envelope levels of the bass, middle and treble partials (per patch,
  // note and partial weights); Stretch selects one of the stretch tunings.
  juce::AudioParameterInt *mk80Punch;
  juce::AudioParameterInt *mk80Tightness;
  juce::AudioParameterInt *mk80Body;
  juce::AudioParameterInt *mk80Brightness;
  juce::AudioParameterChoice *mk80Stretch;
  static bool usesMk80Firmware(int patch) { return patch >= 8; }

  // Patch and master tune as last requested (shown by the editor). Requests
  // can come from any thread; the audio thread applies them between a short
  // fade-out and fade-in (see the transition below), so changing patch or
  // tuning never decodes ROMs or runs the emulator outside processBlock.
  int currentPatch = 0;
  int masterTune = 0;
  std::atomic<int> requestedPatch{0};
  std::atomic<int> requestedTune{0};
  std::atomic<unsigned> changeSerial{0};

  Mcu *mcu = 0;

  void *resampleL = 0;
  void *resampleR = 0;
  int savedDestSampleRate = 0;
  // written by setCurrentProgram/setStateInformation (message thread), read
  // by processBlock (audio thread)
  std::atomic<int> sourceSampleRate{0};
  int savedSourceSampleRate = 0;

  // Sample-accurate timing: the emulator advances by exactly the host time
  // (fractional frame position emuFrac), every emulator frame goes through
  // the resampler, and its output passes a FIFO primed with a fixed latency
  // (timingLatency host samples, reported to the host).
  double emuFrac = 0;
  std::vector<float> fifoL, fifoR;  // ring buffer of resampled output
  size_t fifoRead = 0, fifoCount = 0;
  std::vector<float> rsOutL, rsOutR;  // resampler output scratch
  int timingLatency = 0;
  unsigned long fifoUnderflows = 0;  // diagnostic: should stay 0
  void resetTiming(double destRate, int srcRate);
  void fifoPush(const float *l, const float *r, int n);
  static double resamplerLag(double destRate, int srcRate);

  float *emu_sample_bufferL = 0;
  float *emu_sample_bufferR = 0;
  float *emu_resampled_sample_bufferL = 0;
  float *emu_resampled_sample_bufferR = 0;
  size_t emu_sample_buffer_size = 0;
  int maxBlockSize = 0;

  unsigned long tremoloPhase = 0;

  // Sound data of every patch, decoded once in the constructor.
  std::unique_ptr<SoundChip::WaveRom> waveRoms[3];
  std::vector<u8> paramsImages[16];
  const SoundChip::WaveRom *patchWave(int patch) const;

  // Audio-thread side of patch / tune changes.
  int activePatch = 0;
  int activeTune = 0;
  unsigned handledSerial = 0;
  enum class Transition { Idle, FadeOut, WaitApply, Commands, FadeIn };
  Transition transition = Transition::Idle;
  float transitionGain = 1.0f;
  int transitionMutedFrames = 0;   // emulator frames of silent output
  int transitionWaitedFrames = 0;  // emulator frames since it was muted
  int transitionWait = 0;     // emulator frames before the next command step
  int transitionTimeout = 0;  // emulator frames left to wait for CPU-B
  struct CommandStep {
    int waitBefore;  // emulator frames to run before sending the bytes
    u8 bytes[3];
    int count;
  };
  CommandStep transitionSteps[8];
  int transitionStepCount = 0;
  int transitionStepIndex = 0;
  void applyRequestedChange(int &emuRate);
  // Program select byte of a patch: the MK-80 firmware is given the real
  // IC18 program table (0x30 + program), the RD-200 firmware a one-patch
  // table (0x30).
  static u8 programSelect(int patch) {
    return usesMk80Firmware(patch) ? (u8)(0x30 | (patch - 8)) : (u8)0x30;
  }
  // MK-80 tone settings last sent to CPU-B (audio thread; -1 = not sent)
  int sentMk80[5] = {-1, -1, -1, -1, -1};
  int mk80Settings(int *out) const;  // current parameter values, returns 5
  int addMk80Steps(int waitBefore);   // queue all of them as command steps
  void sendMk80Changes();
  float nextTransitionGain(int emuRate);
  static void tuneBytes(int tune, u8 &msb, u8 &lsb);
  static double tuneHz(int tune);  // A4 for a masterTune value

  // Chorus / phaser on-off crossfades: 0 = bypassed, 1 = effect only.
  float chorusMix = 1.0f;
  float phaserMix = 0.0f;
  // The phaser model (like the DSP it emulates, whose output is AC-coupled)
  // settles to a fixed DC offset after any input: 2nd-order blocker on its
  // output only, 2 Hz at 20 kHz (3.2 Hz on the 32 kHz patches; kept, so a
  // patch switch does not clear it): < 0.001 dB and 6-9 degrees at A0.
  DCBlocker<double> phaserDcL{20000.0, 2.0, 2};
  DCBlocker<double> phaserDcR{20000.0, 2.0, 2};
  juce::SmoothedValue<float> volumeSmoothed;
  juce::SmoothedValue<float> levelSmoothed;  // patch levelling gain

  // MIDI program change: processBlock records it; the timer (message thread)
  // tells the editor and the host.
  std::atomic<bool> programChangedByMidi{false};
  void timerCallback() override;
  float patchLevelGain() const;  // for the active patch (1 when off)

  unsigned long midiMessageCount = 0;

  void setMasterTune(int16_t tune);
  void mcuReset();

  SpaceD *spaceD = 0;
  Phaser *phaser = 0;

  juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>,
                                 juce::dsp::IIR::Coefficients<float>>
      midEQ;

  juce::SpinLock mcuLock;

private:
  //==============================================================================
  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RdPiano_juceAudioProcessor)
};
