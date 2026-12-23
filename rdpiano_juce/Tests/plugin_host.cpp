// Headless host for the real RdPiano plugin processor (PluginProcessor.cpp,
// linked from rdpiano_SharedCode.lib). Plays a MIDI file through processBlock
// exactly as a DAW would (events placed at their sample offset in each
// block), then keeps rendering silence and reports whether sound remains.
//
//   plugin_host <file.mid> [--block N] [--rate N] [--tail S] [--program N]
//               [--varblock] [--tiny] [--seed N]
//   --varblock  every processBlock call gets a random size 1..block
//   --tiny      every call gets 1..8 samples (sample-accurate automation)
//
// Exit code 3 = sound still present after the tail (hung note).

#include "../Source/PluginProcessor.h"
#include <cmath>
#include <cstdio>

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter();

int main(int argc, char **argv) {
  if (argc < 2) {
    printf("usage: plugin_host file.mid [--block N] [--rate N] [--tail S]\n");
    return 1;
  }
  int block = 128, program = 0;
  double rate = 48000, tail = 3.0;
  bool varblock = false, tiny = false;
  unsigned seed = 1;
  for (int i = 2; i < argc; i++) {
    juce::String a(argv[i]);
    if (a == "--varblock") { varblock = true; continue; }
    if (a == "--tiny") { tiny = true; continue; }
    if (i + 1 >= argc) break;
    if (a == "--block") block = atoi(argv[++i]);
    else if (a == "--rate") rate = atof(argv[++i]);
    else if (a == "--tail") tail = atof(argv[++i]);
    else if (a == "--program") program = atoi(argv[++i]);
    else if (a == "--seed") seed = (unsigned)atoi(argv[++i]);
  }
  juce::Random rng((juce::int64)seed);

  juce::ScopedJuceInitialiser_GUI juceInit;

  juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]);
  juce::FileInputStream in(f);
  juce::MidiFile mf;
  if (!in.openedOk() || !mf.readFrom(in, false /* keep file as-is: no auto note-offs */)) {
    printf("cannot read %s\n", argv[1]);
    return 2;
  }
  mf.convertTimestampTicksToSeconds();
  juce::MidiMessageSequence seq;
  for (int t = 0; t < mf.getNumTracks(); t++)
    seq.addSequence(*mf.getTrack(t), 0.0);
  // NB: no updateMatchedPairs() - it would insert note-offs between
  // overlapping note-ons of the same key and hide that case.

  std::unique_ptr<juce::AudioProcessor> p(createPluginFilter());
  p->setPlayConfigDetails(2, 2, rate, block);
  p->prepareToPlay(rate, block);
  if (program) p->setCurrentProgram(program);

  juce::AudioBuffer<float> buf(2, block);
  juce::MidiBuffer midi;
  double lastT = 0;  // time of the last non-meta event
  for (int i = 0; i < seq.getNumEvents(); i++)
    if (!seq.getEventPointer(i)->message.isMetaEvent())
      lastT = std::max(lastT, seq.getEventPointer(i)->message.getTimeStamp());
  int64_t total = (int64_t)((lastT + tail) * rate) + block;
  int idx = 0;
  int nEv = seq.getNumEvents();
  std::vector<double> rms100;  // RMS per 100 ms after last event
  double acc = 0;
  int64_t accN = 0, win = (int64_t)(rate * 0.1);
  int64_t lastSample = (int64_t)(lastT * rate);
  float peakAll = 0;
  printf("%d MIDI events, %.3f s; block %d%s @ %.0f Hz, program %d\n", nEv,
         lastT, block, tiny ? " (tiny 1..8)" : varblock ? " (random sizes)" : "",
         rate, program);
  for (int64_t pos = 0, n = block; pos < total; pos += n) {
    n = tiny ? 1 + rng.nextInt(8) : varblock ? 1 + rng.nextInt(block) : block;
    juce::AudioBuffer<float> sub(buf.getArrayOfWritePointers(), 2, (int)n);
    midi.clear();
    while (idx < nEv) {
      auto *e = seq.getEventPointer(idx);
      int64_t s = (int64_t)std::llround(e->message.getTimeStamp() * rate);
      if (s >= pos + n) break;
      if (!e->message.isMetaEvent() && getenv("HOST_VERBOSE"))
        printf("  t=%.4f blockpos=%lld  %s\n", e->message.getTimeStamp(),
               (long long)(s - pos), e->message.getDescription().toRawUTF8());
      if (!e->message.isMetaEvent())
        midi.addEvent(e->message, (int)juce::jlimit<int64_t>(0, n - 1, s - pos));
      idx++;
    }
    sub.clear();
    p->processBlock(sub, midi);
    for (int i = 0; i < n; i++) {
      int64_t s = pos + i;
      float x = buf.getSample(0, i);
      peakAll = std::max(peakAll, std::abs(x));
      if (s < lastSample) continue;
      acc += (double)x * x;
      if (++accN == win) {
        rms100.push_back(std::sqrt(acc / accN));
        acc = 0;
        accN = 0;
      }
    }
  }
  printf("peak output over the whole run: %.1f dBFS\n",
         peakAll > 0 ? 20 * std::log10(peakAll) : -999.0);
  printf("RMS per 100 ms after the last MIDI event (dBFS):\n ");
  for (size_t i = 0; i < rms100.size(); i++)
    printf(" %.0f", rms100[i] > 0 ? 20 * std::log10(rms100[i]) : -999.0);
  printf("\n");
  double finalRms = rms100.empty() ? 0 : rms100.back();
  double db = finalRms > 0 ? 20 * std::log10(finalRms) : -999.0;
  p->releaseResources();
  if (db > -60) {
    printf("RESULT: HUNG - output still at %.1f dBFS %.1f s after the last "
           "note-off\n", db, tail);
    return 3;
  }
  printf("RESULT: OK - output %.1f dBFS after %.1f s\n", db, tail);
  return 0;
}
