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


test('collapseTriggers merges onsets within the 10 ms window and keeps the loudest velocity', () => {
  const w = R.windowBeats(120, 10); // 0.02 beats at 120 bpm
  assert.ok(Math.abs(w - 0.02) < 1e-9);
  const hits = R.collapseTriggers([
    n(60, 0, 0.5, 80),
    n(64, 0.01, 0.25, 110),
    n(67, 1, 0.25, 90)
  ], { windowBeats: w, follow: 100 });
  assert.equal(hits.length, 2);
  assert.equal(hits[0].start, 0);
  assert.equal(hits[0].velocity, 110);
  assert.equal(hits[0].count, 2);
  assert.equal(hits[1].start, 1);
});

test('passesFollow and scaleVelocity cover the accent threshold and incoming velocity', () => {
  assert.equal(R.passesFollow(1, 100), true);
  assert.equal(R.passesFollow(40, 50), false); // 40/127 < 0.5
  assert.equal(R.passesFollow(80, 50), true);
  assert.equal(R.scaleVelocity(127, 100), 100);
  assert.equal(R.scaleVelocity(64, 100), 50);
  assert.equal(R.scaleVelocity(0, 100), 1);
});

test('triggerClipNotes plays the voicing at each onset, clips at the next chord, and pairs notes', () => {
  const voicings = [
    { notes: [60, 64, 67] },
    { notes: [62, 65, 69] }
  ];
  const slots = [
    { start: 0, duration: 4, end: 4 },
    { start: 4, duration: 4, end: 8 }
  ];
  const triggers = [
    { start: 0, duration: 0.5, velocity: 127 },
    { start: 1, duration: 0.25, velocity: 80 },
    { start: 3.9, duration: 1, velocity: 100 }, // must clip at 4
    { start: 4, duration: 0.5, velocity: 127 }
  ];
  const notes = R.triggerClipNotes(voicings, slots, triggers, { velocity: 100 });
  assertPaired(notes, slots);
  assert.equal(notes.length, 12); // 4 hits * 3 voices
  notes.filter((x) => x.start_time < 4).forEach((x) => assert.ok([60, 64, 67].indexOf(x.pitch) >= 0));
  notes.filter((x) => x.start_time >= 4).forEach((x) => assert.ok([62, 65, 69].indexOf(x.pitch) >= 0));
  notes.filter((x) => x.start_time >= 3 && x.start_time < 4).forEach((x) => {
    assert.ok(x.start_time + x.duration <= 4 + 1e-6);
  });
});

test('triggerClipNotes with Lead is monophonic (highest pitch)', () => {
  const voicings = [{ notes: [48, 60, 67] }];
  const slots = [{ start: 0, duration: 4, end: 4 }];
  const notes = R.triggerClipNotes(voicings, slots, [{ start: 0, duration: 0.5, velocity: 100 }], { velocity: 100, lead: 1 });
  assert.equal(notes.length, 1);
  assert.equal(notes[0].pitch, 67);
});

function collected(player, evs, bag) {
  (evs || []).forEach((e) => bag.push(e));
  return bag;
}

test('realtime TRIGGER collapses simultaneous onsets and pairs every note-on with one note-off', () => {
  const p = R.createTriggerPlayer({ windowMs: 10 });
  const bag = [];
  collected(p, R.triggerOn(p, 1000, 60, 100, [48, 52, 55]), bag);
  collected(p, R.triggerOn(p, 1005, 64, 80, [48, 52, 55]), bag);
  const ons = bag.filter((e) => e.type === 'on');
  assert.equal(ons.length, 3, 'collapsed to one chord hit');
  collected(p, R.triggerOff(p, 1100, 60), bag);
  assert.equal(bag.filter((e) => e.type === 'off').length, 0, 'group still held');
  collected(p, R.triggerOff(p, 1101, 64), bag);
  const offs = bag.filter((e) => e.type === 'off');
  assert.equal(offs.length, 3);
  assert.deepEqual(DC.plain(R.triggerHeld(p)), []);
});

test('TRIGGER note-offs are paired on chord-change, flush, and a second hit after release', () => {
  function assertBalanced(events) {
    const nOn = events.filter((e) => e.type === 'on').length;
    const nOff = events.filter((e) => e.type === 'off').length;
    assert.equal(nOn, nOff, 'ons ' + nOn + ' offs ' + nOff);
    assert.deepEqual(DC.plain(R.triggerHeld(p)), []);
  }
  var p = R.createTriggerPlayer({ windowMs: 10 });
  var bag = [];
  collected(p, R.triggerOn(p, 0, 60, 100, [48, 52]), bag);
  collected(p, R.triggerChordChange(p), bag);
  assertBalanced(bag);

  p = R.createTriggerPlayer({ windowMs: 10 });
  bag = [];
  collected(p, R.triggerOn(p, 0, 60, 100, [48, 52]), bag);
  collected(p, R.triggerFlush(p), bag);
  assertBalanced(bag);

  p = R.createTriggerPlayer({ windowMs: 10 });
  bag = [];
  collected(p, R.triggerOn(p, 0, 61, 100, [48]), bag);
  collected(p, R.triggerOff(p, 50, 61), bag);
  collected(p, R.triggerOn(p, 80, 62, 90, [50]), bag);
  collected(p, R.triggerOff(p, 120, 62), bag);
  assertBalanced(bag);
});

test('CHANGES change points sit on (accented) onsets, cycle by LENGTH, and fall back when empty', () => {
  const notes = [
    n(60, 0, 0.25, 100),
    n(64, 0.005, 0.25, 90),
    n(60, 2, 0.25, 40),
    n(60, 4, 0.25, 100)
  ];
  const all = R.changeSlotsFromNotes(notes, { lengthBeats: 8, follow: 100, windowBeats: 0.02, chordCount: 4 });
  assert.ok(all && all.slots);
  assert.equal(all.slots.length, 3);
  assert.equal(all.slots[0].start, 0);
  assert.equal(all.slots[0].end, 2);
  assert.equal(all.slots[1].start, 2);
  assert.equal(all.slots[1].chord, 1);
  assert.equal(all.slots[2].chord, 2);
  assert.ok(Math.abs(all.slots[2].end - 8) < 1e-6);

  const quietDropped = R.changeSlotsFromNotes(notes, { lengthBeats: 8, follow: 50, windowBeats: 0.02, chordCount: 4 });
  assert.equal(quietDropped.slots.length, 2, 'FOLLOW 50 drops vel 40');
  assert.ok(quietDropped.slots.every((s) => s.start !== 2));

  assert.equal(R.changeSlotsFromNotes([], { lengthBeats: 8, follow: 100 }), null);
  assert.equal(R.changeSlotsFromNotes(notes, { lengthBeats: 0, follow: 100 }), null);

  const many = [0, 1, 2, 3, 4, 5].map((i) => n(60, i, 0.25, 100));
  const cycled = R.changeSlotsFromNotes(many, { lengthBeats: 8, follow: 100, windowBeats: 0.02, chordCount: 4 });
  assert.equal(cycled.slots.length, 6);
  assert.equal(cycled.slots[4].chord, 0);
  assert.equal(cycled.slots[5].chord, 1);
});

test('CHANGES realtime advances on accepted hits and flushes with paired offs', () => {
  const p = R.createChangesPlayer();
  const bag = [];
  collected(p, R.changesStart(p, [60, 64], 100), bag);
  assert.equal(p.index, 0);
  collected(p, R.changesHit(p, 20, 40, 50, 3, [62, 65], 100), bag); // rejected by threshold
  assert.equal(p.index, 0);
  collected(p, R.changesHit(p, 21, 100, 50, 3, [62, 65], 100), bag);
  assert.equal(p.index, 1);
  collected(p, R.changesHit(p, 25, 100, 50, 3, [62, 65], 100), bag); // within 10ms, ignored
  assert.equal(p.index, 1);
  collected(p, R.changesFlush(p), bag);
  const nOn = bag.filter((e) => e.type === 'on').length;
  const nOff = bag.filter((e) => e.type === 'off').length;
  assert.equal(nOn, nOff);
  assert.equal(p.index, -1);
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

test('engine TRIGGER writes triggered hits and · TRIG in the clip name; default rmode is TRIGGER', () => {
  const triggers = [
    { start: 0, duration: 0.25, velocity: 127 },
    { start: 1, duration: 0.25, velocity: 80 },
    { start: 5, duration: 0.5, velocity: 100 }
  ];
  const settings = { root: 9, mode: 1, length: 4, duration: 1, rhythm: 1, rmode: 1, velocity: 100, seed: 1 };
  const trig = E.build(settings, [], null, { triggers });
  assert.ok(/TRIG/.test(trig.clipName));
  assert.ok(!/COMP/.test(trig.clipName));
  assertPaired(trig.notes, trig.gridSlots || trig.slots);
  const sustain = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 0, seed: 1 }, []);
  assert.ok(!/TRIG/.test(sustain.clipName));
  assert.ok(!/CHG/.test(sustain.clipName));
  assert.ok(trig.notes.length < sustain.notes.length);
  const def = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 1, seed: 1 }, []);
  assert.equal(def.settings.rmode, 1);
  assert.ok(/TRIG/.test(def.clipName));
});

test('engine CHANGES places slots on clip onsets, cycles when hits exceed LENGTH, falls back to bars per chord', () => {
  const change = R.changeSlotsFromNotes([
    n(48, 0, 0.25, 100),
    n(48, 1, 0.25, 90),
    n(48, 2, 0.25, 80),
    n(48, 3, 0.25, 70),
    n(48, 4, 0.25, 100),
    n(48, 5, 0.25, 90)
  ], { lengthBeats: 8, follow: 100, windowBeats: 0.02, chordCount: 4 });
  const built = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 1, rmode: 0, follow: 100, seed: 1 }, [], null, {
    changeSlots: change.slots, lengthBeats: 8
  });
  assert.ok(/CHG/.test(built.clipName));
  assert.equal(built.slots.length, 6);
  assert.equal(built.chords.length, 4);
  assertPaired(built.notes, built.slots);
  // Six change points over an 8-beat clip, cycling 4 chords
  const starts = [...new Set(built.notes.map((x) => +x.start_time))].sort((a, b) => a - b);
  assert.deepEqual(DC.plain(starts), [0, 1, 2, 3, 4, 5]);

  const fallback = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 1, rmode: 0, seed: 1 }, []);
  const sustain = E.build({ root: 9, mode: 1, length: 4, duration: 1, rhythm: 0, seed: 1 }, []);
  assert.equal(fallback.notes.length, sustain.notes.length);
  assert.equal(fallback.slots.length, 4);
});

test('engine defaults add rhythm OFF, rmode TRIGGER, and follow 100 without renaming existing params', () => {
  const o = E.normalize({});
  assert.equal(o.rhythm, 0);
  assert.equal(o.rmode, 1);
  assert.equal(o.follow, 100);
  assert.equal(o.rgrid, 0);
  assert.equal(R.learnBars(o.rlearn), 2);
  assert.equal(o.rlock, 0);
  assert.equal(o.octave, 0);
  assert.equal(o.spice, 35);
  assert.equal(E.DEFAULTS.rmode, 1);
  assert.equal(E.VERSION, '0.11.1');
});


test('triggerFlush releases the exact sounding pitches even if group bookkeeping is cleared', () => {
  const p = R.createTriggerPlayer({ windowMs: 10 });
  const bag = [];
  collected(p, R.triggerOn(p, 0, 60, 100, [60, 64, 79]), bag);
  assert.deepEqual(DC.plain(R.triggerHeld(p)), [60, 64, 79]);
  p.groups = {};
  p.open = {};
  collected(p, R.triggerFlush(p), bag);
  const offs = bag.filter((e) => e.type === 'off').map((e) => e.pitch).sort((a, b) => a - b);
  assert.deepEqual(DC.plain(offs), [60, 64, 79]);
  assert.deepEqual(DC.plain(R.triggerHeld(p)), []);
  const nOn = bag.filter((e) => e.type === 'on').length;
  const nOff = bag.filter((e) => e.type === 'off').length;
  assert.equal(nOn, nOff);
});

test('voicingPitches reads numeric voicing notes and objects, with octave and Lead', () => {
  const build = E.build({ root: 0, mode: 1, length: 2, duration: 1, seed: 1, octave: 0 });
  assert.equal(typeof build.voicings[0].notes[0], 'number');
  const ps = E.voicingPitches(build, 0);
  assert.ok(ps.length >= 2);
  ps.forEach((p) => { assert.ok(Number.isInteger(p) && p >= 0 && p <= 127); });
  const up = E.voicingPitches(E.build({ root: 0, mode: 1, length: 2, duration: 1, seed: 1, octave: 1 }), 0);
  assert.deepEqual(DC.plain(up), DC.plain(ps.map((p) => p + 12)));
  const lead = E.voicingPitches(build, 0, { lead: 1 });
  assert.equal(lead.length, 1);
  assert.equal(lead[0], ps[ps.length - 1]);
  const boxed = { settings: { octave: 0, lead: 0 }, voicings: [{ notes: [{ pitch: 60 }, { pitch: 64 }, { pitch: 67 }] }] };
  assert.deepEqual(DC.plain(E.voicingPitches(boxed, 0)), [60, 64, 67]);
});
