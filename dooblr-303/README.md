# dooblr-303

A monophonic acid bass synthesizer with a 16-step sequencer, voiced after the classic early-80s
sequenced bass line synth and drawn in the dooblr suite look. JUCE VST3 instrument (category "Instrument Synth"), plugin
code `Db33`, MIDI in, stereo out (the mono voice on both channels), zero latency.

Version 0.1.1. Design notes: `design/plugins/dooblr-303.md` and
`design/dooblr-design-system.md` §17 dooblr-303 (D3).

No original maker names, logos or model wording appear anywhere (tested over every UI string).
The schematics and panel photo used as reference are third-party material and are **not** in
this repo (`.gitignore` blocks images and audio in this folder).

## Sound engine (`Source/DSP`)

| Block | Model |
|---|---|
| VCO | Phase-accumulator saw through an exact exponential converter (440 Hz * 2^((note + tune - 69) / 12)), PolyBLEP band-limited. Square derived like the transistor waveshaper: a PolyBLEP pulse with a sloping top (12 % of the saw added) and asymmetric rounded edges (one-pole slew, 12 us rise / 5 us fall). Waveform switch crossfades over 5 ms. Tuning +-12 st. |
| VCF | `Ladder.h`: 4-pole coupled diode / transistor ladder as a linear state space (each stage loaded by the next, bottom cap 0.018 uF vs 0.033 uF, so stage 0 is 1.83x faster), trapezoidal (zero-delay feedback) solve per sample, prewarped at the resonant frequency. Resonance feedback through a 20 Hz coupling high-pass, tanh at the ladder input (Filter Drive). Cut Off Freq = the resonant frequency. Result: ~18 dB/oct above the resonance, a much softer knee than the ideal 4-pole ladder, self-oscillation only at the top of Resonance and not at very low cutoffs. |
| MEG | Instant (0.3 ms) attack, exponential decay; Decay = time to 10 %, 200 ms .. 2 s. Accent forces the 200 ms minimum. Env Mod adds up to +4 oct at the peak and lowers the base cutoff by 0.8 oct, as the original's Env Mod pot does. |
| Accent | MEG-shaped accent CV. Into the filter through the accent sweep capacitor (charges in 25 ms, discharges in 220 ms, so consecutive accents build up); Resonance sets how much goes through the cap vs direct (the pot's second gang). VCA boost up to +6 dB. |
| VEG / VCA | 1 ms attack from wherever the level is (no reset, no click), fixed 3 s decay (to 10 %), 3 ms gate-off release. |
| Slide | RC glide of the pitch CV, constant time: Slide Time (default 60 ms) = time to 95 % of any interval. Slid notes do not retrigger the envelopes. |
| Output | 7 Hz coupling high-pass, Volume, then a safety knee above 0.7 that never reaches -0.3 dBFS. |

Oversampling 1x / 2x (default) / 4x on the Advanced page, decimated with JUCE's polyphase IIR
half-band filter. Reported latency is 0; the IIR decimator delays onsets by about 1 sample at 2x
(measured in the tests).

## Playing it

- **MIDI mode** (Mode switch at MIDI): monophonic, last-note priority. Overlapping notes slide
  (legato, no envelope retrigger); releasing the top key returns to the held one. Velocity at or
  above Accent Threshold (Advanced, default 100) accents the note. With "MIDI slide pedal" on
  (Advanced), CC 65 >= 64 makes every note slide.
- **Sequencer mode** (Mode switch at SEQ): plays the selected pattern (Pattern switch, 8 slots) in
  16ths. While the host transport plays it follows the host tempo and position to the sample;
  with the host stopped, Run / Stop free-runs it at the Tempo knob. MIDI notes still play too.

## Window

Resizable 940x600 .. 2400x1400, default 1080x660, in the suite look (design system section 17):
a 60 px header (title and version, Main / Advanced, presets, Output); the Main page is a SOUND
panel (Waveform, Tuning, Cutoff, Resonance, Env Mod, Decay, Accent), a PLAYBACK panel (Mode,
Tempo, Transpose) and the SEQUENCER panel (Pattern 1-8, the step strip, transport and step keys,
chromatic keys). Advanced: FEEL (Accent Threshold, Slide Time, Filter Drive, Swing, Gate Length),
VOICE AND INPUT (Oversampling, MIDI slide pedal) and PATTERN (length). Hover any control for its
name; double-click a knob to reset it and hold Shift to adjust finely.

## Editing patterns

The step strip shows the 16 steps of the selected pattern: pitch, octave (Down / Up), accent,
slide and time (note / tie / rest). Click a column to select a step; drag or scroll the pitch row
to change the pitch; click the octave / accent / slide / time rows to toggle or cycle them.

The keys under the strip work on the selected step: a chromatic key writes that pitch (and plays
it while held; the key matching the step's pitch is lit); Down / Up / Accent / Slide toggle the
step's flags (lit when set); the Time key cycles note / tie / rest; Back and Write / Next move the
selection. Transpose - / + (in the PLAYBACK panel) transposes the sequencer by semitones; Clear
empties the selected pattern; Run / Stop starts the free clock; Pattern length is on the Advanced
page. Patterns are saved with the session.

A slide flag on a step holds the gate into the next step and glides into it if it is a note. A tie
extends the previous note. Unslid notes close the gate after Gate Length (Advanced, default 50 %).

## Presets

16 programs: 10 "Line" presets (sound + an original acid pattern written into the selected
pattern slot) and 6 "Sound" presets (sound only). A fresh instance has the first 8 lines in
slots 1-8.

## Build, test, install

```sh
./scripts/build.sh   # configure, build, run the tests, install to /Library/Audio/Plug-Ins/VST3, LoadCheck
```

Build directory `~/dooblr-build/303-build` (outside Dropbox). JUCE 8.0.15 from
`~/dooblr-build/_deps/juce-src` when present. `DOOBLR303_EDITOR_SNAPSHOT=/path/prefix` writes
editor PNGs from the tests; `DOOBLR303_DEMO=/path/file.wav` renders an 8-bar demo.
