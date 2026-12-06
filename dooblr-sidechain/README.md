# dooblr-sidechain

A sidechain ducker that learns its own settings. JUCE VST3 effect (category "Fx Dynamics"),
plugin code `Dbsc`. Zero latency unless Lookahead is on (then the latency equals the lookahead
and is reported to the host).

Version 0.1.0. Design notes: `design/plugins/dooblr-sidechain.md` and
`design/dooblr-design-system.md` §17 dooblr-sidechain (SC).

## What it does

- **Buses:** stereo (or mono) main in / out plus a **Sidechain** input bus (stereo, mono or
  disabled). In Ableton Live pick the kick track in the device's sidechain source menu.
- **Trigger:** the sidechain, low-passed (Trigger filter, default 200 Hz, so hats and snares in a
  drum bus do not trigger), a fast peak follower, a threshold with 6 dB hysteresis and a 40 ms
  minimum spacing. Or **Host beat**: ducks on the host grid (1/8, 1/4, 1/2, 1 bar) while the
  transport plays, for when no sidechain is routed.
- **Duck:** raised-cosine attack, hold, then a release whose **Curve** morphs linear ->
  exponential (fast first, long tail) -> S-curve (stays down, smooth landing). Release in ms or
  **Sync**ed to a note value (1/32 .. 1/2, dotted and triplet). A retrigger starts the attack
  from wherever the duck is, so there is no jump.
- **Band:** **Full** ducks everything; **Low** ducks only below the **Crossover** (Linkwitz-Riley
  4th order, 40-500 Hz), so the top of a bass or pad stays loud. The two crossover outputs add
  back flat (tested to < 0.05 dB, 20 Hz - 20 kHz). Switching Full / Low crossfades over 20 ms.
- **Depth, Mix, Output**, and **Lookahead** (Off / 1 / 2 / 5 ms).
- **No sidechain:** when the host disables the sidechain bus the header shows **No sidechain**
  and audio passes through untouched; a routed but silent sidechain shows **Sidechain silent**
  after 1.5 s. Host beat with the transport stopped shows **Host beat (stopped)**.

## Learn

Press **Learn** while the track plays. It records 2 / 4 / 8 bars (Learn length, at the host
tempo, up to 24 s) of the sidechain and the main (before ducking), then on a background thread:

1. sets the trigger **threshold** 15 dB under the sidechain's robust peak and finds the hits;
2. measures the hit spacing (and uses the host tempo, else one estimated from the hits), the
   kick's low-end decay (hit-synchronous average, peak to -20 dB) and the main's strongest low
   band (which sets the shortest click-free attack, a tenth of a cycle);
3. splits trigger and main into 10 bands (25 Hz - 8 kHz) in 2 ms hops and simulates the duck for
   each candidate setting with the plug-in's own envelope, crossover shares, mix and lookahead;
4. minimises **cost = audible overlap + goal weight x main loudness lost (dB)**, where audible
   overlap is the time-frequency energy in which the ducked main is within 15 dB of the kick
   (relative to no ducking), and the loudness is K-weighted. Search: release x depth grid, then
   four coordinate passes over curve, hold, attack, release and depth. The release always ends
   before the next hit. **Learn goal** sets the weight: Clean 0.03, Balanced 0.07, Loud 0.16
   per dB.

It then writes attack, hold, release (or the note value when Sync is on), depth, curve and
threshold. Everything stays editable. Rule-based; no trained model or weights.

## Pages

- **Main:** the duck over one beat (trigger envelope, main envelope and the ducked main as
  measured on the last hit, the measured gain, and the curve the settings give, with stage
  markers), the gain-reduction meter, Learn with its progress and result, and Depth, Release,
  Sync + note, Curve, Band.
- **Advanced:** Attack, Hold, Threshold, Trigger filter, Trigger, Beat rate, Crossover, Mix,
  Output, Lookahead, Learn length, Learn goal; the last learn's numbers; and the release scan
  (cost against release, the learned value marked).

Factory presets (header): Default, Tight Kick & Bass, Low-End Only, Sub Clear, Pump 1/4,
Pump 1/8, Gentle Glue, Pad Swell, Voice Space, Beat Pump (no sidechain).

## Build, test and install

```sh
BUILD_DIR=~/dooblr-build/sidechain-build dooblr-sidechain/scripts/build.sh
```

The script configures CMake (JUCE 8.0.15; uses `~/dooblr-build/_deps/juce-src` when present),
builds the VST3, `DooblrSidechainTests` and `DooblrSidechainLoadCheck`, runs the tests, installs
to `/Library/Audio/Plug-Ins/VST3` and runs LoadCheck on the installed bundle (which also checks
the sidechain bus). Set `DOOBLRSIDECHAIN_EDITOR_SNAPSHOT=/path/prefix` when running the tests to
write editor PNGs at 940x600, 1080x660, 2400x1400 and the Advanced page.

## Not in 0.1

Mid / side or per-channel ducking, an external MIDI trigger, a sidechain listen (audition)
switch, a learned EQ-shaped (multi-band) duck, and continuous re-learning are deferred; no
controls are shown for them.
