# Roland SA synthesis: a technical guide

What Roland's Structured Adaptive (SA) synthesis in the MKS-20, RD-1000 and MK-80 actually does. Everything here is derived from the CPU-B firmware (RD200_B, MK80_B), the IC18 parameter ROMs, the silicon-derived chip emulation in this repository, and measurements of notes played through it. Roland's own 1986 descriptions are compared near the end. December 2026.

## Summary

SA synthesis is group-additive resynthesis. Each note is the sum of 10 independent components, and each component has its own multi-segment envelope. A component is one of three kinds:

- a sine at one harmonic's exact frequency;
- a looped, band-limited waveform that carries a group of neighbouring harmonics;
- a short one-shot attack sample.

The 10 components are redefined every 3 to 4 keys, and velocity changes each component's envelope separately. So the answer to "unique envelopes on harmonics?" is yes, but on bands of harmonics rather than every one. The low harmonics often do get one each; transients are added as samples.

- **Per note:** a voice plays 10 parts at once, from a 16-voice chip that runs 160 parts in all.
- **Per part:** a pitch, a 2048-sample block of wave ROM played looped or once, and an envelope the voice CPU steps through segment by segment.
- **Per key zone:** a patch has 19 to 25 zones, each with its own choice of the 10 components (see [How a note is assembled](#how-a-note-is-assembled)).
- **Per velocity:** the firmware blends each envelope step between a soft and a hard version. Higher bands gain far more than the fundamental: from velocity 30 to 127, the fundamental rises 20 dB and harmonics 31 to 38 rise 58 dB.
- **Memory:** one sound set's wave ROM is 64 blocks of 2048 samples (131,072 samples), about 6.5 s at 20 kHz. A patch uses 1 to 28 of those blocks.

![Envelope level of each of the 10 parts of MKS-20 Piano 1 C4 over 3 s: low bands swell late, high bands peak early and fade](sa_c4_part_envelopes.svg)

## The hardware: two CPUs, two ROMs, one sound chip

The musical knowledge sits in the firmware and the IC18 tables. The chip is a fast, fixed player of 160 independent parts.

![SA hardware: CPU-A sends commands to the CPU-B firmware, which reads IC18 and writes the SA chip's registers; the chip reads the wave ROM and raises segment-end interrupts; inside each part: log pitch, phase and loop, interpolated sample and delta, envelope added in the log domain, exponential, then summed](sa_hardware.svg)

CPU-A reads the panel and MIDI and sends short commands. CPU-B, an HD6303-family CPU running about 100 cycles per output sample at 20 kHz, turns each note-on into register writes from IC18. It then answers the chip's end-of-segment interrupts with the next envelope step. The chip mixes all parts digitally; a patch at 32 kHz trades polyphony for bandwidth, limiting the instrument to 10 voices.

## The wave ROM and how a part plays it

A part is a looping or one-shot playback of one 2048-sample block, at a pitch set in a logarithmic register. The chip has no filters, no FM and no per-part mixing controls beyond the envelope.

**Sample format.** The three 128 KB ROMs (IC5, IC6, IC7) decode to 131,072 samples. Each holds a 14-bit logarithmic magnitude and a sign, plus a 9-bit logarithmic delta to the next sample and its sign (`decode_wave_rom` in [sound_chip.cpp](../librdpiano/src/sound_chip.cpp)).

**Addressing.** The block register (8 bits, 64 blocks in use) selects 2048 samples. Bits 9 to 19 of a 24-bit phase accumulator give the position inside it.

**Pitch.** A 16-bit register: 4 bits of octave and 12 bits of fraction, so 4096 steps per octave (0.29 cent). Two ROM-derived tables turn it into the phase increment. The E-Piano tables confirm the scale: parts an octave apart differ by exactly 0x1000, and a third harmonic sits at +0x195C (log2 3 × 4096).

**Loop length.** The loop register L sets how far the position wraps back:

- **L = 16** loops the whole block (16 × 128 = 2048 positions).
- **L from 17 to about 34** loops a period longer than the block. The extra (L − 16) × 128 positions play as silence, which lets the data set the loop's period apart from the block's length.
- **L = 0xFF** plays the block once. Past its end the part is held at full attenuation (phase bits 20 to 23 set), so it works as a one-shot.

**Interpolation.** Four fraction bits of the phase select a logarithmic weight from a 16-entry table. The chip adds that weight to the delta, so after conversion the part outputs sample + fraction × delta.

**Gain without multipliers.** Envelope attenuation is added to the logarithmic sample and delta before an exponential table converts them to linear. Every gain in the chip is therefore an addition. Wikipedia's MKS-20 article notes that this exponential waveform storage reappeared in the D-50 and MT-32.

**What the blocks contain** (measured by playing parts alone):

- Block 00 is a pure sine: harmonics 2 to 5 measure 83 to 93 dB below the fundamental.
- Other blocks are either a single cycle with a few harmonics, a multi-cycle stretch of one harmonic band, or an attack transient.
- The multi-cycle blocks keep a recording's inharmonicity. Piano 1 C4 part 4 holds about 14 periods per block, with partials at 10.20, 11.26 and 12.24 × f0 rather than exact multiples.

## Envelopes

The chip runs one straight envelope segment per part. The firmware strings segments together, so a part's envelope can have any number of stages.

**Level.** A 28-bit accumulator whose top 8 bits are the level (0 to 255), about 0.38 dB per step, so roughly 96 dB of range.

**Segment registers.**

- **Target:** the level the segment ends at.
- **Rate:** a 7-bit index into an exponential table of increments (about ×2 every 8 steps, a 2^16 span), with bit 7 for falling.

The level is logarithmic, so a constant rate is a straight line in dB: attacks and decays are exponential in amplitude.

**Stepping.** When a part reaches its target, the chip raises an interrupt naming the voice and part. The CPU-B handler ($ED1A in RD200_B) reads the next 6-byte entry of that part's chain in IC18 and writes the new target and rate. A chain ends at a zero entry; a part whose chain has ended is counted free.

**Velocity.** Each chain entry stores two targets and two rates. Routine $EB16 blends the targets by one velocity weight and the rates by another, each as (w × hard + (256 − w) × soft) / 256. The weights come from the patch's 255-entry velocity table, through one of 16 scaling curves in the CPU-B ROM chosen per part.

**Release.** At note-off the firmware writes a release segment. Its rate comes from a release table in CPU-B ROM plus a per-part base in IC18. The MK-80 firmware also adds its Punch setting here.

**What the data does with it.** In Piano 1 at C4, the low-harmonic parts have 8 or 9 segments, the high bands 2 to 7, and the attack samples 1 or 2. Velocity mostly moves targets. Part 3's first peak is target 0x50 soft against 0xB4 hard, about 38 dB apart, while its rate changes only from 0x6C to 0x79.

## How a note is assembled

A note-on is a table lookup, not a computation. CPU-B reads the key's row from the patch in IC18, writes 10 parts' registers, and from then on only answers end-of-segment interrupts.

1. **Key to row.** The firmware stores the key as key − 15, indexing 99 rows (keys 15 to 113). The MK-80 firmware corrupts voices outside that range, which is why the plugin limits it to A0 to C8.
2. **Row.** 21 bytes: a zone number and 10 exact pitches, one per part. Detuning, stretch and inharmonicity are baked into these pitches note by note.
3. **Zone.** 70 bytes, 7 per part: loop length, wave block, envelope chain pointer, scaling curve, and release base. A patch has 19 to 25 zones, mostly 3 or 4 keys wide (Piano 1: 25).
4. **Velocity.** The patch's velocity table turns the key velocity into the two blend weights used by every envelope step.
5. **Writes.** The firmware silences the voice, writes the 10 pitches, blocks and loops, then each part's first envelope segment, and finally the voice's key-on flags.

The decoded IC18 rows match the chip registers byte for byte, checked at keys 36, 60 and 84.

**One note, part by part.** MKS-20 Piano 1, C4 (261.6 Hz), velocity 100, each part played alone:

| Part | Kind | Content (× f0) | Block, loop | Envelope peak | Segments | Level re note |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | sine | fundamental | 00, 16 | 247 at 101 ms | 8 | −0.3 dB |
| 1 | single-cycle loop | harmonics 1–4 | 02, 17 | 243 at 33 ms | 9 | −5.6 dB |
| 2 | single-cycle loop | 2–6 | 03, 21 | 236 at 11 ms | 9 | −12.9 dB |
| 3 | single-cycle loop | 6–9 | 06, 20 | 228 at 9 ms | 8 | −18.0 dB |
| 4 | multi-cycle loop | 10–15, inharmonic | 18, 16 | 215 at 8 ms | 7 | −25.0 dB |
| 5 | multi-cycle loop | 16–24 | 19, 16 | 200 at 7 ms | 4 | −31.8 dB |
| 6 | multi-cycle loop | 25–35 | 16, 16 | 198 at 8 ms | 2 | −34.7 dB |
| 7 | multi-cycle loop | 31–38 | 17, 16 | 192 at 8 ms | 2 | −38.1 dB |
| 8 | one-shot sample | attack, partials near 1–4 | 1B, FF | 231 at 1 ms | 2 | −21.2 dB |
| 9 | one-shot sample | low thump below f0 | 1C, FF | 196 at 2 ms | 1 | −36.5 dB |

Blocks and loops in hex. Envelope peak in level steps (about 0.38 dB each).

**Other registers get other structures.**

- **C2:** all 10 parts are harmonic bands, reaching about 130 × f0, with no one-shot.
- **C6:** parts 0 to 5 are sines on single harmonics in near-unison pairs. The fundamental plays at pitch registers 8C09 and 8C0E, 1.5 cents apart, so the pair beats like two strings. Two more parts carry harmonics 5 to 9, and one is an attack sample.

**Across the 16 patches**, as shares of the 990 part slots (99 rows × 10 parts):

| Patch | Rate | Zones | Sine | Looped band | One-shot | Unused | Blocks used |
| --- | --- | --- | --- | --- | --- | --- | --- |
| MKS-20 Piano 1 | 20 kHz | 25 | 30% | 58% | 10% | 3% | 24 |
| MKS-20 Piano 2 | 20 kHz | 24 | 24% | 55% | 14% | 6% | 24 |
| MKS-20 Piano 3 | 20 kHz | 25 | 29% | 59% | 6% | 6% | 28 |
| MKS-20 Harpsichord | 32 kHz | 24 | 28% | 65% | 6% | 1% | 25 |
| MKS-20 Clavi | 32 kHz | 22 | 19% | 64% | 5% | 12% | 16 |
| MKS-20 Vibraphone | 20 kHz | 22 | 91% | 0% | 5% | 4% | 2 |
| MKS-20 E-Piano 1 | 20 kHz | 24 | 43% | 35% | 12% | 10% | 18 |
| MKS-20 E-Piano 2 | 32 kHz | 19 | 63% | 21% | 0% | 16% | 5 |
| MK-80 Classic | 20 kHz | 22 | 54% | 26% | 10% | 11% | 12 |
| MK-80 Special | 20 kHz | 22 | 49% | 29% | 11% | 11% | 13 |
| MK-80 Blend | 20 kHz | 24 | 44% | 35% | 12% | 10% | 17 |
| MK-80 Contemporary | 32 kHz | 19 | 56% | 35% | 0% | 9% | 6 |
| MK-80 A. Piano 1 | 20 kHz | 25 | 30% | 57% | 12% | 1% | 26 |
| MK-80 A. Piano 2 | 20 kHz | 25 | 31% | 59% | 6% | 4% | 28 |
| MK-80 Clavi | 32 kHz | 22 | 19% | 65% | 5% | 11% | 17 |
| MK-80 Vibraphone | 20 kHz | 22 | 94% | 0% | 0% | 6% | 1 |

"Sine" is block 00 looped whole; "unused" means the chain pointer points outside IC18, so the part stays silent. The 32 kHz patches limit the instrument to 10 voices instead of 16. The vibraphones are almost pure additive sine synthesis. The pianos lean on looped bands, and the electric pianos sit between.

## What "structured" and "adaptive" plausibly mean

Roland never defined the two words in the 1986 coverage we found. The data supports one reading of each, offered here as interpretation.

**Structured.** Each sound is broken into a fixed structure of up to 10 components per note: attack samples, bands of harmonics, and single sine partials. The structure is chosen per zone: bands and a transient in the middle, single partials and beating pairs at the top, wide bands reaching about 130 × f0 at the bottom. That is a model of the sound's structure, not a recording of it.

**Adaptive.** The structure and its parameters change with the playing:

- with the key, through new components every 3 or 4 keys and an exact pitch row for every key;
- with velocity, through a separate envelope blend for each component, which changes the spectrum and not just the level.

**Against Roland's claims.**

- **The analysis.** The 1986 reviews say Roland analysed every key of several grand pianos at 128 velocities and put the harmonic and velocity relationships onto a custom VLSI chip. The firmware shows where those relationships live: in the IC18 tables and the CPU-B velocity curves. The chip is a generic 160-part player with no knowledge of pianos.
- **The zones.** Wikipedia, quoting Sound On Sound, says more than 30 keyboard zones. IC18 has 19 to 25 zone records per patch, but every key also has its own pitch row, so the variation is finer than the zone count suggests.
- **"Not a sample."** Roland and the reviewers said SA was not sampling. That is true of the sustained sound, which is built from sines and short loops with synthetic envelopes. It is not true of the attacks: up to 3 of a note's 10 parts are one-shot samples (Piano 1 C4's two last 0.19 and 0.23 s).

## Compared with other techniques

SA is closest to group-additive synthesis plus attack samples. It differs from sampling in what is stored, and from FM and LA in having no modulation between components.

| Technique (example) | What is stored | How time-variation is made | Similarity to SA |
| --- | --- | --- | --- |
| Additive, sine partials (Kawai K5, Synclavier partial timbres) | an amplitude and frequency envelope per partial | one envelope per sine | SA's sine parts are exactly this; the vibraphones are almost purely additive |
| Group additive (research technique, around 1989) | one fixed waveform per group of harmonics | one envelope per group | the closest match: SA's band loops are groups, each with its own envelope |
| Multisampling and PCM (Kurzweil K250, Technics PCM) | whole recordings per key and velocity layer, looped at the end | one envelope over the whole sample | SA stores about 6.5 s of audio per sound set, not minutes, and builds the sustain synthetically |
| Wavetable (PPG Wave) | single-cycle frames | stepping or crossfading through frames | SA's single-cycle loops resemble frames, but they are summed in parallel rather than played in sequence |
| FM (Yamaha DX7, PF70/PF80) | operator ratios and envelopes | frequency modulation between operators | none: SA parts never modulate one another |
| LA (Roland D-50, 1987) | PCM attack samples plus synthesized sustain | attack sample, then synth partials with filters | the same idea of a sampled attack over a synthetic body; the D-50 adds filters and a structure per partial pair |
| Resynthesis in general | an analysis of a recording into components and envelopes | playback of the analysis | SA is analysis-based: its pitches carry recorded inharmonicity and detuning |

**What SA does not have.** There is no filter, no oscillator sync, no per-part pan, and no modulation between parts. The RD-1000 firmware has no pitch modulation (no vibrato or bend). The MK-80 firmware adds stretch tuning, and an auto pitch bend at the attack, by rewriting pitch registers.

**The economics.** A sound set needs 384 KB of wave ROM (three 128 KB chips) plus a share of the 128 KB parameter ROM. The 1986 Electronics & Music Maker review called SA relatively undemanding of memory, against the sampled and PCM pianos of the day. The example instruments in the table are from general knowledge, not from this project's sources.

## What this means for rdpiano

The sound lives in data, not in the chip. That decides what the project can change safely and what it must keep exact.

- **The chip is generic.** The emulated chip knows nothing about pianos. New or edited sounds can be made by writing IC18 tables: zones, pitch rows, block and loop choices, and envelope chains. That needs no change to the emulation. The limit is the wave ROM: existing blocks plus the sine.
- **Envelope stepping depends on the firmware's timing.** Each segment change is an interrupt that CPU-B must service. That is why the CPU-B emulation, its interrupt handling and the command handshake matter to the sound, and why the stuck-note bugs lived there.
- **The MK-80 tone controls act on bands.** Tightness, Body and Brightness change the envelope targets of the low, middle and high part groups, weighted per patch, note and part. They are the band structure exposed as knobs. An editor could expose the same thing per band for every patch.
- **Velocity response is table-driven.** A different touch curve means swapping or bending the velocity table and scaling curves. The MK-80 firmware already has 8 velocity curves that the plugin does not expose yet.
- **Replay after a patch change** uses the envelope's level scale (about 0.38 dB per step) to match a held note's loudness. That is the same scale as everywhere in this guide.
- **Fidelity limits are inherent.** Parts are summed at 20 or 32 kHz with linear interpolation and no anti-alias filtering. High bands reach close to Nyquist (C2's top band is centred near 6.8 kHz). Some grit is part of the original sound, not an emulation fault.

## Sources and confidence

| Claim | Evidence | Confidence |
| --- | --- | --- |
| Part playback, loop, interpolation, log-domain gain | the chip emulation, derived from the silicon ([sound_chip.cpp](../librdpiano/src/sound_chip.cpp)) | high |
| IC18 layout: rows, zones, chains | IC18 decoded and matched byte for byte to the chip registers at keys 36, 60 and 84 | high |
| What each part contains | each part rendered alone through the firmware and analysed (C2, C4, C6 on Piano 1; velocities 30, 80, 127) | high for those notes |
| Part-type shares across patches | every zone record of all 16 patches classified by block, loop and chain | high |
| Envelope stepping and velocity blend | CPU-B routines $ED1A and $EB16 in RD200_B, plus the annotated disassembly | high for the blend; medium for the exact weight curves |
| What "structured" and "adaptive" mean | interpretation of the data; Roland did not define them | low |

- This repository: the emulation ([librdpiano](../librdpiano)), the firmware and ROMs ([roms](../roms)) and the disassemblies ([re_stuff/disasm](../re_stuff/disasm)). The probe programs used for the measurements are not part of the repository.
- [Annotated CPU-B disassemblies](https://github.com/afiorletta/rdpiano/tree/static/re_stuff/claude_rom) by the upstream author, on afiorletta's `static` branch. They were checked against the ROMs where this guide relies on them.
- [Structured Sound: Roland RD1000 Piano](https://www.muzines.co.uk/articles/structured-sound/1825), Electronics & Music Maker, September 1986: the analysis story and Roland's rejection of sampling.
- [Roland RD1000 Piano](https://www.muzines.co.uk/articles/roland-rd1000-piano/11095), International Musician, August 1986: 128 touch levels per key; details withheld by Roland.
- [Roland MKS-20](https://en.wikipedia.org/wiki/Roland_MKS-20), Wikipedia: the zone count (quoting Sound On Sound), the additive comparison, and the D-50 / MT-32 lineage.
