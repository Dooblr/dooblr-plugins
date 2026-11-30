'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { loadEngine } = require('./load-engine');
const DC = loadEngine();
const E = DC.engine, S = DC.scheduler, P = DC.protocol;

function baseSettings(extra) {
  const s = {
    root: 0, mode: 1, length: 4, duration: 1, color: 35, chromatic: 10,
    register: 60, spread: 25, bass: 1, velocity: 100, humanize: 0, seed: 1,
    notes: 3, octave: 0
  };
  if (extra) { Object.keys(extra).forEach((k) => { s[k] = extra[k]; }); }
  return s;
}

function pitches(build) {
  return build.notes.map((n) => n.pitch);
}

function pcs(notes) {
  return notes.map((n) => ((n.pitch % 12) + 12) % 12);
}

test('octave tab converts to -2..+2 and normalize clamps', () => {
  assert.equal(E.octaveFromTab(0), -2);
  assert.equal(E.octaveFromTab(2), 0);
  assert.equal(E.octaveFromTab(4), 2);
  assert.equal(E.tabFromOctave(0), 2);
  assert.equal(E.tabFromOctave(2), 4);
  assert.equal(E.tabFromOctave(-2), 0);
  assert.equal(E.normalize({}).octave, 0);
  assert.equal(E.normalize({ octave: 9 }).octave, 2);
  assert.equal(E.normalize({ octave: -9 }).octave, -2);
  assert.equal(E.DEFAULTS.octave, 0);
});

test('CLIP notes shift by whole octaves and keep pitch classes', () => {
  const zero = E.build(baseSettings({ octave: 0 }), []);
  const up = E.build(baseSettings({ octave: 1 }), []);
  const down = E.build(baseSettings({ octave: -1 }), []);
  const up2 = E.build(baseSettings({ octave: 2 }), []);
  assert.equal(zero.notes.length, up.notes.length);
  assert.equal(zero.notes.length, down.notes.length);
  zero.notes.forEach((n, i) => {
    assert.equal(up.notes[i].pitch, n.pitch + 12);
    assert.equal(down.notes[i].pitch, n.pitch - 12);
    assert.equal(up2.notes[i].pitch, n.pitch + 24);
    assert.equal(up.notes[i].start_time, n.start_time);
    assert.equal(up.notes[i].duration, n.duration);
  });
  assert.deepEqual(pcs(up.notes), pcs(zero.notes));
  assert.deepEqual(pcs(down.notes), pcs(zero.notes));
  // Voicings stay at register so the harmony bus is unchanged.
  assert.deepEqual(up.voicings.map((v) => v.notes), zero.voicings.map((v) => v.notes));
});

test('clip names stay stable at octave 0 and gain a suffix otherwise', () => {
  assert.equal(E.clipName(baseSettings()), 'C min \u00B7 4 \u00B7 TRI \u00B7 Col35 Chr10');
  assert.equal(E.clipName(baseSettings({ octave: 1 })), 'C min \u00B7 4 \u00B7 TRI \u00B7 Col35 Chr10 \u00B7 +1');
  assert.equal(E.clipName(baseSettings({ octave: -2 })), 'C min \u00B7 4 \u00B7 TRI \u00B7 Col35 Chr10 \u00B7 -2');
});

test('octave clamps every note to MIDI 0..127, including extremes', () => {
  const hi = E.build(baseSettings({ octave: 2, register: 72, spread: 100, color: 100, length: 16 }), []);
  const lo = E.build(baseSettings({ octave: -2, register: 36, spread: 0, bass: 1, length: 16 }), []);
  hi.notes.concat(lo.notes).forEach((n) => {
    assert.ok(Number.isInteger(n.pitch) && n.pitch >= 0 && n.pitch <= 127, 'pitch ' + n.pitch);
  });
  // A synthetic high note is forced into range.
  const clamped = E.transposeMidiNotes([{ pitch: 120, start_time: 0, duration: 1, velocity: 100, mute: 0 }], 2);
  assert.equal(clamped[0].pitch, 127);
  const low = E.transposeMidiNotes([{ pitch: 5, start_time: 0, duration: 1, velocity: 100, mute: 0 }], -2);
  assert.equal(low[0].pitch, 0);
});

test('Lead notes are transposed too', () => {
  const a = E.build(baseSettings({ lead: 1, octave: 0, humanize: 0 }), []);
  const b = E.build(baseSettings({ lead: 1, octave: 1, humanize: 0 }), []);
  assert.ok(a.notes.length > 0);
  assert.equal(a.notes.length, b.notes.length);
  a.notes.forEach((n, i) => assert.equal(b.notes[i].pitch, n.pitch + 12));
});

test('harmony broadcast pitch classes and bassMidi ignore octave (receivers stay correct)', () => {
  const a = E.build(baseSettings({ octave: 0 }), []);
  const b = E.build(baseSettings({ octave: 2 }), []);
  const pa = P.fromBuild(a, { playing: false, channel: 0 });
  const pb = P.fromBuild(b, { playing: false, channel: 0 });
  assert.deepEqual(pb.chord, pa.chord);
  assert.equal(pb.bass, pa.bass);
  assert.equal(pb.bassMidi, pa.bassMidi);
  assert.equal(pb.root, pa.root);
  assert.equal(P.identity(pa), P.identity(pb));
});

test('LIVE applies octave at the next chord; mid-chord notes are not retuned; offs match ons', () => {
  const a = E.build(baseSettings({ octave: 0, humanize: 0, seed: 2, notes: 3, color: 0 }), []);
  const b = E.build(baseSettings({ octave: 1, humanize: 0, seed: 2, notes: 3, color: 0 }), []);
  const s = S.create({ live: true, build: a });
  const held = new Map();
  const ons = [];
  const offs = [];
  function apply(out) {
    const evs = (out.events && out.events.length)
      ? out.events
      : (out.offs || []).map((n) => ({ type: 'off', pitch: n.pitch })).concat(
          (out.ons || []).map((n) => ({ type: 'on', pitch: n.pitch }))
        );
    evs.forEach((ev) => {
      if (ev.type === 'off') {
        offs.push(ev.pitch);
        const c = held.get(ev.pitch) || 0;
        assert.ok(c > 0, 'note-off without a matching held note-on: ' + ev.pitch);
        if (c === 1) { held.delete(ev.pitch); } else { held.set(ev.pitch, c - 1); }
      } else {
        ons.push(ev.pitch);
        held.set(ev.pitch, (held.get(ev.pitch) || 0) + 1);
      }
    });
  }
  function clock(beats) { return S.process(s, { playing: true, beats: beats, barBeats: 4, tempo: 120 }, {}); }

  apply(clock(0));
  const midHeld = Array.from(held.keys()).sort((x, y) => x - y);
  assert.equal(midHeld.length, 3);
  S.queueBuild(s, b, 'chord');
  apply(clock(2)); // still in chord 0
  assert.deepEqual(Array.from(held.keys()).sort((x, y) => x - y), midHeld, 'octave must not change mid-chord');
  apply(clock(4)); // next chord
  const after = Array.from(held.keys()).sort((x, y) => x - y);
  assert.equal(after.length, 3);
  // New sounding pitches are the next chord of the +1 octave build, not midHeld+12
  // (the chord itself changed). Every previous pitch was released.
  midHeld.forEach((p) => assert.equal(held.get(p) || 0, 0, 'old pitch still held: ' + p));
  // Bookkeeping: equal ons and offs plus currently held.
  assert.equal(ons.length, offs.length + after.length);
  // Stop must flush everything.
  apply(S.process(s, { playing: false, beats: 4.5, barBeats: 4, tempo: 120 }, {}));
  assert.equal(held.size, 0, 'hanging notes after stop');
  assert.equal(ons.length, offs.length);
});
