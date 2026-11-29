# dooblr-mellotron

A tape-replay sample keyboard. JUCE VST3 instrument (category "Instrument Sampler"), plugin code
`Dbml`, MIDI in, stereo out (the voices are mono, as on the original instrument). Zero latency.

Version 0.1.0. Design notes: `design/plugins/dooblr-mellotron.md` and
`design/dooblr-design-system.md` §17 dooblr-mellotron (MT).

## Samples (not in this repo)

The plug-in plays a local sample library that is **never committed** (third-party audio; its
terms forbid redistributing the files). `.gitignore` blocks `*.wav` / `*.aif*` in this folder.

The library is a folder named **`dooblr-mellotron Samples`** holding one folder per instrument,
each with one WAV per key named by note (`A#2-1.wav`, `Bb3.wav`, `G2.wav`; C4 = MIDI 60). The
plug-in looks for it, in order:

1. next to the plug-in bundle (`<folder of dooblr-mellotron.vst3>/dooblr-mellotron Samples`);
2. `/Library/Audio/Plug-Ins/VST3/dooblr-mellotron Samples`;
3. `~/Library/Audio/Plug-Ins/VST3/dooblr-mellotron Samples`;
4. `~/Library/Application Support/dooblr/mellotron/Samples`.

It never reads from Downloads. Reinstalling the bundle does not touch the sibling folder. If
nothing is found, the Main page shows **Sample library not found**, the folders it searched and
a **Rescan** button; notes are silent until the library is found (no crash).

Instruments (append-only list; the display name is what the UI shows):

| # | Name | Library folder |
|---|---|---|
| 0 | Strings A | `M300A` |
| 1 | Strings B | `M300B` |
| 2 | Violins | `MK2 Violins` |
| 3 | String Section (default) | `String Section` |
| 4 | Cello | `Cello` |
| 5 | Flute | `MK2 Flute` |
| 6 | Woodwinds | `Woodwinds` |
| 7 | Brass A | `M300 Brass` |
| 8 | Brass B | `MK2 Brass` |
| 9 | Choir | `Choir` |

## Playing

- **Instrument picker:** ten tiles plus previous / next. The choice is the automatable
  `instrument` parameter and is saved with the session.
- **Seamless switching:** every instrument is decoded into memory by a background thread (the
  selected one first, then the rest; about 221 MB for the full library, 16-bit, shared by every
  instance in the process). A voice keeps the instrument it started on, so changing instruments
  while notes are held never cuts or changes them; new notes use the new one. With **Held notes
  on switch = Crossfade** (Advanced) the held notes instead crossfade (40 ms, equal power) into
  the new instrument at the same tape position. While a just-selected instrument is still loading
  (only right after the plug-in opens), new notes keep the previous one.
- **Keys:** each key plays its own sample; keys up to 12 semitones beyond the sampled range are
  repitched from the nearest sample (4-point Hermite). A note lasts as long as its tape (the
  samples are 6-8.2 s); the end fades over 30 ms. Retriggering a sounding key restarts the tape
  (the old playback fades in 8 ms).
- **Polyphony:** 35 voices; the 36th steals the oldest released (else oldest held) voice with a
  6 ms fade. Pitch bend (range on Advanced), sustain pedal, all notes off / all sound off.

## Controls

| Page | Control | Range (default) |
|---|---|---|
| Main | Instrument | 10 choices (String Section) |
| Main | Tone | Dark (2-pole low-pass 20 kHz -> 600 Hz) .. Flat .. Bright (+9 dB shelf at 3 kHz) (Flat) |
| Main | Attack | 1 ms .. 2 s (4 ms) |
| Main | Release | 10 ms .. 5 s (250 ms) |
| Main | Volume | -inf .. +6 dB (0 dB) |
| Advanced | Velocity | 0 .. 100 % (50 %) |
| Advanced | Bend range | 0 .. 12 st (2) |
| Advanced | Octave | -2 .. +2 (0) |
| Advanced | Fine tune | -50 .. +50 ct (0) |
| Advanced | Wow & flutter | 0 .. 100 % (15 %): wow +-8 ct at 0.55 Hz, flutter +-3 ct at 6.6 Hz, drift +-4 ct at full depth |
| Advanced | Saturation | 0 .. 100 % (10 %): tanh soft saturation |
| Advanced | Held notes on switch | Keep / Crossfade (Keep) |

Each voice is mixed at -14 dBFS for a full-scale sample; an always-on output safety knee above
-1 dBFS keeps the output under 0 dBFS.

## Build, test, install

```sh
dooblr-mellotron/scripts/build.sh   # build dir ~/dooblr-build/mellotron-build
```

Builds the VST3, runs `DooblrMellotronTests` (synthesised sine libraries; the real-library smoke
test runs only when the library is installed and is skipped otherwise), installs to
`/Library/Audio/Plug-Ins/VST3/dooblr-mellotron.vst3` and runs `DooblrMellotronLoadCheck
--expect-audio` on the installed bundle (fails if it cannot find the library).
