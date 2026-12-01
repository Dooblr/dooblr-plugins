'use strict';
// Headless LIVE rhythm harness: feed realistic MIDI (midiparse-style midinote
// and raw midiin bytes) through the built js and assert zero stuck notes.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { execFileSync } = require('child_process');
const { STRIP } = require('./load-engine');

const ROOT = path.join(__dirname, '..');
const DEVICE = path.join(ROOT, 'device', 'dooblr-chords');
execFileSync(process.execPath, [path.join(ROOT, 'scripts', 'build.js')], { stdio: 'ignore' });

function makeLive(ctx, opts) {
  opts = opts || {};
  const VmArray = vm.runInContext('Array', ctx);
  const arr = (xs) => { const a = new VmArray(); xs.forEach((x) => a.push(x)); return a; };
  const live = {
    devicePath: 'live_set tracks 0 devices 0',
    slots: (opts.slots || [0, 0, 0]).map((h) => ({ clip: h ? { name: 'existing', notes: [{}], length: 4 } : null })),
    addNewNotesWorks: true,
    calls: [],
    song: {
      is_playing: opts.is_playing != null ? opts.is_playing : 0,
      current_song_time: opts.current_song_time != null ? opts.current_song_time : 0,
      tempo: 120, signature_numerator: 4, signature_denominator: 4, is_active: 1
    }
  };
  function LiveAPI(p, p2) {
    if (typeof p === 'function') { this._cb = p; p = p2; }
    let path0 = p === 'this_device' ? live.devicePath : String(p);
    if (/ canonical_parent$/.test(path0)) {
      const base = path0.replace(/ canonical_parent$/, '').split(' ');
      path0 = base.length <= 2 ? 'live_set' : base.slice(0, base.length - 2).join(' ');
    }
    this.unquotedpath = path0;
    this.type = path0 === 'live_set' ? 'Song' : (/tracks/.test(path0) && !/devices/.test(path0) ? 'Track' : 'Device');
    this.id = '1';
    const m = /clip_slots (\d+)( clip)?$/.exec(path0);
    this._slot = m ? live.slots[+m[1]] : null;
    if (this.type === 'Clip' && !(this._slot && this._slot.clip)) { this.id = '0'; }
  }
  LiveAPI.prototype.get = function (prop) {
    if (this.unquotedpath === 'live_set') {
      const v = live.song[prop];
      return arr([v === undefined ? 0 : v]);
    }
    if (prop === 'playing_slot_index' || prop === 'fired_slot_index') { return arr([-1]); }
    if (prop === 'is_active') { return arr([live.song.is_active]); }
    return arr([0]);
  };
  LiveAPI.prototype.set = function () { live.calls.push(['set'].concat([].slice.call(arguments))); };
  LiveAPI.prototype.call = function () { live.calls.push(['call'].concat([].slice.call(arguments))); return arr([]); };
  return { LiveAPI: LiveAPI, live: live };
}

function loadController(opts) {
  opts = opts || {};
  const ctx = {};
  vm.createContext(ctx);
  vm.runInContext(STRIP, ctx);
  const out = { outlets: [], posts: [], named: {} };
  ctx.post = (s) => out.posts.push(String(s));
  ctx.outlet = function () { out.outlets.push(Array.prototype.slice.call(arguments)); };
  ctx.setinletassist = ctx.setoutletassist = () => {};
  ctx.patcher = {
    bringtofront: function () {}, sendtoback: function () {},
    getnamed: (n) => {
      if (!out.named[n]) {
        out.named[n] = { msgs: [], message: function () { this.msgs.push(Array.prototype.slice.call(arguments)); } };
      }
      return out.named[n];
    }
  };
  const mock = makeLive(ctx, opts);
  ctx.LiveAPI = mock.LiveAPI;
  vm.runInContext(fs.readFileSync(path.join(DEVICE, 'dooblr_chords.js'), 'utf8'), ctx, { filename: 'dooblr_chords.js' });
  const midi = () => out.outlets.filter((o) => o[0] === 2);
  return { ctx, out, live: mock.live, midi };
}

function heldOf(msgs) {
  const held = {};
  msgs.forEach((m) => {
    if (m.length < 4) { return; }
    const st = m[1] & 0xF0, pitch = m[2], vel = m[3];
    if (typeof pitch !== 'number' || pitch < 0 || pitch > 127 || isNaN(pitch)) { return; }
    if (st === 0x90 && vel > 0) { held[pitch] = (held[pitch] || 0) + 1; }
    else if (st === 0x80 || (st === 0x90 && !(vel > 0))) {
      held[pitch] = (held[pitch] || 0) - 1;
      if (held[pitch] <= 0) { delete held[pitch]; }
    }
  });
  return Object.keys(held).map(Number).sort((a, b) => a - b);
}

function assertValidMidiPitches(msgs, label) {
  msgs.forEach((m) => {
    if (m.length < 4) { return; }
    const pitch = m[2];
    assert.ok(Number.isInteger(pitch) && pitch >= 0 && pitch <= 127,
      (label || 'midi') + ' invalid pitch ' + pitch + ' in ' + JSON.stringify(m));
  });
}

function assertNoLoneBytes(msgs, label) {
  msgs.forEach((m) => {
    assert.ok(m.length >= 4, (label || 'midi') + ' must be a complete message, got ' + JSON.stringify(m));
  });
}

function assertPairedEmpty(msgs, label) {
  assertNoLoneBytes(msgs, label);
  const held = heldOf(msgs);
  assert.deepEqual(held, [], (label || 'held') + ' stuck: ' + JSON.stringify(held) + ' from ' + JSON.stringify(msgs));
}

function setupLive(opts) {
  opts = opts || {};
  const t = loadController(opts);
  t.ctx.init();
  t.ctx.param('playmode', 1);
  t.ctx.param('rhythm', 1);
  if (opts.rmode != null) { t.ctx.param('rmode', opts.rmode); }
  t.ctx.generate();
  t.live.song.is_playing = 1;
  t.live.song.current_song_time = 0;
  t.ctx.clock(1, 0, 4, 120);
  t.mark = t.out.outlets.length;
  return t;
}

function since(t) { return t.out.outlets.slice(t.mark); }
function midiSince(t) { return since(t).filter((o) => o[0] === 2); }

test('patcher routes midiin through midiparse to midinote, not as raw bytes to js or midiout', () => {
  const pat = JSON.parse(fs.readFileSync(path.join(ROOT, 'src', 'patcher', 'dooblr-chords.maxpat'), 'utf8'));
  const boxes = pat.patcher.boxes.map((w) => w.box);
  const byId = {};
  boxes.forEach((b) => { byId[b.id] = b; });
  const midiin = boxes.find((b) => b.text === 'midiin');
  const midiparse = boxes.find((b) => b.text === 'midiparse');
  const midiformat = boxes.find((b) => b.text === 'midiformat');
  const midinote = boxes.find((b) => b.text === 'prepend midinote');
  const midiout = boxes.find((b) => b.text === 'midiout');
  const js = boxes.find((b) => /^js /.test(b.text || ''));
  assert.ok(midiin && midiparse && midiformat && midinote && midiout && js);
  const lines = pat.patcher.lines.map((l) => l.patchline);
  const from = (id, outlet) => lines.filter((l) => l.source[0] === id && (outlet == null || l.source[1] === outlet));
  // midiin only to midiparse
  const midiinDest = from(midiin.id, 0).map((l) => l.destination[0]);
  assert.deepEqual(midiinDest, [midiparse.id]);
  // notes to prepend midinote to js
  assert.ok(from(midiparse.id, 0).some((l) => l.destination[0] === midinote.id));
  assert.ok(from(midinote.id, 0).some((l) => l.destination[0] === js.id));
  // no midiin -> midiout, no midiin -> js
  assert.ok(!from(midiin.id).some((l) => l.destination[0] === midiout.id || l.destination[0] === js.id));
  // midiformat carries non-note MIDI to midiout; js outlet 2 also to midiout
  assert.ok(from(midiformat.id, 0).some((l) => l.destination[0] === midiout.id));
  assert.ok(from(js.id, 2).some((l) => l.destination[0] === midiout.id));
});

test('LIVE TRIGGER: midinote on/off plays the current voicing and leaves no stuck notes', () => {
  const t = setupLive();
  t.ctx.midinote(60, 100);
  const ons = midiSince(t);
  assert.ok(ons.length >= 1, 'expected triggered chord notes, got ' + JSON.stringify(ons));
  assertNoLoneBytes(ons);
  const held = heldOf(ons);
  assert.ok(held.length >= 2, 'expected a chord voicing, got ' + JSON.stringify(held) + ' from ' + JSON.stringify(ons));
  held.forEach((p) => assert.ok(p >= 0 && p <= 127));
  t.ctx.midinote(60, 0);
  assertPairedEmpty(midiSince(t), 'after trigger release');
});

test('LIVE TRIGGER: velocity-0 and 0x80 note-offs both release, and 10ms hits collapse', () => {
  const t = setupLive();
  t.ctx.midinote(60, 110);
  const firstHeld = heldOf(midiSince(t)).slice();
  assert.ok(firstHeld.length >= 2, 'expected a voicing before collapse, got ' + JSON.stringify(firstHeld));
  t.ctx.midinote(64, 90); // same window, collapse
  assert.deepEqual(heldOf(midiSince(t)), firstHeld, 'simultaneous notes should be one chord hit');
  t.ctx.midiin(0x80, 60, 0);
  assert.deepEqual(heldOf(midiSince(t)), firstHeld, 'group still held until last key is released');
  t.ctx.midinote(64, 0);
  assertPairedEmpty(midiSince(t), 'after last collapsed off');
});

test('LIVE TRIGGER: overlapping / legato notes pair every on with an off', () => {
  const t = setupLive();
  t.ctx.midinote(60, 100);
  assert.ok(heldOf(midiSince(t)).length >= 2, 'expected a voicing at first legato on');
  // force a new group outside the 10ms window
  const later = Date.now() + 20;
  const orig = Date.now;
  Date.now = () => later;
  try {
    t.ctx.midinote(62, 90);
    t.ctx.midinote(60, 0);
    t.ctx.midinote(62, 0);
  } finally {
    Date.now = orig;
  }
  assertPairedEmpty(midiSince(t), 'legato overlap');
});

test('LIVE TRIGGER: fast hits outside the collapse window retrigger without leftovers', () => {
  const t = setupLive();
  const times = [0, 20, 40, 60];
  const base = Date.now();
  const orig = Date.now;
  try {
    times.forEach((dt, i) => {
      Date.now = () => base + dt;
      t.ctx.midinote(60, 100);
      Date.now = () => base + dt + 10;
      t.ctx.midinote(60, 0);
    });
  } finally {
    Date.now = orig;
  }
  assertPairedEmpty(midiSince(t), 'fast hits');
});

test('LIVE TRIGGER: chord change mid-hold releases the exact sounding pitches', () => {
  const t = setupLive();
  t.ctx.midinote(60, 100);
  const held = heldOf(midiSince(t)).slice();
  assert.ok(held.length, 'had a voicing');
  t.live.song.current_song_time = 4;
  t.ctx.clock(1, 4, 4, 120); // next 1-bar chord
  const after = midiSince(t);
  const offs = after.filter((m) => m[0] === 2 && ((m[1] & 0xF0) === 0x80 || m[3] === 0)).map((m) => m[2]).sort((a, b) => a - b);
  held.forEach((p) => assert.ok(offs.indexOf(p) >= 0, 'missing off for sounding pitch ' + p));
  assert.equal(heldOf(after).length, 0, 'no retrigger after chord change');
  t.ctx.midinote(60, 0);
  assertPairedEmpty(midiSince(t), 'release after chord change');
});

test('LIVE TRIGGER: octave change mid-hold offs the original pitches (no hanging high note)', () => {
  const t = setupLive();
  t.ctx.midinote(60, 100);
  const held = heldOf(midiSince(t)).slice();
  const high = held[held.length - 1];
  // Octave tab index 4 = +2
  t.ctx.param('octave', 4);
  const after = midiSince(t);
  assert.ok(after.some((m) => m[0] === 2 && m[2] === high && (m[1] === 128 || m[3] === 0)),
    'high note ' + high + ' must be released on octave change, got ' + JSON.stringify(after));
  assertPairedEmpty(after, 'after octave change');
  t.ctx.midinote(60, 0);
  assertPairedEmpty(midiSince(t), 'release after octave flush');
});

test('LIVE TRIGGER: transport stop, RHYTHM off, and mode switch flush held notes', () => {
  const t = setupLive();
  t.ctx.midinote(60, 100);
  assert.ok(heldOf(midiSince(t)).length);
  t.live.song.is_playing = 0;
  t.ctx.clock(0, 4, 4, 120);
  assertPairedEmpty(midiSince(t), 'transport stop');

  t.live.song.is_playing = 1;
  t.live.song.current_song_time = 8;
  t.ctx.clock(1, 8, 4, 120);
  t.mark = t.out.outlets.length;
  t.ctx.midinote(62, 100);
  assert.ok(heldOf(midiSince(t)).length);
  t.ctx.param('rhythm', 0);
  assertPairedEmpty(midiSince(t), 'RHYTHM off');

  t.ctx.param('rhythm', 1);
  t.mark = t.out.outlets.length;
  t.ctx.midinote(64, 100);
  t.ctx.param('rmode', 0); // A CHANGES
  assertPairedEmpty(midiSince(t), 'switch to CHANGES');
});

test('LIVE TRIGGER: device bypass and notifydeleted flush sounding pitches', () => {
  const t = setupLive();
  t.ctx.midinote(60, 100);
  assert.ok(heldOf(midiSince(t)).length);
  t.ctx.onDevice(['is_active', 0]);
  assertPairedEmpty(midiSince(t), 'is_active 0');

  const t2 = setupLive();
  t2.ctx.midinote(72, 100);
  assert.ok(heldOf(midiSince(t2)).length);
  t2.ctx.notifydeleted();
  assertPairedEmpty(midiSince(t2), 'notifydeleted');
});

test('raw midiin bytes assemble into one trigger and never pass stray high data bytes', () => {
  const t = setupLive();
  t.ctx.midiin(144);
  t.ctx.midiin(72);
  t.ctx.midiin(100);
  const msgs = midiSince(t);
  assertNoLoneBytes(msgs, 'byte stream');
  assert.ok(heldOf(msgs).length >= 1, 'assembled 144 72 100 should trigger, got ' + JSON.stringify(msgs));
  // a lone data byte after a complete message must not appear as a pitch
  const before = heldOf(msgs).slice();
  t.ctx.midiin(110); // would be a hanging high note if passed through raw
  assert.deepEqual(heldOf(midiSince(t)), before, 'stray data byte must not start a note');
  t.ctx.midiin(128);
  t.ctx.midiin(72);
  t.ctx.midiin(0);
  assertPairedEmpty(midiSince(t), 'assembled note-off');
});

test('LIVE CHANGES: hits advance the chord, pass incoming notes through, and flush on stop', () => {
  const t = setupLive({ rmode: 0 });
  t.ctx.midinote(60, 100);
  const msgs = midiSince(t);
  // incoming note is passed through (144 60 100) plus chord ons
  assert.ok(msgs.some((m) => m[0] === 2 && m[1] === 144 && m[2] === 60 && m[3] === 100), 'A must pass the trigger note through');
  const held = heldOf(msgs);
  const chordPitches = held.filter((p) => p !== 60);
  assert.ok(chordPitches.length >= 2, 'CHANGES must sound the chord, got ' + JSON.stringify(held) + ' from ' + JSON.stringify(msgs));
  t.ctx.midinote(60, 0);
  // chord should still be held until stop / next change flush? After note-off of input, chord stays (CHANGES is sustained)
  const afterOff = heldOf(midiSince(t));
  assert.ok(afterOff.length >= 1, 'CHANGES keeps sounding after the hit is released');
  t.live.song.is_playing = 0;
  t.ctx.clock(0, 2, 4, 120);
  assertPairedEmpty(midiSince(t), 'CHANGES transport stop');
});

test('LIVE TRIGGER works while the transport is stopped (first/current chord)', () => {
  const t = loadController();
  t.ctx.init();
  t.ctx.param('playmode', 1);
  t.ctx.param('rhythm', 1);
  t.ctx.generate();
  t.ctx.clock(0, 0, 4, 120);
  t.mark = t.out.outlets.length;
  t.ctx.midinote(48, 90);
  assert.ok(heldOf(midiSince(t)).length >= 1, 'must trigger when stopped');
  t.ctx.midinote(48, 0);
  assertPairedEmpty(midiSince(t), 'stopped release');
});
