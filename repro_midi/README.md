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

`Mcu::cycle_accurate` runs the CPU for its real cycle budget per sample (100
cycles of the 2 MHz HD63701 per 20 kHz sample) instead of the original fixed
count of 100 instructions, which ran the firmware 3 to 5 times too fast for
the sound chip. It is the default since 2.0.1: with the original timing the
firmware's fade before a voice steal (routine ZECAB) timed out after about
0.3 ms, so steals of loud voices clicked; with the real timing it lasts 0.8
to 4 ms (Schubert Op. 90 No. 3 on E-Piano 1: 57 sharp discontinuities in the
raw output before, 6 after, for the same 2,000 steals). The MK-80 firmware's
timer, which counts CPU cycles, now also keeps real time against the audio.
`stuck_notes --fast-cpu` selects the original timing.

## Real-time safety and transitions

Ideas taken from the claudiodevia fork (GPL-3, as this project), reimplemented
here:

* **No allocation on the audio thread.** The command queue to CPU-B was a
  `std::queue`, which allocates as it grows; it is now a fixed 4 K ring buffer
  (`command_queue.h`). A note that does not fit is dropped whole rather than
  split. `plugin_host` counts allocations inside `processBlock`: 0 in every
  test.
* **Patch and master-tune changes no longer run on the UI thread.**
  `setCurrentProgram` decoded the patch's ROMs while holding the emulator lock
  (the audio thread waited for it), and `setMasterTune` ran 200 emulator
  samples from the UI thread. Every patch is now decoded once at startup;
  changes are requests that the audio thread applies: 10 ms fade-out, switch
  (pointer swap, firmware commands with their 5 ms pauses), 15 ms fade-in.
  A program select makes CPU-B drop every voice; before, held notes were
  simply cut. Now the keys still down and the notes held by the sustain
  pedal are struck again on the new patch if they are still audible, with
  the velocity whose attack matches the level they had decayed to (from the
  sound chip's envelope level: about 0.38 dB per step, and a velocity-127
  attack peaks near the same level on every patch), never louder than it was
  struck. A note replayed less than 50-80 ms earlier keeps its replay
  velocity (its attack may not have risen yet), so switches in quick
  succession neither drop nor ratchet notes. Measured: the level 60 ms after
  a switch is within -4..+7 dB of the level just before it (the patches
  themselves differ that much), and keys held through 40 patch changes 4 ms
  apart keep sounding. A switch to another emulator rate
  waits until the output (chorus tail included) is silent, as it restarts
  the resamplers.
* **Chorus and phaser fade in and out over 10 ms**, and an effect is cleared
  when switched back on: while off it is not run, so its delay lines still
  held the sound from when it was last on and replayed it.
* **Volume is smoothed** (20 ms) and applied at the output, so automation no
  longer steps (zipper noise).
* `Mcu::reset()` empties the command queue: bytes left from before a reset
  reached a firmware with no record of them.

Measured with `rdpiano_juce/Tests/transitions.py` (patch changes with keys
held and with the pedal, master tune, effect and volume switches, 40 patch
changes 4 ms apart): no step in any fade or switch is sharper than the music
around it, held and pedal-held notes continue on the new patch, and nothing
is left sounding. With no changes during a performance the output matches
the previous version (correlation 0.9998; it differs only at startup, by
the queue reset).

### Master tune

CPU-B's tune command (handler at `$E18E`) takes two 7-bit bytes forming a
13-bit two's complement number n and adds 2n to every voice's pitch, in units
of 1/8192 octave (0.146 cents). The RD-1000's panel CPU (CPU-A) sends
(knob position - 15) * 8 for its 32-position knob: -17.6 to +18.8 cents
around 442 Hz. The MKS-20 manual specifies A = 438 to 446 Hz in 0.1 Hz steps.

The plugin encoded negative values wrongly (`0x48 + x` instead of a two's
complement), so flat tuning made no sense: -max was -36.3 cents, -half -7.0
cents, against +17.6 / +9.4 cents sharp. Master tune now follows the MKS-20:
442 Hz at 0, 438.0 to 446.0 Hz in 0.1 Hz steps (the editor shows the value),
each step converted exactly to pitch units. Measured on A3: 446.00 Hz at +max
(+15.6 cents), 437.98 Hz at -max (-15.8 cents), every step within 0.1 cents
of its target (the firmware's resolution is 0.29 cents).

### Phaser DC offset

The phaser model settles to a fixed DC offset after any input instead of
returning to 0: its program adds a constant to the output sum and its
all-pass sections truncate in a feedback loop, so with no input the state
sticks (a static dead band, not an oscillation: about -65 dBFS on its own
scale, -55 dBFS at the plugin output). The DSP it emulates does the same; its
output is AC-coupled. The phaser output now goes through a 2nd-order DC
blocker (`Source/DCBlocker.hpp`, Tittelbach-Helmrich), 2 Hz at the 20 kHz
emulator rate (3.2 Hz at 32 kHz): under 0.001 dB at A0 (27.5 Hz), group delay
0.6 ms at A0 (1 ms at 32 kHz), 0.15 ms at A1 and under 0.06 ms from 110 Hz
up. The rest of the signal path is untouched.

That offset also broke patch changes in the first version of the
transitions above: with the phaser on after playing, a patch change waited
for an output silence that never came, and the plugin stayed muted. The
silence check is now made before the phaser, `transitions.py` has a case for
it, and `plugin_host` warns if a patch or tune change is still pending at the
end of a run. `plugin_host` also no longer counts DC as a hung note and
reports it separately.

## More from the instrument and other forks

* **Sostenuto (CC66) and soft pedal (CC67).** The RD-1000 firmware the
  plugin runs has both (commands 6F/60 and 7F/70, which its panel CPU sends
  on state changes, like the sustain pedal); the plugin only passed the
  sustain pedal on. Sostenuto marks the voices whose keys are down when it is
  pressed; the soft pedal makes note-ons use the soft half of the patch's
  velocity table (about 3.4 dB quieter). Both are sent only on state changes,
  the soft pedal is re-sent after a program select (which clears it), and a
  patch change replays sostenuto-held notes with the pedal re-applied to just
  those. CC120 / CC121 release them. Found through afiorletta's
  reverse-engineering notes, checked in our disassemblies.
* **MIDI program change** selects the patch: programs 0-15 are the 16
  patches (higher numbers wrap), with the same fade as any patch change; of a
  burst only the last applies. Note that many MIDI files start with a program
  change (General MIDI numbering), which now switches the patch.
* **Automation of the plugin's own controls.** Buttons, the volume slider and
  the dial (in its chorus / tremolo / phaser modes) now tell the host when a
  move starts and ends, so touch / latch automation records them.
* **Level Patches** (parameter, off by default): brings every patch down to
  the loudness of the quietest (MKS-20 Harpsichord), with trims of 0 to
  -8.2 dB measured as K-weighted loudness of a fixed phrase (chorus on and
  off give the same differences: the chorus adds about 4.3 dB to every patch).
  Attenuation only, so it never adds level.
* **Sound-regression test** (`librdpiano/test/golden.cpp`, run in CI): fixed
  MIDI through the emulator, chorus and phaser (21 cases: all patches, pedals,
  tune, phaser, patch changes with replay, MK-80 firmware and tone settings);
  any change to the output changes a hash in `librdpiano/test/golden.txt`. Same hashes from clang (-O0, -O2) and
  MSVC. After an intended change: `golden --roms roms --update
  librdpiano/test/golden.txt`.

## MK-80 patches on the MK-80's own firmware

The plugin used to play the eight MK-80 patches through the RD-1000's CPU-B
firmware. They now run on the MK-80's own CPU-B firmware (`roms/MK80_B.bin`,
16 KB), which adds the instrument's tone controls.

* **Emulator.** The 16 KB ROM sits at C000 (the 8 KB ones at E000). Its
  command handler is the RD-200's, moved (the CPU-A bus is read at C2D3 /
  C306 / C310), and it uses the HD6301's output-compare timer interrupt
  (vector FFF4, about 750 Hz) for auto-release, auto bend and an envelope
  tick, so the free-running counter, OCR and OCF are now emulated (only for
  this firmware: the RD-1000 path and its golden hashes are unchanged). `Mcu`
  holds both firmwares; switching between an RD-1000 and an MK-80 patch boots
  the other one inside the usual silent patch transition and replays the held
  keys. The MK-80 firmware gets the whole IC18 ROM with its own program table
  (select 0x30 + program): its tone shaping, stretch and release rules depend
  on the program number. The table matches the plugin's eight offsets.
* **Same sound by default.** With its power-on settings the MK-80 firmware
  sounds like the RD-1000 firmware on these patches (level and decay within
  0.1 dB). Master tune scales the same.
* **Tone controls** (host parameters, 0-32 as on the instrument's panel; on
  the panel: press MK-80 again on an MK-80 patch to step through them, turn
  the dial). What each does, from the disassembly and measurements:
  * *Punch* (default 8, the firmware's power-on value): added to the release
    rate of all ten partials when a key is released or struck again, so it
    sets how fast the damper cuts the note. Each +8 roughly doubles the
    release speed: on Classic C4, 80 ms after release the note is 10 dB down
    at 0, 18 dB at 8, 35 dB at 16 and gone at 32. It does not touch the
    attack or the dynamics (no compression or expansion): it makes repeated
    and staccato notes crisper.
  * *Tightness*, *Body*, *Brightness* (default 0): raise the envelope levels
    of the bass, middle and treble partials, weighted per patch, note and
    partial by tables in the ROM (Tightness 32: about +4 to +12 dB, louder
    and longer; Body: fuller low harmonics; Brightness: a small lift of the
    treble attack). The firmware treats them as signed, but negative values
    behave erratically, so the panel's 0-32 is used.
  * *Stretch* (Off, 1, 2): the firmware's stretch tunings (its modes 2 and 3
    are the same). Setting 1 on Classic: bass about 6 cents flat, top 3 cents
    sharp; 2: bass about 18 cents flat.
* **Not available on MK-80 patches.** The soft pedal (the MK-80 firmware has
  no soft-pedal command; sending one would crash it) and notes outside the
  88 keys A0-C8 (its note tables stop there; keys beyond corrupt voices, so
  they are counted but not sent, and still play after switching to an
  RD-1000 patch).
* **Unknowns.** The MK-80's panel CPU (CPU-A) ROM is not available, so how
  it scales the panel values and the factory settings per patch are not
  known: the defaults here are the CPU-B firmware's power-on values. The
  firmware's auto bend (attack pitch slide), velocity curves and pitch-bend
  handling are not exposed yet. Annotated disassembly: afiorletta/rdpiano
  branch `static`, `re_stuff/claude_rom/MK80_B.asm` (by the upstream author).

## Tools

`librdpiano/test/stuck_notes.cpp`: headless harness around the emulator core,
with white-box access to voices and firmware RAM.

```
clang++ -O2 -std=c++17 -I librdpiano/include librdpiano/src/mcu.cpp ^
  librdpiano/src/sound_chip.cpp librdpiano/test/stuck_notes.cpp -o stuck_notes.exe
stuck_notes list                         # built-in scenarios (29)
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
continuous pedal sweeps, sostenuto and soft pedal, CC120/CC123, program
changes and ignored controllers.
`--host-events` adds plugin resets, patch switches and master-tune changes in
mid-performance (modelled on the plugin before patch and tune changes moved
to the audio thread; `plugin_host --at` drives the current ones). Each run
also counts nested MIDI-command interrupts (cause B) and silent voices the
firmware still counts as active. Build with `-DORIG_CORE` against the
upstream sources to compare.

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
[--set "Param Name=value"] [--lift-pedal] [--at T ACTION]`. Exit code 3
means a hung note. `--out` renders the performance to a 24-bit file through
the real plugin; `--lift-pedal` lifts the sustain pedal after the last note,
for recordings that end with the pedal held (which otherwise rings on,
correctly). `--ignore-program-change` drops the file's program changes (they select the
patch). `--at T program=N`, `--at T tune=V` and `--at T "Param Name=v"`
change the patch, master tune or a parameter at T seconds (repeatable). It
also reports how many memory allocations happened inside `processBlock`
and the patch active at the end. `HOST_GESTURES=1` drives the editor's
controls and counts the automation gestures a host would receive.

`rdpiano_juce/Tests/transitions.py HOST OUTDIR` renders patch, tune, effect
and volume changes through `plugin_host` and measures clicks, continuity and
hung notes (needs numpy).

The harness option `--plugin` replays with the fixed plugin's exact block
timing, for comparing harness and plugin runs.
