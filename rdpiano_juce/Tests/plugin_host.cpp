// Headless host for the real RdPiano plugin processor (PluginProcessor.cpp,
// linked from rdpiano_SharedCode.lib). Plays a MIDI file through processBlock
// exactly as a DAW would (events placed at their sample offset in each
// block), then keeps rendering silence and reports whether sound remains.
//
//   plugin_host <file.mid> [--block N] [--rate N] [--tail S] [--program N]
//               [--varblock] [--tiny] [--seed N]
//   --varblock  every processBlock call gets a random size 1..block
//   --tiny      every call gets 1..8 samples (sample-accurate automation)
//   --out F     also write the rendered audio to F (.flac or .wav, 24-bit)
//   --normalize scale the written file to a -1 dBFS peak
//   --set "Name=v" set a plugin parameter (by its name) to normalised value v
//   --lift-pedal lift the sustain pedal 1.5 s after the last event (for
//               recordings that end with the pedal still down)
//   --ignore-program-change  drop the file's MIDI program changes (they
//               select the plugin's patch), keeping --program
//   --at T ACTION  at time T (seconds; applied at the next block start):
//               program=N, tune=V (master tune, -32768..32767) or Name=v
//               (a parameter, as --set). Repeatable.
//
// Also counts memory allocations made inside processBlock (should be 0).
//   plugin_host --compare a b   loudness and similarity of two audio files
//               (HOST_CONTOUR=1 lists 100 ms windows that differ by > 6 dB)
//
// Exit code 3 = sound still present after the tail (hung note; DC is not
// counted, but a DC offset left at the end is reported).
// HOST_VERBOSE=1 prints every MIDI event fed to the plugin; HOST_TRACE=1
// prints patch / tune transition states and replay velocities; HOST_RAWTAIL=1
// prints the emulator's raw output level and voice table after the tail.

// Diagnostic access to the emulator's internals (voice state); the class
// layout is unchanged, only this file sees the members as public.
#define _ALLOW_KEYWORD_MACROS
#include <queue>
#include <cstdio>
#include <atomic>
#define private public
#include "../../librdpiano/include/mcu.h"
#undef private
#include "../Source/PluginProcessor.h"
#define private public  // diagnostic access to the editor's controls
#include "../Source/PluginEditor.h"
#undef private
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter();

// Allocation counter: every operator new in this program (plugin code
// included, it is linked statically) while inProcessBlock is set, on the
// thread running processBlock; other threads (JUCE's timer and message
// threads) are counted apart.
static std::atomic<bool> inProcessBlock{false};
static unsigned long blockAllocs = 0;
static std::atomic<unsigned long> otherThreadAllocs{0};
static thread_local bool isAudioThread = false;
void *operator new(size_t n) {
  if (inProcessBlock) {
    if (isAudioThread) blockAllocs++;
    else otherThreadAllocs++;
  }
  if (void *q = std::malloc(n ? n : 1)) return q;
  throw std::bad_alloc();
}
void *operator new[](size_t n) { return operator new(n); }
void operator delete(void *q) noexcept { std::free(q); }
void operator delete[](void *q) noexcept { std::free(q); }
void operator delete(void *q, size_t) noexcept { std::free(q); }
void operator delete[](void *q, size_t) noexcept { std::free(q); }

static bool setParam(juce::AudioProcessor *p, const juce::String &kv) {
  bool found = false;
  for (auto *prm : p->getParameters())
    if (prm->getName(64) == kv.upToFirstOccurrenceOf("=", false, false)) {
      prm->setValueNotifyingHost(kv.fromFirstOccurrenceOf("=", false, false).getFloatValue());
      found = true;
    }
  if (!found) printf("no parameter %s\n", kv.toRawUTF8());
  return found;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    printf("usage: plugin_host file.mid [--block N] [--rate N] [--tail S]\n");
    return 1;
  }
  int block = 128, program = 0;
  double rate = 48000, tail = 3.0;
  bool varblock = false, tiny = false, normalize = false, liftPedal = false;
  bool ignoreProgramChange = false;
  juce::String outPath;
  juce::StringArray sets;
  std::vector<std::pair<double, juce::String>> actions;  // --at
  unsigned seed = 1;
  for (int i = 2; i < argc; i++) {
    juce::String a(argv[i]);
    if (a == "--varblock") { varblock = true; continue; }
    if (a == "--tiny") { tiny = true; continue; }
    if (a == "--normalize") { normalize = true; continue; }
    if (a == "--lift-pedal") { liftPedal = true; continue; }
    if (a == "--ignore-program-change") { ignoreProgramChange = true; continue; }
    if (i + 1 >= argc) break;
    if (a == "--block") block = atoi(argv[++i]);
    else if (a == "--rate") rate = atof(argv[++i]);
    else if (a == "--tail") tail = atof(argv[++i]);
    else if (a == "--program") program = atoi(argv[++i]);
    else if (a == "--seed") seed = (unsigned)atoi(argv[++i]);
    else if (a == "--out") outPath = argv[++i];
    else if (a == "--set") sets.add(argv[++i]);
    else if (a == "--at" && i + 2 < argc) {
      double t = atof(argv[++i]);
      actions.push_back({t, juce::String(argv[++i])});
    }
  }
  juce::Random rng((juce::int64)seed);

  juce::ScopedJuceInitialiser_GUI juceInit;

  // plugin_host --compare a b : RMS of each file and the similarity of the
  // two (correlation at the best alignment, over 20 s from the 30 s mark)
  if (juce::String(argv[1]) == "--compare" && argc >= 4) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    juce::AudioBuffer<float> b[2];
    for (int k = 0; k < 2; k++) {
      std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(
          juce::File::getCurrentWorkingDirectory().getChildFile(argv[2 + k])));
      if (!r) { printf("cannot read %s\n", argv[2 + k]); return 2; }
      b[k].setSize(1, (int)r->lengthInSamples);
      r->read(&b[k], 0, (int)r->lengthInSamples, 0, true, false);
    }
    for (int k = 0; k < 2; k++)
      printf("file %d: RMS %.2f dBFS\n", k + 1,
             juce::Decibels::gainToDecibels(b[k].getRMSLevel(0, 0, b[k].getNumSamples())));
    int start = 30 * 44100, len = 20 * 44100, bestLag = 0;
    double best = -1;
    const float *x = b[0].getReadPointer(0), *y = b[1].getReadPointer(0);
    for (int lag = -600; lag <= 600; lag++) {
      double sxy = 0, sxx = 0, syy = 0;
      for (int i = start; i < start + len; i++) {
        double xv = x[i], yv = y[i + lag];
        sxy += xv * yv; sxx += xv * xv; syy += yv * yv;
      }
      double c = sxy / std::sqrt(sxx * syy + 1e-30);
      if (c > best) { best = c; bestLag = lag; }
    }
    printf("correlation %.4f at lag %d samples\n", best, bestLag);
    // loudness contour: RMS in 100 ms windows, correlated between the files
    int w = 4410, nw = std::min(b[0].getNumSamples(), b[1].getNumSamples()) / w;
    std::vector<double> e[2];
    for (int k = 0; k < 2; k++)
      for (int j = 0; j < nw; j++)
        e[k].push_back(juce::Decibels::gainToDecibels(
            b[k].getRMSLevel(0, j * w, w), -80.0f));
    double m0 = 0, m1 = 0;
    for (int j = 0; j < nw; j++) { m0 += e[0][j]; m1 += e[1][j]; }
    m0 /= nw; m1 /= nw;
    double sxy = 0, sxx = 0, syy = 0, maxd = 0;
    for (int j = 0; j < nw; j++) {
      double a0 = e[0][j] - m0, a1 = e[1][j] - m1;
      sxy += a0 * a1; sxx += a0 * a0; syy += a1 * a1;
      if (e[0][j] > -50 && std::fabs((e[1][j] - m1) - (e[0][j] - m0)) > 6 && getenv("HOST_CONTOUR"))
        printf("  t=%6.1f s  old %6.1f dB  new %6.1f dB\n", j * 0.1, e[0][j] - m0, e[1][j] - m1);
      if (e[0][j] > -50) maxd = std::max(maxd, std::fabs((e[1][j] - m1) - (e[0][j] - m0)));
    }
    printf("contour correlation %.4f, largest 100 ms difference %.1f dB\n",
           sxy / std::sqrt(sxx * syy), maxd);
    return 0;
  }

  juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]);
  juce::FileInputStream in(f);
  juce::MidiFile mf;
  if (!in.openedOk() || !mf.readFrom(in, false /* keep file as-is: no auto note-offs */)) {
    printf("cannot read %s\n", argv[1]);
    return 2;
  }
  mf.convertTimestampTicksToSeconds();
  juce::MidiMessageSequence seq;
  for (int t = 0; t < mf.getNumTracks(); t++) {
    // Within a track, put note-offs before note-ons at the same time, as
    // MidiFile did up to JUCE 8.0.1 (later versions only reorder a note-off
    // and note-on of the same key), so renders do not depend on the JUCE
    // version. Events at equal times keep their order when added.
    std::vector<juce::MidiMessage> ev;
    for (auto *e : *mf.getTrack(t)) ev.push_back(e->message);
    std::stable_sort(ev.begin(), ev.end(), [](const juce::MidiMessage &a, const juce::MidiMessage &b) {
      if (a.getTimeStamp() != b.getTimeStamp()) return a.getTimeStamp() < b.getTimeStamp();
      return a.isNoteOff() && b.isNoteOn();
    });
    for (auto &m : ev) seq.addEvent(m);
  }
  // NB: no updateMatchedPairs() - it would insert note-offs between
  // overlapping note-ons of the same key and hide that case.

  std::unique_ptr<juce::AudioProcessor> p(createPluginFilter());
  p->setPlayConfigDetails(2, 2, rate, block);
  if (program) p->setCurrentProgram(program);  // applied by prepareToPlay
  p->prepareToPlay(rate, block);
  printf("reported latency: %d samples (%.3f ms)\n", p->getLatencySamples(),
         p->getLatencySamples() * 1000.0 / rate);
  for (auto &kv : sets) setParam(p.get(), kv);
  if (getenv("HOST_GESTURES")) {
    // Drive the editor's controls as a mouse would and count the automation
    // gesture notifications a host receives (they must pair up).
    struct Counter : juce::AudioProcessorListener {
      int begins = 0, ends = 0, changes = 0;
      void audioProcessorParameterChanged(juce::AudioProcessor *, int, float) override { changes++; }
      void audioProcessorChanged(juce::AudioProcessor *, const ChangeDetails &) override {}
      void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor *, int) override { begins++; }
      void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor *, int) override { ends++; }
    } counter;
    p->addListener(&counter);
    auto *ed = static_cast<RdPiano_juceAudioProcessorEditor *>(p->createEditorAndMakeActive());
    auto report = [&](const char *what) {
      printf("  %-44s gestures begun %d, ended %d, value changes %d\n", what,
             counter.begins, counter.ends, counter.changes);
      counter.begins = counter.ends = counter.changes = 0;
    };
    ed->buttonClicked(&ed->buttonChorusOnOff);
    report("chorus button click:");
    ed->sliderDragStarted(&ed->volumeSlider);
    for (double v : {0.9, 0.7, 0.5}) { ed->volumeSlider.setValue(v, juce::dontSendNotification); ed->sliderValueChanged(&ed->volumeSlider); }
    ed->sliderDragEnded(&ed->volumeSlider);
    report("volume drag (3 steps):");
    ed->volumeSlider.setValue(0.8, juce::dontSendNotification);
    ed->sliderValueChanged(&ed->volumeSlider);
    report("volume wheel step (no drag):");
    ed->buttonClicked(&ed->buttonChorusParams);  // dial now sets chorus rate
    ed->sliderDragStarted(&ed->alphaDial);
    for (double v : {-0.5, 0.0, 0.5}) { ed->alphaDial.setValue(v, juce::dontSendNotification); ed->sliderValueChanged(&ed->alphaDial); }
    ed->sliderDragEnded(&ed->alphaDial);
    report("dial drag in chorus-rate mode (3 steps):");
    // MK-80 tone pages: MK-80 pressed again on an MK-80 patch steps through
    // them; the dial sets the value. HOST_SNAPSHOT=dir saves each page.
    auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
    rp->setCurrentProgram(8);
    ed->buttonClicked(&ed->buttonChorusParams);  // leave chorus-rate mode
    ed->buttonClicked(&ed->buttonChorusParams);
    ed->updateValues();
    auto snap = [&](const char *name) {
      if (const char *dir = getenv("HOST_SNAPSHOT")) {
        juce::Image img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 2.0f);
        juce::File f = juce::File(juce::String(dir)).getChildFile(juce::String(name) + ".png");
        f.deleteFile();
        juce::FileOutputStream os(f);
        juce::PNGImageFormat().writeImageToStream(img, os);
      }
    };
    snap("mk80_patch");
    const char *pages[] = {"punch", "tightness", "body", "brightness", "stretch"};
    for (int pg = 0; pg < 5; pg++) {
      ed->buttonClicked(&ed->buttonMk80);
      ed->sliderDragStarted(&ed->alphaDial);
      for (double v : {-1.0, 0.25, 0.5}) { ed->alphaDial.setValue(v, juce::dontSendNotification); ed->sliderValueChanged(&ed->alphaDial); }
      ed->sliderDragEnded(&ed->alphaDial);
      char what[64];
      snprintf(what, sizeof what, "MK-80 page %d (%s), dial drag:", ed->mk80Page, pages[pg]);
      report(what);
      snap((std::string("mk80_") + pages[pg]).c_str());
    }
    ed->buttonClicked(&ed->buttonMk80);  // back to the patch display
    printf("  after the pages: page %d, punch %d tightness %d body %d brightness %d stretch %d\n",
           ed->mk80Page, (int)*rp->mk80Punch, (int)*rp->mk80Tightness, (int)*rp->mk80Body,
           (int)*rp->mk80Brightness, rp->mk80Stretch->getIndex());
    delete ed;
    p->removeListener(&counter);
    return 0;
  }
  std::sort(actions.begin(), actions.end(),
            [](auto &x, auto &y) { return x.first < y.first; });
  size_t nextAction = 0;

  juce::AudioBuffer<float> buf(2, block);
  juce::MidiBuffer midi;
  double lastT = 0;  // time of the last non-meta event
  for (int i = 0; i < seq.getNumEvents(); i++)
    if (!seq.getEventPointer(i)->message.isMetaEvent())
      lastT = std::max(lastT, seq.getEventPointer(i)->message.getTimeStamp());
  if (liftPedal) {
    lastT += 1.5;
    seq.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0).withTimeStamp(lastT));
    seq.sort();
  }
  int64_t total = (int64_t)((lastT + tail) * rate) + block;
  int idx = 0;
  int nEv = seq.getNumEvents();
  // RMS per 100 ms after the last event, without DC (a hung note is not a
  // DC offset; the phaser model leaves one, reported separately)
  std::vector<double> rms100, dc100;
  double acc = 0, accSum = 0;
  int64_t accN = 0, win = (int64_t)(rate * 0.1);
  int64_t lastSample = (int64_t)(lastT * rate);
  float peakAll = 0;
  juce::AudioBuffer<float> rec;  // whole render, when writing a file
  if (outPath.isNotEmpty()) rec.setSize(2, (int)total + block);
  int64_t recLen = 0;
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
      if (!e->message.isMetaEvent() &&
          !(ignoreProgramChange && e->message.isProgramChange()))
        midi.addEvent(e->message, (int)juce::jlimit<int64_t>(0, n - 1, s - pos));
      idx++;
    }
    while (nextAction < actions.size() &&
           (int64_t)std::llround(actions[nextAction].first * rate) < pos + n) {
      const juce::String &act = actions[nextAction++].second;
      auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
      if (act.startsWith("program="))
        p->setCurrentProgram(act.fromFirstOccurrenceOf("=", false, false).getIntValue());
      else if (act.startsWith("tune="))
        rp->setMasterTune((int16_t)act.fromFirstOccurrenceOf("=", false, false).getIntValue());
      else
        setParam(p.get(), act);
      if (getenv("HOST_VERBOSE"))
        printf("  t=%.4f action %s\n", pos / rate, act.toRawUTF8());
    }
    sub.clear();
    isAudioThread = true;
    inProcessBlock = true;
    p->processBlock(sub, midi);
    inProcessBlock = false;
    if (getenv("HOST_TRACE")) {  // patch / tune transition states
      auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
      static int lastState = 0;
      int st = (int)rp->transition;
      if (st != lastState) {
        printf("  t=%.4f transition %d -> %d (patch %d)", pos / rate, lastState, st, rp->activePatch);
        if (st == 3 || st == 4) {
          printf(" replay:");
          for (int k = 0; k < 128; k++)
            if (rp->mcu->replay_vel[k]) printf(" %d@%d", k, rp->mcu->replay_vel[k]);
        }
        printf("\n");
        lastState = st;
      }
    }
    if (outPath.isNotEmpty()) {
      for (int ch = 0; ch < 2; ch++) rec.copyFrom(ch, (int)pos, sub, ch, 0, (int)n);
      recLen = pos + n;
    }
    for (int i = 0; i < n; i++) {
      int64_t s = pos + i;
      float x = buf.getSample(0, i);
      peakAll = std::max(peakAll, std::abs(x));
      if (s < lastSample) continue;
      acc += (double)x * x;
      accSum += x;
      if (++accN == win) {
        double mean = accSum / accN;
        rms100.push_back(std::sqrt(std::max(0.0, acc / accN - mean * mean)));
        dc100.push_back(std::abs(mean));
        acc = accSum = 0;
        accN = 0;
      }
    }
  }
  {
    // a change requested near the end may still be fading: give it up to
    // 1 s more of silence (not measured) before checking it was carried out
    auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
    for (int64_t extra = 0; extra < (int64_t)rate &&
                            (rp->handledSerial != rp->changeSerial.load() ||
                             rp->transition != RdPiano_juceAudioProcessor::Transition::Idle);
         extra += block) {
      juce::AudioBuffer<float> sub(buf.getArrayOfWritePointers(), 2, block);
      midi.clear();
      sub.clear();
      inProcessBlock = true;
      p->processBlock(sub, midi);
      inProcessBlock = false;
    }
  }
  printf("allocations inside processBlock: %lu\n", blockAllocs);
  if (otherThreadAllocs)
    printf("(allocations on other threads meanwhile: %lu)\n", (unsigned long)otherThreadAllocs);
  printf("active patch at the end: %d\n",
         static_cast<RdPiano_juceAudioProcessor *>(p.get())->activePatch);
  printf("peak output over the whole run: %.1f dBFS\n",
         peakAll > 0 ? 20 * std::log10(peakAll) : -999.0);
  printf("RMS per 100 ms after the last MIDI event (dBFS):\n ");
  for (size_t i = 0; i < rms100.size(); i++)
    printf(" %.0f", rms100[i] > 0 ? 20 * std::log10(rms100[i]) : -999.0);
  printf("\n");
  double finalRms = rms100.empty() ? 0 : rms100.back();
  double db = finalRms > 0 ? 20 * std::log10(finalRms) : -999.0;
  double finalDc = dc100.empty() ? 0 : dc100.back();
  if (finalDc > 1e-6)  // -120 dBFS
    printf("DC offset at the end: %.1f dBFS\n", 20 * std::log10(finalDc));
  {
    auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
    if (rp->fifoUnderflows)
      printf("WARNING: output FIFO ran dry %lu times\n", rp->fifoUnderflows);
    // a patch / tune change must have been carried out by the end
    if (rp->handledSerial != rp->changeSerial.load() ||
        rp->transition != RdPiano_juceAudioProcessor::Transition::Idle)
      printf("WARNING: patch / tune change still pending at the end "
             "(state %d, muted frames %d, step %d/%d, CPU-B busy %d)\n",
             (int)rp->transition, rp->transitionMutedFrames,
             rp->transitionStepIndex, rp->transitionStepCount,
             (int)rp->mcu->commandsPending());
  }
  if (getenv("HOST_RAWTAIL")) {
    // diagnostic: raw emulator output right after the render (no EQ/chorus/
    // resampler), 0.5 s at the emulator rate
    auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
    double a2 = 0;
    int n2 = 10000;
    for (int i = 0; i < n2; i++) {
      double v = rp->mcu->generate_next_sample(rp->sourceSampleRate.load() == 32000);
      a2 += v * v;
    }
    printf("raw emulator RMS after the tail: %.2f (sample units)\n", std::sqrt(a2 / n2));
    auto *m = rp->mcu;
    printf("  v  lvl dst spd  key flg50 cnt70\n");
    for (int v = 0; v < 16; v++) {
      int lv = 0, dst = 0, spd = 0;
      for (int q = 0; q < 10; q++) {
        auto pt = m->sound_chip.part_state(v, q);
        if ((int)(pt.env_value >> 20) >= lv) {
          lv = pt.env_value >> 20; dst = pt.env_dest; spd = pt.env_speed;
        }
      }
      printf("  %2d %4d %3d  %02X  %3d   %02X    %02X\n", v, lv, dst, spd,
             m->ram[0x30 + v], m->ram[0x50 + v], m->ram[0x70 + v]);
    }
  }
  p->releaseResources();
  if (outPath.isNotEmpty()) {
    float pk = rec.getMagnitude(0, (int)recLen);
    float gain = (normalize && pk > 0) ? juce::Decibels::decibelsToGain(-1.0f) / pk : 1.0f;
    rec.applyGain(0, (int)recLen, gain);
    juce::File of = juce::File::getCurrentWorkingDirectory().getChildFile(outPath);
    of.deleteFile();
    std::unique_ptr<juce::AudioFormat> fmt;
    if (of.hasFileExtension("flac")) fmt = std::make_unique<juce::FlacAudioFormat>();
    else fmt = std::make_unique<juce::WavAudioFormat>();
    std::unique_ptr<juce::OutputStream> os(of.createOutputStream().release());
    std::unique_ptr<juce::AudioFormatWriter> w(
        os ? fmt->createWriterFor(os.get(), rate, 2, 24, {}, 0) : nullptr);
    if (!w) {
      printf("cannot write %s\n", outPath.toRawUTF8());
      return 2;
    }
    os.release();  // owned by the writer now
    w->writeFromAudioSampleBuffer(rec, 0, (int)recLen);
    w.reset();
    printf("wrote %s: %.1f s, peak %.1f dBFS before %s\n", outPath.toRawUTF8(),
           recLen / rate, pk > 0 ? 20 * std::log10(pk) : -999.0,
           normalize ? "normalising to -1 dBFS" : "writing (no gain)");
  }
  if (db > -60) {
    printf("RESULT: HUNG - output still at %.1f dBFS %.1f s after the last "
           "note-off\n", db, tail);
    return 3;
  }
  printf("RESULT: OK - output %.1f dBFS after %.1f s\n", db, tail);
  return 0;
}
