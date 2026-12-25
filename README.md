# Changes in this fork

This fork of [giulioz/rdpiano](https://github.com/giulioz/rdpiano) fixes bugs and adds features to the plugin. The main changes:

- **No more stuck notes.** Repeated keys, fast voice stealing and small or odd host block sizes no longer leave notes hanging.
- **Sample-accurate MIDI timing** with a constant latency reported to the host. Before, the timing jitter depended on block size and reached 12 ms.
- **Real-time safe.** MIDI goes through a lock-free queue, and the audio thread no longer locks or allocates.
- **Smooth changes.** Patch, tune, effect and volume changes fade instead of clicking, and held notes keep sounding through a patch change.
- **Phaser DC offset removed** with a DC blocker on the phaser output.
- **Master tune matches the MKS-20:** 438–446 Hz in 0.1 Hz steps, centred on 442 Hz.
- **6 dB more headroom** in the chorus and phaser, so loud chords no longer clip.
- **Sostenuto (CC66) and soft (CC67) pedals.**
- **MIDI program change** selects patches 0–15.
- **Host automation** of the volume and dial controls records properly.
- **Optional patch levelling** ("Level Patches", off by default) evens out loudness across the 16 patches.
- **MK-80 patches run on the MK-80's own firmware**, with its Punch, Tightness, Body, Brightness and Stretch controls.
- **Lower CPU load.** The sound chip's emulation, about three quarters of the work, uses SIMD: SSE2 or AVX2 (chosen at run time) on x86, where it runs 2–4.5 times faster, and Neon on ARM. The output is identical to the plain C++ version.
- **Tests:** a stuck-note harness, and a sound-regression test that runs in CI.

Details are in [repro_midi/README.md](repro_midi/README.md). How SA synthesis works, derived from the firmware and ROMs: [docs/sa_synthesis.md](docs/sa_synthesis.md). The download links below are for the original project's builds, which don't include these changes.

# IMPORTANT NOTE

This project is staying here for archival purposes, since it documents how the original chips work with silicon traces and verilog code.

The actual audio plugin, though, is gonna be moved soon to the [Gearmulator project](https://github.com/dsp56300/gearmulator).

# RdPiano [![RdPiano](https://github.com/giulioz/rdpiano/actions/workflows/main.yml/badge.svg)](https://github.com/giulioz/rdpiano/actions/workflows/main.yml)

RdPiano accurately emulates SA-synthesis digital pianos, such as the Roland MKS-20, RD1000 and the Rhodes MK-80 electric piano.
It simulates the CPU-B board reused in different models, emulating the CPU and the custom chips. The emulation of the custom chips is derived from silicon analysis.
It also approximates the BBD chorus and tremolo effect, albeit less accurately than the digital emulation.

![UI](docs/ui_screenshot.png)

**Demo video:** [https://www.youtube.com/watch?v=7w0uvZ-OZ7U](https://www.youtube.com/watch?v=7w0uvZ-OZ7U)

[![Youtube demo](https://img.youtube.com/vi/7w0uvZ-OZ7U/hqdefault.jpg)](https://www.youtube.com/watch?v=7w0uvZ-OZ7U)

## Plugin downloads

- [MacOS AU](https://github.com/giulioz/rdpiano/releases/download/latest/rdpiano_juce.component.macOS.zip)
- [MacOS VSTi](https://github.com/giulioz/rdpiano/releases/download/latest/rdpiano_juce.vst3.macOS.zip)
- [MacOS Standalone](https://github.com/giulioz/rdpiano/releases/download/latest/rdpiano_juce.app.macOS.zip)
- [Windows VSTi](https://github.com/giulioz/rdpiano/releases/download/latest/rdpiano_juce.vst3)
- [Windows Standalone](https://github.com/giulioz/rdpiano/releases/download/latest/rdpiano_juce.exe)

**NOTE (Windows)**: If you are having troubles with Windows 10, it's possible you need to install the [Visual C++ 2022 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170#latest-microsoft-visual-c-redistributable-version).

**NOTE (MacOS)**: If you are having troubles with MacOS, it's possible your operating system is blocking the plugin because it's coming from an unregister developer. You can allow this plugin by running this command on a terminal:

```sudo xattr -rd com.apple.quarantine /Users/<yourusername>/Library/Audio/Plug-Ins/Components/RRV10.component```

More info on this guide: https://www.osirisguitar.com/2020/04/01/how-to-make-unsigned-vsts-work-in-macos-catalina/

## Content

- **rdpiano_juce**: a plugin (VSTi/AU) version of the emulator, to be used with DAWs
- **librdpiano**: a dependency-free version of the emulator, to be used as a library in other software, also builds a test standalone app with SDL
- **re_stuff**: tooling used during the reverse engineering process, mostly for educational purposes

## Building

- Clone the repository
- Download [Projucer](https://juce.com/download/)
- Open with Projucer rdpiano_juce/rdpiano_juce.jucer
- Generate the version you need (Visual Studio for Windows, iOS, MacOS, Linux Makefile)
- use your IDE of choice (Visual Studio/XCode) or `make` to build

## Acknowledgements

- 6800 CPU emulation code taken from [MAME](https://github.com/mamedev/mame)
- [InfoSecDJ](https://siliconpr0n.org/archive/doku.php?id=infosecdj:start), [Furrtek](http://furrtek.free.fr/), Jotego, Skutis and others for the help with silicon RE
- [Sean Costello](https://valhalladsp.com/) for the [info](https://gearspace.com/board/showpost.php?p=9200326&postcount=18) on how to implement the chorus effect
- Dominic Mazzoni for the audio resample library
- [probonopd](https://github.com/probonopd) for the CI pipelines for building the JUCE plugin
