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
//   plugin_host --compare a b   loudness and similarity of two audio files
//               (HOST_CONTOUR=1 lists 100 ms windows that differ by > 6 dB)
//
// Exit code 3 = sound still present after the tail (hung note).
// HOST_VERBOSE=1 prints every MIDI event fed to the plugin; HOST_RAWTAIL=1
// prints the emulator's raw output level and voice table after the tail.

// Diagnostic access to the emulator's internals (voice state); the class
// layout is unchanged, only this file sees the members as public.
#define _ALLOW_KEYWORD_MACROS
#include <queue>
#include <cstdio>
#define private public
#include "../../librdpiano/include/mcu.h"
#undef private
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
  bool varblock = false, tiny = false, normalize = false, liftPedal = false;
  juce::String outPath;
  juce::StringArray sets;
  unsigned seed = 1;
  for (int i = 2; i < argc; i++) {
    juce::String a(argv[i]);
    if (a == "--varblock") { varblock = true; continue; }
    if (a == "--tiny") { tiny = true; continue; }
    if (a == "--normalize") { normalize = true; continue; }
    if (a == "--lift-pedal") { liftPedal = true; continue; }
    if (i + 1 >= argc) break;
    if (a == "--block") block = atoi(argv[++i]);
    else if (a == "--rate") rate = atof(argv[++i]);
    else if (a == "--tail") tail = atof(argv[++i]);
    else if (a == "--program") program = atoi(argv[++i]);
    else if (a == "--seed") seed = (unsigned)atoi(argv[++i]);
    else if (a == "--out") outPath = argv[++i];
    else if (a == "--set") sets.add(argv[++i]);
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
  for (int t = 0; t < mf.getNumTracks(); t++)
    seq.addSequence(*mf.getTrack(t), 0.0);
  // NB: no updateMatchedPairs() - it would insert note-offs between
  // overlapping note-ons of the same key and hide that case.

  std::unique_ptr<juce::AudioProcessor> p(createPluginFilter());
  p->setPlayConfigDetails(2, 2, rate, block);
  p->prepareToPlay(rate, block);
  if (program) p->setCurrentProgram(program);
  printf("reported latency: %d samples (%.3f ms)\n", p->getLatencySamples(),
         p->getLatencySamples() * 1000.0 / rate);
  for (auto &kv : sets) {
    bool found = false;
    for (auto *prm : p->getParameters())
      if (prm->getName(64) == kv.upToFirstOccurrenceOf("=", false, false)) {
        prm->setValueNotifyingHost(kv.fromFirstOccurrenceOf("=", false, false).getFloatValue());
        found = true;
      }
    if (!found) printf("no parameter %s\n", kv.toRawUTF8());
  }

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
  std::vector<double> rms100;  // RMS per 100 ms after last event
  double acc = 0;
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
      if (!e->message.isMetaEvent())
        midi.addEvent(e->message, (int)juce::jlimit<int64_t>(0, n - 1, s - pos));
      idx++;
    }
    sub.clear();
    p->processBlock(sub, midi);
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
  {
    auto *rp = static_cast<RdPiano_juceAudioProcessor *>(p.get());
    if (rp->fifoUnderflows)
      printf("WARNING: output FIFO ran dry %lu times\n", rp->fifoUnderflows);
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
        auto &pt = m->sound_chip.m_parts[v][q];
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
