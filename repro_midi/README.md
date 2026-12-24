# Stuck (hung) note reproductions

MIDI files that left notes sounding after every key was released, the fixes,
and the two tools used to find and check them.

## Results (real plugin, `plugin_host.exe`, 128-sample blocks @ 48 kHz)

| File | What it is | Before the fixes | After |
|---|---|---|---|
| `single.mid` | one note, released (control) | silent | silent |
| `dawlegato_ok.mid` | repeated key, note-off before next note-on (control) | silent | silent |
| `retrig50.mid` | key 50 struck twice with no note-off in between, then two note-offs | **hung**, −28.6 dBFS after 3 s | silent |
| `retrig80.mid` | same on key 80 | **hung**, −57.8 dBFS after 3 s | silent |
| `dawlegato.mid` | repeated key, next note-on ordered before the previous note-off on the same tick | hung in the emulator core; in the plugin it depends on the host's event order | silent |
| `plugin_block128_seed1189.mid` | fast 20-note cluster (>16 voices, voice stealing), no pedal, no repeated keys | **hung**, −7.7 dBFS after 3 s (block 128 @ 48 kHz: timing race) | silent |

## Causes and fixes

**A. Same key struck again while still down** (deterministic, 100 %).
The emulator passes MIDI straight to the voice CPU (CPU-B). Its firmware maps
a key to its *latest* voice, so the first note-off releases only the second
voice and the first one keeps its "key down" flag forever. On the real
instrument CPU-A handles MIDI and key state in front of CPU-B; that layer is
not emulated. The same mechanism hit the same key on two MIDI channels.
*Fix* (`Mcu::sendMidiCmd`): per-key count of open note-ons. A note-on for a key
that is down first releases it (re-strike); the key is released at the
note-off of its last note-on; note-offs for keys that are not down are
dropped.

**B. A MIDI command interrupt nested inside a note-on** (timing race).
When a note-on has to reuse a voice that is still sounding, firmware routine
`ZECAB` ($ECAB) fades the voice, enables interrupts (`CLI`) and busy-waits for
the sound chip's end-of-envelope interrupts. The emulator raised the "next
command" interrupt (timer input capture) whenever its byte queue became
non-empty, ignoring the CPU-A/CPU-B handshake, so a following command (e.g. a
note-off) could run *inside* the unfinished note-on and overwrite the shared
"current voice" variables (`$91`, `$B5/$B6`). The note-on then wrote one
voice's sound-chip registers but another voice's envelope-program pointers;
every later end-of-envelope interrupt took the STOP path ($ED00), freezing
each part at its attack peak while the firmware considered the voice free.
*Fix* (`Mcu::execute_run`, `enter_interrupt`, `execute_one`): no new command
is strobed in while CPU-B is inside its command handler. The handler's end is
recognised by the RTI that restores the stack pointer it was entered with.

**C. MIDI lost by the plugin** (`PluginProcessor::processBlock`).
Blocks too small to render (under ~5 samples at 48 kHz) or too large for the
emulator buffer returned early and dropped every MIDI event in them,
note-offs included. Small blocks now render normally (see Timing); a block
larger than announced still delivers its MIDI. Events are also
delivered at their position in the block instead of all at its first sample.

**Timing: up to 12.6 ms of jitter, depending on the host block size.**
`processBlock` rendered `ceil()` emulator frames per block and corrected the
surplus only once it exceeded a quarter block, in one jump; until then the
surplus waited in the resampler, so every note's delay rose and snapped back
(peak-to-peak 0.4 ms at 32-sample blocks, 1.5 ms at 128, 6.3 ms at 512,
12.6 ms at 1024). Unconsumed resampler input was also dropped.
*Fix:* the emulator advances by exactly the host time (fractional frame
position), each MIDI event goes to the emulator frame matching its host
sample, the resampler is fed every frame until all input is consumed, and the
output passes a FIFO primed with a fixed latency that the plugin reports to
the host (71 samples at 48 kHz, about 1.5 ms). Measured afterwards: constant
latency at every block size (32-2048, random sizes, 1-8-sample blocks,
22.05-96 kHz, 20 and 32 kHz patches), jitter 1-4 output samples. Tiny blocks
now render normally. The emulator's own response (0.15 ms to start a note,
about 0.4 ms per extra note of a chord) is the firmware's and is unchanged.

**D. All Notes Off / All Sound Off were ignored** (CC123 / CC120, sent by
DAWs on stop and by panic buttons): held notes kept sounding. Handled now,
along with Reset All Controllers (CC121, releases the sustain pedal).

**E. Notes cut off by needless voice stealing** (continuous sustain pedal).
The plugin turned every CC64 message into a pedal command, so a continuous
pedal (half-pedalling controllers, recorded performances) sent 5-10 identical
commands per pedal change. CPU-B's pedal handlers move voices between its
allocation queues; the repeated commands desynchronised them, and new notes
then took voices that were still sounding (cutting them off) while other
voices were free. Present in the original code too. In the MAESTRO test
pieces this happened hundreds to over a thousand times per piece (Mozart
K. 330: 813, Debussy: 1,719); with the fix 0-38.
*Fix* (`Mcu::sendMidiCmd`, `Mcu::read_byte`): a pedal command is sent only
when the pedal state changes. A program change makes CPU-B forget the pedal,
so the pedal state is re-sent after one if the pedal is still down.

## Other bugs fixed on the way

* MIDI program change sent the firmware a program number whose patch data
  is 0xFF filler in the plugin's params-ROM image. Voices were programmed with
  garbage and the sound chip emulation read past its wave tables, which
  **crashed the host**. Program change now re-selects the loaded patch, and the
  sound chip keeps wave addresses inside its 128 K tables.
* The sound chip skipped any part whose envelope was at 0 with destination 0,
  even one that had just reached 0 and still had to raise its end interrupt.
  An interrupt cleared by another write was then lost for good, and the
  firmware counted such voices as active forever. Seen in 40/40 fuzz runs
  before, 0/40 after.
* Loud chords clipped inside the chorus: its model is a 24-bit fixed-point
  DSP with a x4 stage, and the plugin fed it with no headroom (input
  `sample << 5`, output `>> 6`). Now `<< 4` / `>> 5` for the chorus and the
  phaser: same overall level (chorus off: bit-identical), output changes by
  71-86 dB below the music otherwise, and no clipping left in any test
  render (Chopin "Revolutionary": 115 clipped samples before). The remaining
  one-step clamps in the chorus LFO at the extreme of its sweep are harmless.
* `prepareToPlay` sized the emulator buffer with an inverted ratio: below
  ~32 kHz host rate every block was skipped and the plugin was silent. It also
  leaked its buffers on every call, and the resamplers were never freed.
* Real-time thread: `printf` calls, and the mid-EQ filter coefficients
  allocated on every block (now set in `prepareToPlay`). A host block larger
  than announced is no longer processed past the buffers.
* `sourceSampleRate` written by the UI thread is now atomic and read once per
  block.
* Sound chip: 3 × 128 KB of ROM unscrambling buffers on the stack (risk of a
  stack overflow on host threads) moved to the heap; voice registers start
  initialised.
* SDL test app (`librdpiano/test/standalone.cpp`, not built here): MIDI was
  pushed into the emulator queue from the main thread while the audio
  callback consumed it, a data race that can lose note-offs. The output
  sample was also wrapped to 16 bits instead of clamped, and the main loop
  spun a core at 100 %.

`Mcu::cycle_accurate` (off by default) runs the CPU for its real cycle budget
per sample instead of a fixed instruction count. It made no difference in the
tests, so the plugin keeps the original timing.

## Tools

`librdpiano/test/stuck_notes.cpp`: headless harness around the emulator core,
with white-box access to voices and firmware RAM.

```
clang++ -O2 -std=c++17 -I librdpiano/include librdpiano/src/mcu.cpp ^
  librdpiano/src/sound_chip.cpp librdpiano/test/stuck_notes.cpp -o stuck_notes.exe
stuck_notes list                         # built-in scenarios (27)
stuck_notes all --roms roms [--patch N]  # run all of them
stuck_notes midi repro_midi\retrig50.mid --roms roms
stuck_notes fuzz --roms roms --dense --block 128 --runs 300
stuck_notes fuzz --roms roms --wild --host-events --exact --runs 300
stuck_notes fuzz ... --seed N --runs 1 --minimize --save-mid out.mid
stuck_notes fuzz ... --seed N --runs 1 --trace-voice V --trace-from T
```

The default mode reproduces the original plugin's MIDI delivery (every event
of a host block at the block's first sample); `--exact` delivers each event at
its own sample, as the fixed plugin does. `--wild` adds all 128 keys, all 16
channels, note-off as velocity-0 note-on, overlapping same-key notes,
continuous pedal sweeps, CC120/CC123, program changes and ignored controllers.
`--host-events` adds plugin resets, patch switches and master-tune changes in
mid-performance. Each run also counts nested MIDI-command interrupts (cause B)
and silent voices the firmware still counts as active. Build with
`-DORIG_CORE` against the upstream sources to compare.

## Building

* VST3 + standalone: `sh rdpiano_juce/build/build-win.sh` (as on CI).
* VST2 as well (local only, needs the Steinberg VST2 SDK):
  `VST2_SDK=/path/to/VST2_SDK sh rdpiano_juce/build/build-win-vst2.sh`.
  It derives a VST2-enabled copy of the project in `rdpiano_juce/vst2_local`
  (gitignored), so the committed project and CI stay VST2-free.

`rdpiano_juce/Tests/plugin_host.cpp`: a console host for the real plugin
processor (links the Release `rdpiano_juce.lib` from `build/build-win.sh`).
Build it with `rdpiano_juce/Tests/build_plugin_host.bat`, then run
`plugin_host <file.mid> [--block N] [--rate N] [--tail S] [--program N]
[--varblock] [--tiny] [--seed N] [--out F.flac|F.wav] [--normalize]
[--set "Param Name=value"] [--lift-pedal]`. Exit code 3 means a hung note.
`--out` renders the performance to a 24-bit file through the real plugin;
`--lift-pedal` lifts the sustain pedal after the last note, for recordings
that end with the pedal held (which otherwise rings on, correctly).

The harness option `--plugin` replays with the fixed plugin's exact block
timing, for comparing harness and plugin runs.
