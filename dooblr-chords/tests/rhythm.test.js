'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { loadEngine } = require('./load-engine');
const DC = loadEngine();
const R = DC.rhythm;
const E = DC.engine;

function n(pitch, start, duration, velocity, extra) {
  return Object.assign({ pitch, start_time: start, duration, velocity: velocity == null ? 100 : velocity, mute: 0 }, extra || {});
}

function assertPaired(notes, slots) {
  assert.ok(notes && notes.length, 'expected notes');
  const byPitch = {};
  notes.forEach((note) => {
    assert.ok(note.duration > 0, 'duration');
    assert.ok(note.velocity >= 1 && note.velocity <= 127);
    const end = note.start_time + note.duration;
    if (slots) {
      const slot = slots[note.chord];
      if (slot) {
        const slotEnd = slot.end != null ? slot.end : slot.start + slot.duration;
        assert.ok(end <= slotEnd + 1e-6, 'hit crosses chord boundary ' + end + ' > ' + slotEnd);
        assert.ok(note.start_time >= slot.start - 1e-6, 'hit starts before slot');
      }
    }
    if (!byPitch[note.pitch]) { byPitch[note.pitch] = []; }
    byPitch[note.pitch].push(note);
  });
  Object.keys(byPitch).forEach((p) => {
    const list = byPitch[p].slice().sort((a, b) => a.start_time - b.start_time);
    for (let i = 1; i < list.length; i++) {
      const prevEnd = list[i - 1].start_time + list[i - 1].duration;
      assert.ok(prevEnd <= list[i].start_time + 1e-6, 'overlap on pitch ' + p + ': ' + prevEnd + ' > ' + list[i].start_time);
    }
  });
}

test('extractPattern quantizes to the grid and collapses simultaneous notes', () => {
  const pat = R.extractPattern([
    n(60, 0.03, 0.4, 80),
    n(64, 0.04, 0.5, 100),
    n(67, 0.02, 0.2, 60),
    n(72, 1.0, 0.25, 90),
    n(48, 2.0, 1.0, 110)
  ], { gridBeats: 0.25, lengthBeats: 4 });
  assert.equal(pat.empty, false);
  assert.equal(pat.hits.length, 3);
  assert.equal(pat.hits[0].start, 0);
  assert.equal(pat.hits[0].count, 3);
  assert.equal(pat.hits[0].velocity, 100);
  assert.equal(pat.hits[0].duration, 0.5);
  assert.equal(pat.hits[1].start, 1);
  assert.equal(pat.hits[2].start, 2);
  assert.ok(pat.hits[0].accent >= pat.hits[1].accent, 'simultaneous + longer + louder is more accented');
});

test('extractPattern ignores muted notes and empty input is empty', () => {
  assert.equal(R.extractPattern([], { lengthBeats: 4 }).empty, true);
  const pat = R.extractPattern([n(60, 0, 1, 100, { mute: 1 })], { lengthBeats: 4 });
  assert.equal(pat.empty, true);
});

test('followHits: 0 is empty, 100 keeps every hit exactly, mid drops quiet hits and blends length', () => {
  const raw = R.extractPattern([
    n(60, 0, 0.25, 127),
    n(61, 0, 0.25, 127),
    n(62, 1, 0.25, 40),
    n(64, 2, 0.25, 127)
  ], { gridBeats: 0.25, lengthBeats: 4 });
  const off = R.followHits(raw, 0);
  assert.equal(off.empty, true);
  const exact = R.followHits(raw, 100);
  assert.equal(exact.hits.length, 3);
  exact.hits.forEach((h, i) => assert.ok(Math.abs(h.duration - raw.hits[i].duration) < 1e-6));
  const mid = R.followHits(raw, 50);
  assert.ok(mid.hits.length <= exact.hits.length);
  assert.ok(mid.hits.length >= 1);
  // The loud downbeats should survive; the quiet one may not.
  assert.ok(mid.hits.some((h) => h.start === 0));
  mid.hits.forEach((h) => {
    const src = raw.hits.filter((x) => x.start === h.start)[0];
    assert.ok(h.duration + 1e-9 >= src.duration);
  });
});

test('applyComp re-attacks the current voicing, clips at chord changes, and pairs ons with offs', () => {
  const voicings = [
    { notes: [60, 64, 67] },
    { notes: [62, 65, 69] }
  ];
  const slots = [
    { start: 0, duration: 4, end: 4 },
    { start: 4, duration: 4, end: 8 }
  ];
  const pat = R.extractPattern([
    n(48, 0, 0.25, 100),
    n(48, 1, 0.25, 80),
    n(48, 2, 0.25, 80),
    n(48, 3, 0.25, 80)
  ], { gridBeats: 0.25, lengthBeats: 4 });
  const notes = R.applyComp(voicings, slots, pat, { follow: 100, velocity: 100 });
  assertPaired(notes, slots);
  // 4 hits × 2 chords × 3 voices
  assert.equal(notes.length, 24);
  // First chord only uses first voicing
  notes.filter((x) => x.start_time < 4).forEach((x) => assert.ok([60, 64, 67].indexOf(x.pitch) >= 0));
  notes.filter((x) => x.start_time >= 4).forEach((x) => assert.ok([62, 65, 69].indexOf(x.pitch) >= 0));
  // A hit near the end of a chord cannot spill into the next chord
  notes.filter((x) => x.start_time >= 3 && x.start_time < 4).forEach((x) => {
    assert.ok(x.start_time + x.duration <= 4 + 1e-6);
  });
});

test('applyComp loops the pattern in phase with bars over a longer progression', () => {
  const voicings = [{ notes: [60] }, { notes: [62] }, { notes: [64] }, { notes: [65] }];
  const slots = [0, 1, 2, 3].map((i) => ({ start: i * 4, duration: 4, end: (i + 1) * 4 }));
  const pat = R.extractPattern([n(48, 0, 0.5, 100), n(48, 2, 0.5, 80)], { gridBeats: 0.25, lengthBeats: 4 });
  const notes = R.applyComp(voicings, slots, pat, { follow: 100, velocity: 110 });
  assertPaired(notes, slots);
  // Two hits per 4-beat bar, four bars
  assert.equal(notes.length, 8);
  const starts = notes.map((x) => +x.start_time);
  assert.deepEqual(DC.plain(starts), [0, 2, 4, 6, 8, 10, 12, 14]);
});

test('applyComp returns null when the pattern is empty so the caller can keep sustain', () => {
  const voicings = [{ notes: [60, 64] }];
  const slots = [{ start: 0, duration: 4, end: 4 }];
  assert.equal(R.applyComp(voicings, slots, R.emptyPattern(4), { follow: 100, velocity: 100 }), null);
  assert.equal(R.applyComp(voicings, slots, R.extractPattern([n(60, 0, 1, 100)], { lengthBeats: 4 }), { follow: 0, velocity: 100 }), null);
});

test('LIVE learn buffer is a rolling window and rlock freezes it', () => {
  const buf = R.createLearn({ bars: 2, barBeats: 4 });
  // A 1/4-note pattern starting at beat 0
  [0, 1, 2, 3, 4, 5, 6, 7, 8, 9].forEach((t) => {
    R.learnNote(buf, 60, 100, t);
    R.learnNote(buf, 60, 0, t + 0.25);
  });
  const snap = R.learnSnapshot(buf, 10);
  assert.equal(snap.lengthBeats, 8);
  // Window is beats 2..10, shifted to 0..8 — onsets at 2,3,4,5,6,7,8,9 -> 0..7
  const pat = R.extractPattern(snap.notes, { gridBeats: 0.25, lengthBeats: snap.lengthBeats });
  assert.ok(pat.hits.length >= 7);
  assert.ok(pat.hits[0].start < 1);

  buf.locked = true;
  const before = R.patternId(pat);
  R.learnNote(buf, 72, 127, 10);
  R.learnNote(buf, 72, 0, 10.25);
  const snap2 = R.learnSnapshot(buf, 10);
  const pat2 = R.extractPattern(snap2.notes, { gridBeats: 0.25, lengthBeats: snap2.lengthBeats });
  assert.equal(R.patternId(pat2), before);
  assert.ok(!snap2.notes.some((x) => x.pitch === 72));
});

test('engine build with COMP writes comped notes and · COMP in the clip name; follow 0 is sustain', () => {
  const pat = R.extractPattern([n(48, 0, 0.25, 100), n(48, 1, 0.25, 80), n(48, 2, 0.25, 80), n(48, 3, 0.25, 80)], { lengthBeats: 4, gridBeats: 0.25 });
  const settings = { root: 9, mode: 1, length: 4, duration: 1, rhythm: 1, follow: 100, seed: 1 };
  const comped = E.build(settings, [], null, { pattern: pat });
  assert.ok(/COMP/.test(comped.clipName));
  assertPaired(comped.notes, comped.slots);
  // Sustain would be 1 hit × 4 chords × ~3 notes; comp has 4 hits per bar
  const sustain = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 0, seed: 1 }, []);
  assert.ok(!/COMP/.test(sustain.clipName));
  assert.ok(comped.notes.length > sustain.notes.length);
  const off = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 1, follow: 0, seed: 1 }, [], null, { pattern: pat });
  assert.ok(/COMP/.test(off.clipName), 'name still says COMP when the mode is on');
  assert.equal(off.notes.length, sustain.notes.length);
});

test('engine defaults add rhythm OFF and follow 100 without renaming existing params', () => {
  const o = E.normalize({});
  assert.equal(o.rhythm, 0);
  assert.equal(o.follow, 100);
  assert.equal(o.rgrid, 0);
  assert.equal(R.learnBars(o.rlearn), 2);
  assert.equal(o.rlock, 0);
  assert.equal(o.octave, 0);
  assert.equal(o.spice, 35);
});
