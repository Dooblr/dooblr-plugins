// dooblr-chords: Max `js` glue (classic js object, ES5 only).
// The build script prepends the engine (src/engine/*.js) to this file and
// writes the result to device/dooblr-chords/dooblr_chords.js.
//
// Messages in:
//   init                 from live.thisdevice; LiveAPI bind / Set writes wait for a deferred postInit
//   param <name> <value> from each live.* control (via [prepend param <name>])
//   generate             new seed, clear locks; write a clip (CLIP) or queue at next bar (LIVE)
//   reroll               new seed, keep locked chords; write a clip (CLIP) or queue at next bar (LIVE)
//   write                write the current preview as a clip (CLIP only)
//   tick                 LIVE clock (also driven by a 10ms Task after init)
//   notifydeleted/closebang  all-notes-off and stop the clock
//   lock <index>         toggle the lock on one chord (from the jsui)
//   unlockall            clear every lock
//   ascii <0|1>          use b/# instead of the flat/sharp glyphs on screen
//   dropfile <path>      a .mid file dropped on the SOURCE drop zone (live.drop)
//   useclip              read the clip shown in Live's Detail View as the source
//   clearsource          forget the source and go back to fresh progressions
//   commit               write the sounding LIVE progression to the next empty clip (tag · LIVE)
//   bus <json>           a hello (or other) message from receive dooblr_chords_bus
//   openadvanced         open the floating Advanced window (p advanced)
// With a source loaded, Generate/Reroll/Write make a VARIATION or a B SECTION
// of it (the VAR/B switch, param kind) instead of a fresh progression.
// Outlets:
//   0  setstate <json>   to the chord display (jsui)
//   1  set <seed>        to the Seed number box (no output, no feedback loop)
//   2  raw MIDI bytes    note-on 144 p v / note-off 128 p 0, to midiout

autowatch = 0;
inlets = 1;
outlets = 4;
setinletassist(0, 'init, param <name> <value>, generate, reroll, write, commit, lock <index>, dropfile <path>, useclip, clearsource, openadvanced, bus, midinote, midiin');
setoutletassist(0, 'setstate <json> to the chord display');
setoutletassist(1, 'set <seed> to the Seed number box');
setoutletassist(2, 'raw MIDI bytes to midiout');
setoutletassist(3, 'harmony bus JSON to send dooblr_chords_bus');

var self = this;
var E = DC.engine;
var S = DC.scheduler;

var PARAM_NAMES = ['root', 'mode', 'length', 'duration', 'color', 'chromatic',
  'register', 'spread', 'bass', 'velocity', 'humanize', 'seed', 'kind', 'lead', 'density', 'notes',
  'playmode', 'evolve', 'buschan', 'spice', 'octave',
  'rhythm', 'follow', 'rgrid', 'rlearn', 'rlock', 'rmode'];

var settings = E.normalize(E.DEFAULTS);
var locks = [];
var current = null;
var ready = false;
var statusText = 'Press Generate to write a clip into the next empty slot.';
var statusLevel = 'info';
var source = null;        // analysis of the source clip or file (DC.analysis.analyze)
var MAX_FILE_BYTES = 4 * 1024 * 1024;

// Button varnames in the patcher, for dimming with an explanation.
var BUTTON_HINTS = {
  generate: 'Generate makes a new progression with a new seed and writes it as a clip in the next empty slot on this track. In LIVE mode it starts the new progression on the next bar and does not write a clip.',
  reroll: 'Reroll keeps the locked chords, regenerates the others with a new seed and writes a clip. In LIVE mode the new chords start on the next bar and no clip is written.',
  write: 'Write puts the progression shown below into the next empty clip slot without changing it.',
  playmode: 'CLIP writes Session clips when you press Generate. LIVE plays the generated progression as MIDI in real time, synced to Live\'s transport, and does not write clips.',
  evolve: 'EVOLVE (LIVE only) lightly varies one or two inner unlocked chords at cycle boundaries: Off, every cycle, every 2 cycles, or every 4 cycles. The first and last chords stay put. Deterministic for a given seed and cycle.',
  commit: 'TO CLIP writes the progression as it is currently playing in LIVE mode — including Evolve mutations and settings already applied — into the next empty Session clip slot. Live playback is not stopped or retriggered. It is dimmed in CLIP mode; use Generate, Reroll or Write there.',
  buschan: 'Bus Channel (A, B, C or D) is the harmony link that dooblr-chord-receiver devices listen to. Use a different letter when two dooblr-chords devices share a Set.',
  useclip: 'USE CLIP reads the MIDI clip shown in the Detail View (or the selected clip) as the source.',
  clearsource: 'CLEAR forgets the source, so Generate makes fresh progressions again.',
  kind: 'VAR writes a variation of the source: same key, length and rhythm, some chords swapped. B writes a contrasting B section that leads back to the source.',
  lead: 'LEAD writes a monophonic melody over the chord progression instead of the chords themselves. The same seed, key, length and locks shape the line.',
  spice: 'Spice is a macro for how adventurous the progression is. It sets Color and Chromatic together along a fixed curve. The individual Color and Chromatic knobs stay in the Advanced window.',
  octave: 'Octave transposes the generated progression by whole octaves (-2 to +2) in CLIP (written clips) and LIVE (realtime) modes. In LIVE the change applies at the next chord, so every note-on still gets exactly one matching note-off. Pitch classes are unchanged, so receivers keep snapping correctly.',
  notes: 'Notes sets the chord type: a triad (3 notes), 7th (4), 9th (5) or 11th (6). Color and Spice still colour the tones — alterations, borrowed chords and substitutions — but they do not change how many notes each chord has. When Bass is on, the bass is one of those notes: it takes the root out of the upper voicing, so a triad still has three sounding voices. A slash bass is also one of the N.',
  rhythm: 'RHYTHM uses the MIDI clip on this track (or incoming MIDI in LIVE) to drive the chords. OFF is the usual sustained, bars-per-chord playback. Turn it on and pick A CHANGES or B TRIGGER.',
  follow: 'FOLLOW (A CHANGES) is the accent threshold. 100 keeps every hit as a chord change; lower values keep only louder hits. Hidden in B TRIGGER.',
  rmode: 'A CHANGES: clip or incoming hits decide when the chord advances, and the device still sounds the chords. B TRIGGER (default): each incoming note triggers the current chord voicing and is consumed, like a trigger. The device\'s own scheduled playback is muted in TRIGGER.',
  rgrid: 'Grid (Advanced, used when reading a clip for CHANGES fallback timing): onsets snap to 1/16 or 1/32 notes.',
  rlearn: 'Previously used to learn a Comp pattern in LIVE. Unused in 0.11; kept so existing Sets recall the saved value.',
  rlock: 'Previously froze a learned Comp pattern. Unused in 0.11; kept so existing Sets recall the saved value.'
};

// The compact source chip on the main view (hidden when no source is loaded).
var BADGE_RECT = [590, 136, 102, 29];
var badgeOn = false;

// Spice macro: never apply Spice -> Color/Chromatic, and never setControl
// Spice from Color/Chromatic, during init or Set restore (that writes into
// Live's undo history and can raise AManeuver during RestoreDocument). After
// postInit, Spice writes those two with `set` (no output) and Color/Chromatic
// only update the Spice dial, never write back, so there is no feedback loop.
var spiceReady = false;
var applyingMacro = false;
var liveReady = false;

// Defer Live Set modifications out of observer callbacks, document restore,
// and the current stack. Task.schedule is the js equivalent of deferlow.
var deferQueue = [];
var deferTask = null;
var deferRunning = false;
var inNotification = 0;

// LIVE scheduler. The host polls Live's transport every 10ms with a Max Task
// and feeds { playing, beats, barBeats, tempo } into the pure js scheduler.
var sched = S.create();
var clockTask = null;
var deviceObs = null;
var lastPlayIndex = -1;
var lastPlayCycle = -1;
var MIDI_OUT = 2;
var BUS_OUT = 3;
var lastHarmonyId = '';
var lastHarmonyAt = 0;
var lastClockSnap = null;
var compPattern = null;
var lastPatternId = 'empty';
var learnBuf = DC.rhythm.createLearn({ bars: 2, barBeats: 4 });
var lastClipPollAt = 0;
var lastClipSig = '';
var clipPollTicks = 0;
var lastTriggers = null;
var lastChangeSet = null;
var trigPlayer = DC.rhythm.createTriggerPlayer({ windowMs: 10 });
var chgPlayer = DC.rhythm.createChangesPlayer();
var triggerLog = [];
var changeLog = [];
var openTrigBeats = {};
var changesArmed = false;
var lastSoundIndex = -1;
var lastTransportPlaying = false;
var midiRaw = { status: 0, need: 0, data: [] };
var VOICE_FLUSH = { octave: 1, lead: 1, register: 1, spread: 1, bass: 1, notes: 1 };
var BOUNDARY_PARAMS = {
  root: 1, mode: 1, length: 1, duration: 1, color: 1, chromatic: 1, spice: 1, notes: 1,
  register: 1, spread: 1, bass: 1, velocity: 1, humanize: 1, density: 1, lead: 1,
  kind: 1, seed: 1, octave: 1, follow: 1, rgrid: 1
};

function isLive() { return !!settings.playmode; }
function isTriggerMode() { return !!(settings.rhythm && settings.rmode); }
function isChangesMode() { return !!(settings.rhythm && !settings.rmode); }

function shallowCopy(obj) {
  var o = {}, k;
  if (!obj) { return obj; }
  for (k in obj) { if (obj.hasOwnProperty(k)) { o[k] = obj[k]; } }
  return o;
}

function mutedBuild(build) {
  var o = shallowCopy(build);
  if (o) { o.notes = []; }
  return o;
}

function setSchedBuild(build) {
  if (!build) { return; }
  S.setBuild(sched, settings.rhythm ? mutedBuild(build) : build);
}

function queueLiveBuild(build, when) {
  if (!build) { return; }
  S.queueBuild(sched, settings.rhythm ? mutedBuild(build) : build, when);
}

function harmonicOf(build) {
  if (!build) { return null; }
  return { slots: build.gridSlots || build.slots, lengthBeats: build.gridLengthBeats || build.lengthBeats };
}

function nowMs() {
  return (typeof Date !== 'undefined' && Date.now) ? Date.now() : 0;
}

function nowBeats() {
  return (lastClockSnap && typeof lastClockSnap.beats === 'number') ? lastClockSnap.beats : 0;
}

function currentChordIndex() {
  var build, beats, idx;
  if (isChangesMode() && chgPlayer && chgPlayer.index >= 0) { return chgPlayer.index; }
  build = soundingBuild() || current;
  if (!build) { return 0; }
  if (isLive() && sched.started && sched.chordIndex >= 0 && !isChangesMode()) { return sched.chordIndex; }
  beats = nowBeats();
  idx = S.chordAt(harmonicOf(build), beats);
  return (idx >= 0) ? idx : 0;
}

function playIndexForState() {
  if (!current) { return -1; }
  if (isChangesMode() && chgPlayer && chgPlayer.index >= 0) { return chgPlayer.index; }
  if (isTriggerMode()) { return currentChordIndex(); }
  if (isLive() && sched.started) { return sched.chordIndex; }
  return -1;
}

function resetRhythmLogs() {
  triggerLog = [];
  changeLog = [];
  openTrigBeats = {};
}

function flushRhythm() {
  var evs;
  evs = DC.rhythm.triggerFlush(trigPlayer);
  emitMidi({ events: evs });
  evs = DC.rhythm.changesFlush(chgPlayer);
  emitMidi({ events: evs });
  openTrigBeats = {};
  changesArmed = false;
  lastSoundIndex = -1;
}

function updateRhythmUi() {
  var showFollow = !!(settings.rhythm && !settings.rmode);
  try {
    var knob = getObj('follow_knob');
    if (knob) { knob.message('hidden', showFollow ? 0 : 1); }
  } catch (e) {}
}


// ---- messages -------------------------------------------------------------

function loadbang() {
  refresh();
}

function defer(fn) {
  if (!fn) { return; }
  deferQueue.push(fn);
  kickDefer();
}

function kickDefer() {
  if (deferRunning) { return; }
  if (inNotification) {
    if (typeof Task !== 'undefined' && !deferTask) {
      try {
        deferTask = new Task(flushDefer, self);
        deferTask.schedule(0);
      } catch (e) {
        deferTask = null;
      }
    }
    return;
  }
  if (typeof Task === 'undefined') {
    flushDefer();
    return;
  }
  if (deferTask) { return; }
  try {
    deferTask = new Task(flushDefer, self);
    deferTask.schedule(0);
  } catch (e) {
    deferTask = null;
    flushDefer();
  }
}

function flushDefer() {
  deferTask = null;
  if (deferRunning) { return; }
  deferRunning = true;
  try {
    while (deferQueue.length && !inNotification) {
      var fn = deferQueue.shift();
      try { fn(); } catch (e) { post('dooblr-chords: deferred: ' + e + '\n'); }
    }
  } finally {
    deferRunning = false;
    if (deferQueue.length && !inNotification) { kickDefer(); }
  }
}

function deferLater(fn, ms) {
  if (typeof Task === 'undefined') { defer(fn); return; }
  try {
    var t = new Task(fn, self);
    t.schedule(ms || 0);
  } catch (e) {
    defer(fn);
  }
}

function init() {
  // live.thisdevice often bangs in the middle of RestoreDocumentAndInitializeHistory.
  // Do not construct LiveAPI observers, start the clock, broadcast, or set
  // live.* parameters here — those writes can fatal with AManeuver::UnDo.
  deferLater(postInit, 250);
}

function postInit() {
  if (liveReady) { return; }
  liveReady = true;
  ready = true;
  spiceReady = true;
  // Do not setControl spice / color / chromatic: trust recalled values.
  refresh();
  applyPlayMode(-1);
  startClock();
  bindDevice();
  syncUiClones();
  updateRhythmUi();
  broadcastHarmony(null, true);
}

function notifydeleted() { teardownLive(); }
function closebang() { teardownLive(); }

function param(name, value) {
  if (!isParam(name)) {
    post('dooblr-chords: unknown parameter ' + name + '\n');
    return;
  }
  var before = settings[name];
  if (name === 'notes') { value = E.notesFromTab(value); }
  if (name === 'octave') { value = E.octaveFromTab(value); }
  settings[name] = value;
  settings = E.normalize(settings);
  if (name === 'spice' || name === 'length' || name === 'follow') {
    syncKnob(name, settings[name]);
    // Keep the hidden live.dial in lockstep (automation / MIDI mapping).
    // Do not message the live.* object until postInit — Set restore may still
    // be running (AManeuver).
    if (liveReady) {
      try {
        var hidden = getObj(name);
        if (hidden) { hidden.message('set', settings[name]); }
      } catch (eHid) {}
    }
  }
  if (name === 'kind' && settings.kind !== before && source) { locks = []; }
  if (name === 'rlearn' || name === 'rgrid') {
    DC.rhythm.setLearnWindow(learnBuf, DC.rhythm.learnBars(settings.rlearn), lastClockSnap ? lastClockSnap.barBeats : 4);
    if (name === 'rgrid' && !settings.rlock) { reextractPattern(); }
  }
  if (name === 'rlock') {
    learnBuf.locked = !!settings.rlock;
  }
  if (VOICE_FLUSH[name] && settings.rhythm && settings[name] !== before) {
    flushRhythm();
  }
  if (name === 'rhythm' || name === 'rmode') {
    flushRhythm();
    updateRhythmUi();
    if (name === 'rhythm' && settings.rhythm && !isLive() && liveReady) {
      defer(pullClipPattern);
    }
    refresh();
    if (isLive() && current) { setSchedBuild(current); }
    sendState();
    broadcastHarmony(lastClockSnap, true);
    return;
  }
  if (name === 'playmode') {
    flushRhythm();
    applyPlayMode(before);
    refresh();
    return;
  }
  if (name === 'evolve') {
    S.setEvolveEvery(sched, E.evolveEvery(settings.evolve));
    refresh();
    return;
  }
  if (name === 'buschan') {
    refresh();
    broadcastHarmony(null, true);
    return;
  }
  if (name === 'spice') {
    if (spiceReady) { applySpice(settings.spice); }
    refresh();
    if (isLive() && BOUNDARY_PARAMS.spice && sched.started && sched.playing) {
      queueLiveBuild(current, 'chord');
      setStatus('info', 'LIVE: that change applies at the next chord.');
      sendState();
    }
    return;
  }
  if ((name === 'color' || name === 'chromatic') && spiceReady) {
    syncSpiceFromParts();
  }
  refresh();
  if (isLive() && BOUNDARY_PARAMS[name] && sched.started && sched.playing) {
    queueLiveBuild(current, 'chord');
    setStatus('info', 'LIVE: that change applies at the next chord.');
    sendState();
  }
}

function generate() {
  if (!guard()) { return; }
  locks = [];
  pickNewSeed();
  if (!isLive()) { pullClipPattern(); }
  refresh();
  if (isLive()) {
    resetRhythmLogs();
    queueLiveBuild(current, 'bar');
    setStatus('ok', 'New progression starts at the next bar.');
    sendState();
    return;
  }
  writeClip();
}

function reroll() {
  if (!guard()) { return; }
  if (lockCount() === 0) {
    setStatus('info', 'Lock a chord first: click a block, then press Reroll.');
    refresh();
    return;
  }
  pickNewSeed();
  refresh();
  if (isLive()) {
    resetRhythmLogs();
    queueLiveBuild(current, 'bar');
    setStatus('ok', 'Reroll starts at the next bar.');
    sendState();
    return;
  }
  writeClip();
}

function write() {
  if (!guard()) { return; }
  if (isLive()) {
    setStatus('info', 'Write is only for CLIP mode: it creates a Session clip. Switch to CLIP to use Write, or press TO CLIP to capture what is playing live.');
    sendState();
    return;
  }
  pullClipPattern();
  refresh();
  writeClip();
}

function commit() {
  if (!guard()) { return; }
  if (!isLive()) {
    setStatus('info', 'TO CLIP is only for LIVE mode: it writes the sounding progression to a Session clip without stopping playback. Switch to LIVE to use it.');
    sendState();
    return;
  }
  var build = buildForCommit() || soundingBuild() || current;
  if (!build) { refresh(); build = current; }
  if (!build) { return; }
  writeClip(build, { tag: 'LIVE' });
}

function lock(index) {
  var i = Math.floor(index);
  if (!current || i < 0 || i >= current.chords.length) { return; }
  locks[i] = locks[i] ? null : DC.chords.copy(current.chords[i]);
  refresh();
}

function unlockall() {
  locks = [];
  refresh();
}

function ascii(on) {
  DC.theory.setAsciiAccidentals(on ? true : false);
  refresh();
}

// ---- source -----------------------------------------------------------------

function dropfile() {
  var path = Array.prototype.slice.call(arguments).join(' ');
  if (!path) { return; }               // live.drop sends an empty path when cleared
  var file = path.replace(/^.*[\/:]/, '');
  if (!E.isMidiPath(path)) {
    setStatus('warn', 'Drop a MIDI file (.mid or .midi). ' + file + ' is not one.');
    sendState();
    return;
  }
  var bytes;
  try {
    bytes = readFileBytes(path);
  } catch (e) {
    setStatus('warn', 'Could not read ' + file + ': ' + errText(e));
    sendState();
    return;
  }
  var an;
  try {
    an = E.sourceFromMidi(bytes, E.baseName(path));
  } catch (e2) {
    setStatus('warn', file + ': ' + errText(e2));
    sendState();
    return;
  }
  // While the Set is loading, live.drop re-sends its saved path before
  // live.thisdevice: keep the saved Root/Mode/Length rather than resetting them.
  setSource(an, ready);
}

function useclip() {
  if (!guard()) { return; }
  var clip = findSourceClip();
  if (!clip) {
    setStatus('warn', 'No clip is selected. Select a MIDI clip, then press USE CLIP.');
    sendState();
    return;
  }
  if (Number(firstValue(clip.get('is_midi_clip'))) !== 1) {
    setStatus('warn', 'The selected clip is an audio clip. Select a MIDI clip.');
    sendState();
    return;
  }
  var range = clipRange(clip);
  var notes;
  try {
    var raw = clip.call('get_notes_extended', 0, 128, range.start, range.length);
    if (raw instanceof Array) { raw = raw.join(' '); }
    notes = JSON.parse(String(raw)).notes || [];
  } catch (e) {
    setStatus('warn', 'Could not read the notes of the selected clip: ' + errText(e));
    sendState();
    return;
  }
  var shifted = [];
  for (var i = 0; i < notes.length; i++) {
    var n = notes[i];
    var st = Number(n.start_time) - range.start;
    if (st < -1e-6 || st >= range.length) { continue; }
    shifted.push({ pitch: n.pitch, start_time: Math.max(0, st), duration: Number(n.duration), velocity: n.velocity, mute: n.mute });
  }
  var an;
  try {
    an = E.analyzeSource(shifted, { lengthBeats: range.length, name: String(firstValue(clip.get('name')) || 'Clip') });
  } catch (e2) {
    setStatus('warn', 'Selected clip: ' + errText(e2));
    sendState();
    return;
  }
  // A clip source is not saved with the Set, so forget any dropped file.
  clearDrop();
  setSource(an, true);
}

function clearsource() {
  if (!source) { return; }
  source = null;
  locks = [];
  clearDrop();
  setStatus('info', 'Source cleared.');
  refresh();
}

function setSource(an, applyKey) {
  source = an;
  locks = [];
  if (applyKey) {
    settings.root = an.key.root;
    settings.mode = an.key.mode;
    settings.length = Math.max(2, an.segments.length);
    settings = E.normalize(settings);
    setControl('root', settings.root);
    setControl('mode', settings.mode);
    setControl('length', settings.length);
  }
  var shown = E.sourceDisplay(an, settings.root, settings.mode);
  setStatus('ok', 'Loaded ' + shown.name + ': ' + shown.detectedKey + ', ' + shown.chords.length + ' chords.');
  refresh();
}

function readFileBytes(path) {
  var f = new File(path, 'read');
  if (!f.isopen) { throw new Error('the file could not be opened'); }
  var out = [];
  try {
    var size = f.eof;
    if (size > MAX_FILE_BYTES) { throw new Error('the file is larger than 4 MB'); }
    f.position = 0;
    while (f.position < size) {
      var chunk = f.readbytes(Math.min(1024, size - f.position));
      if (!chunk || !chunk.length) { break; }
      for (var i = 0; i < chunk.length; i++) { out.push(chunk[i] & 0xff); }
    }
  } finally {
    f.close();
  }
  return out;
}

function errText(e) { return (e && e.message) ? e.message : String(e); }

function openadvanced() {
  try {
    var box = self.patcher.getnamed('advanced');
    if (box) {
      box.message('open');
      box.message('front');
    }
  } catch (e) {}
  try {
    var tp = self.patcher.getnamed('thispatcher');
    if (tp) {
      tp.message('script', 'sendbox', 'advanced', 'open');
      tp.message('script', 'sendbox', 'advanced', 'front');
    }
  } catch (e2) {}
  post('dooblr-chords: advanced window open\n');
}

function applySpice(s) {
  if (applyingMacro) { return; }
  applyingMacro = true;
  try {
    settings.color = DC.spice.colorFromSpice(s);
    settings.chromatic = DC.spice.chromaticFromSpice(s);
    settings = E.normalize(settings);
    setControl('color', settings.color);
    setControl('chromatic', settings.chromatic);
  } finally {
    applyingMacro = false;
  }
}

function syncSpiceFromParts() {
  if (applyingMacro) { return; }
  var next = DC.spice.spiceFromParts(settings.color, settings.chromatic);
  settings.spice = next;
  applyingMacro = true;
  try { setControl('spice', next); } finally { applyingMacro = false; }
}

function getObj(varname) {
  try {
    var obj = self.patcher.getnamed(varname);
    if (obj) { return obj; }
  } catch (e) {}
  try {
    var box = self.patcher.getnamed('advanced');
    if (box && box.subpatcher) {
      var sp = box.subpatcher();
      if (sp) { return sp.getnamed(varname); }
    }
  } catch (e2) {}
  return null;
}

function anything() {
  post('dooblr-chords: unknown message ' + messagename + '\n');
}

// ---- state ------------------------------------------------------------------

function isParam(name) {
  for (var i = 0; i < PARAM_NAMES.length; i++) { if (PARAM_NAMES[i] === name) { return true; } }
  return false;
}

function trimLocks(count) {
  var out = [];
  for (var i = 0; i < count; i++) { out.push(locks[i] || null); }
  locks = out;
}

function lockCount() {
  var n = 0;
  for (var i = 0; i < locks.length; i++) { if (locks[i]) { n++; } }
  return n;
}

function pickNewSeed() {
  settings.seed = E.newSeed(Math.random());
  outlet(1, 'set', settings.seed);
  setControl('seed', settings.seed);
}

function guard() {
  if (ready) { return true; }
  setStatus('warn', 'The device is still loading. Try again in a moment.');
  sendState();
  return false;
}

function setStatus(level, text) {
  statusLevel = level;
  statusText = text;
}

function rhythmExtras() {
  var extras = {};
  if (!settings.rhythm) { return extras; }
  if (settings.rmode === 1) {
    if (lastTriggers && lastTriggers.length) { extras.triggers = lastTriggers; }
  } else if (lastChangeSet && lastChangeSet.slots && lastChangeSet.slots.length) {
    extras.changeSlots = lastChangeSet.slots;
    extras.lengthBeats = lastChangeSet.lengthBeats;
  }
  return extras;
}

function refresh() {
  var extras = rhythmExtras();
  if (!source) {
    trimLocks(settings.length);
    current = E.build(settings, locks, null, extras);
  } else {
    // Keep the B-section rhythm plan while chords are locked so the lock
    // positions stay meaningful.
    var keep = (current && current.derived && lockCount() > 0) ? { rhythm: current.rhythm } : null;
    try {
      current = E.build(settings, locks, { analysis: source, keep: keep }, extras);
    } catch (e) {
      post('dooblr-chords: ' + errText(e) + '\n');
      setStatus('warn', 'Could not derive from the source: ' + errText(e) + ' Press CLEAR to go back.');
      current = E.build(settings, []);
    }
    trimLocks(current.chords.length);
  }
  updateButtons();
  sendState();
  updateSourceInfo();
}

function controlValue(varname, value) {
  if (varname === 'notes') { return E.tabFromNotes(value); }
  if (varname === 'octave') { return E.tabFromOctave(value); }
  return value;
}

function setControl(varname, value) {
  if (inNotification) {
    defer(function () { setControl(varname, value); });
    return;
  }
  var v = controlValue(varname, value);
  try {
    var obj = getObj(varname);
    if (obj) { obj.message('set', v); }
  } catch (e) {
    post('dooblr-chords: could not set ' + varname + ': ' + e + '\n');
  }
  try {
    var ui = getObj('ui_' + varname);
    if (ui) { ui.message('set', v); }
  } catch (e2) {}
  syncKnob(varname, v);
}

function knobName(param) {
  if (param === 'spice') { return 'spice_knob'; }
  if (param === 'length') { return 'length_knob'; }
  if (param === 'follow') { return 'follow_knob'; }
  return null;
}

function syncKnob(param, value) {
  var vn = knobName(param);
  if (!vn) { return; }
  try {
    var obj = getObj(vn);
    if (obj) { obj.message('set', value); }
  } catch (e) {}
}

function syncUiClones() {
  var names = ['color', 'chromatic', 'notes', 'duration', 'seed', 'register',
    'spread', 'velocity', 'humanize', 'density', 'bass', 'evolve', 'buschan', 'kind',
    'rgrid', 'rlearn', 'rlock'];
  var i, name, obj;
  for (i = 0; i < names.length; i++) {
    name = names[i];
    obj = getObj('ui_' + name);
    if (!obj) { continue; }
    try { obj.message('set', controlValue(name, settings[name])); } catch (e) {}
  }
  // jsui knobs are not Live parameters, so they are safe to set during/after init.
  syncKnob('spice', settings.spice);
  syncKnob('length', settings.length);
  syncKnob('follow', settings.follow);
  try {
    var g = getObj('ui_rgrid');
    if (g) { g.message('enum', '1/16', '1/32'); }
  } catch (eEnum) {}
  try {
    var hideLearn = ['ui_rlearn', 'rlearn_label', 'ui_rlock', 'rlock_label'];
    var hi, hobj;
    for (hi = 0; hi < hideLearn.length; hi++) {
      hobj = getObj(hideLearn[hi]);
      if (hobj) { hobj.message('presentation', 0); hobj.message('hidden', 1); }
    }
    var row = getObj('comp_row_label');
    if (row) { row.message('set', 'RHYTHM'); }
  } catch (eHide) {}
  updateRhythmUi();
}

function clearDrop() {
  var names = ['srcdrop', 'ui_srcdrop'];
  var i, obj;
  for (i = 0; i < names.length; i++) {
    try {
      obj = getObj(names[i]);
      if (obj) { obj.message('clear'); }
    } catch (e) {
      post('dooblr-chords: could not clear the drop zone: ' + e + '\n');
    }
  }
}

function updateSourceInfo() {
  var text = 'Drop a .mid file or press USE CLIP.';
  if (source) {
    var d = E.sourceDisplay(source, settings.root, settings.mode);
    text = d.name + ' \u00B7 ' + d.detectedKey + ' \u00B7 ' + d.chords.length + ' chords, ' + d.bars + ' bars';
  }
  try {
    var obj = getObj('srcinfo');
    if (obj) { obj.message('set', text); }
  } catch (e) {
    post('dooblr-chords: could not update srcinfo: ' + e + '\n');
  }
  updateSourceBadge();
}

// Small chip on the main view so a loaded source is not hidden inside the panel.
function updateSourceBadge() {
  var text = '';
  badgeOn = false;
  if (source) {
    var d = E.sourceDisplay(source, settings.root, settings.mode);
    var kind = (settings.kind === 1) ? 'B' : 'VAR';
    text = kind + ' \u00B7 ' + d.name;
    badgeOn = true;
  }
  try {
    var obj = getObj('srcbadge');
    if (obj) {
      obj.message('set', text);
      obj.message('hidden', badgeOn ? 0 : 1);
    }
  } catch (e) {
    post('dooblr-chords: could not update srcbadge: ' + e + '\n');
  }
}

function soundingBuild() {
  if (isLive() && sched.started && sched.build) { return sched.build; }
  return current;
}

function sendState() {
  var view = soundingBuild();
  if (!view) { return; }
  var playIndex = playIndexForState();
  var state = {
    chords: view.display,
    heading: view.heading || (view.derived ? view.derived.heading : 'PROGRESSION'),
    key: view.keyName + (view.derived && view.derived.regionText ? ' \u00B7 ' + view.derived.regionText : ''),
    // The Root and Mode menus already show the key, so the display only
    // draws the region a B section moves to.
    region: (view.derived && view.derived.regionText) ? view.derived.regionText : '',
    seed: view.settings.seed,
    status: statusText,
    level: statusLevel,
    locked: lockCount(),
    source: (view.derived ? view.derived.source : null),
    derived: (view.derived ? view.derived.label : null),
    playIndex: playIndex,
    playmode: isLive() ? 1 : 0,
    lead: settings.lead ? 1 : 0
  };
  outlet(0, 'setstate', JSON.stringify(state));
  lastPlayIndex = playIndex;
  lastPlayCycle = sched.cycle;
}

function setActive(varname, on, annotation) {
  try {
    var obj = getObj(varname);
    if (!obj) { return; }
    obj.message('active', on ? 1 : 0);
    if (annotation) { obj.message('annotation', annotation); }
  } catch (e) {
    post('dooblr-chords: could not update ' + varname + ': ' + e + '\n');
  }
}

// Partly ignored controls are drawn at 60% opacity (the text colour alpha);
// fully ignored ones are deactivated, which uses the 38% inactive colours.
// `base` is the control's normal text colour: advanced controls (Seed) use
// the muted colour, so dimming must not turn them bright.
var TEXT_PRIMARY = [0.902, 0.910, 0.922];
var TEXT_MUTED = [0.541, 0.569, 0.612];
function setPartlyIgnored(varname, partly, annotation, base) {
  var c = base || TEXT_PRIMARY;
  try {
    var obj = getObj(varname);
    if (!obj) { return; }
    obj.message('textcolor', c[0], c[1], c[2], partly ? 0.6 : 1);
    if (annotation) { obj.message('annotation', annotation); }
  } catch (e) {
    post('dooblr-chords: could not update ' + varname + ': ' + e + '\n');
  }
}

var SEED_HINT = 'The seed makes a progression repeatable. The same seed and settings always give the same chords.';

function updateButtons() {
  var waiting = ' It is unavailable until the device has finished loading.';
  var live = isLive();
  setActive('generate', ready, BUTTON_HINTS.generate + (ready ? '' : waiting));
  setActive('write', ready && !live, live
    ? BUTTON_HINTS.write + ' It is dimmed because LIVE mode plays the progression in real time. Press TO CLIP to write the sounding progression, or switch to CLIP to use Write.'
    : BUTTON_HINTS.write + (ready ? '' : waiting));
  setActive('commit', ready && live, live
    ? BUTTON_HINTS.commit
    : BUTTON_HINTS.commit + ' It is dimmed in CLIP mode: switch to LIVE to write the sounding progression.');
  var canReroll = ready && lockCount() > 0;
  setActive('reroll', canReroll, BUTTON_HINTS.reroll +
    (canReroll ? '' : (ready ? ' It is dimmed because no chord is locked yet: click a chord block to lock it.' : waiting)));
  var allLocked = !!current && lockCount() === current.chords.length;
  setActive('useclip', ready, BUTTON_HINTS.useclip + (ready ? '' : waiting));
  setActive('clearsource', !!source, BUTTON_HINTS.clearsource + (source ? '' : ' It is dimmed because no source is loaded.'));
  setActive('kind', !!source, BUTTON_HINTS.kind + (source ? '' : ' It is dimmed because no source is loaded: drop a .mid file or press USE CLIP first.'));
  setPartlyIgnored('seed', allLocked, SEED_HINT +
    (allLocked ? ' Every chord is locked, so the seed only changes Humanize. Unlock a chord to use it fully.' : ''), TEXT_MUTED);
  var leadOn = !!settings.lead;
  setActive('density', ready && leadOn, leadOn
    ? 'Density sets how busy the lead line is: higher values use shorter notes and fewer rests.'
    : 'Density sets how busy the lead line is. It is dimmed because Lead is off: turn Lead on to use it.');
  setActive('notes', ready && !leadOn, leadOn
    ? BUTTON_HINTS.notes + ' It is dimmed because Lead is on: a lead line is monophonic, so the chord-type count does not apply.'
    : BUTTON_HINTS.notes);
  setActive('playmode', ready, BUTTON_HINTS.playmode + (ready ? '' : waiting));
  setActive('evolve', ready && live, live
    ? BUTTON_HINTS.evolve
    : BUTTON_HINTS.evolve + ' It is dimmed in CLIP mode: Evolve only runs while the device is playing a live progression.');
  setActive('buschan', ready, BUTTON_HINTS.buschan + (ready ? '' : waiting));
  setGenerateLabel(leadOn, live);
  setActive('rhythm', ready, BUTTON_HINTS.rhythm + (ready ? '' : waiting));
  setActive('rmode', ready && !!settings.rhythm, settings.rhythm
    ? BUTTON_HINTS.rmode
    : BUTTON_HINTS.rmode + ' It is dimmed because RHYTHM is off.');
  updateRhythmUi();
}

function setGenerateLabel(leadOn, live) {
  if (live === undefined) { live = isLive(); }
  var label = live ? (leadOn ? 'New Lead' : 'New Progression') : (leadOn ? 'Generate Lead' : 'Generate');
  try {
    var obj = getObj('generate');
    if (!obj) { return; }
    obj.message('text', label);
    obj.message('texton', label);
  } catch (e) {
    post('dooblr-chords: could not update the Generate label: ' + e + '\n');
  }
}


// ---- LIVE transport ---------------------------------------------------------

function applyPlayMode(previous) {
  var live = isLive();
  S.setEvolveEvery(sched, E.evolveEvery(settings.evolve));
  if (current) { setSchedBuild(current); }
  S.setLive(sched, live);
  if (live) {
    startClock();
    if (previous === 0 || previous === -1) {
      setStatus('info', 'LIVE: plays on the next bar when the transport is running. With RHYTHM B TRIGGER, incoming notes trigger the current chord and are consumed. TO CLIP writes the sounding progression to a Session slot.');
    }
  } else {
    silenceLive();
    startClock();
    if (previous === 1) {
      setStatus('info', 'CLIP: Generate writes a clip into the next empty slot. Receivers still follow this progression from the transport.');
    }
  }
}

function startClock() {
  if (clockTask || typeof Task === 'undefined') { return; }
  try {
    clockTask = new Task(tick, self);
    clockTask.interval = 10;
    clockTask['repeat'](); // Max Task API; bracket form so the ES5 scanner does not see String.repeat
  } catch (e) {
    clockTask = null;
    post('dooblr-chords: could not start the LIVE clock: ' + e + '\n');
  }
}

function stopClock() {
  if (!clockTask) { return; }
  try { clockTask.cancel(); } catch (e) {}
  clockTask = null;
}

function teardownLive() {
  silenceLive();
  stopClock();
  deviceObs = null;
}

function silenceLive() {
  flushRhythm();
  S.setLive(sched, false);
  var out = S.process(sched, { playing: false, beats: 0, barBeats: 4, tempo: 120 }, {});
  emitMidi(out);
  if (isLive()) { S.setLive(sched, true); }
}

function bindDevice() {
  if (typeof LiveAPI === 'undefined') { return; }
  try {
    deviceObs = new LiveAPI(onDevice, 'live_set this_device');
    deviceObs.property = 'is_active';
  } catch (e) {
    deviceObs = null;
    deferLater(bindDeviceRetry, 250);
  }
}

function onDevice(args) {
  inNotification++;
  try {
    var prop = args && args[0];
    var val = args && args[1];
    if (String(prop) === 'is_active' && Number(val) === 0) { defer(silenceLive); }
  } catch (e) {}
  inNotification--;
  if (deferQueue.length) { kickDefer(); }
}

function bindDeviceRetry() {
  if (!deviceObs) { bindDevice(); }
}

function readTransport() {
  if (typeof LiveAPI === 'undefined') { return null; }
  try {
    var api = new LiveAPI('live_set');
    if (!api || Number(api.id) === 0) { return null; }
    var playing = Number(firstValue(api.get('is_playing'))) === 1;
    var beats = Number(firstValue(api.get('current_song_time')));
    var tempo = Number(firstValue(api.get('tempo'))) || 120;
    var num = Number(firstValue(api.get('signature_numerator'))) || 4;
    var den = Number(firstValue(api.get('signature_denominator'))) || 4;
    if (!(den > 0)) { den = 4; }
    var barBeats = num * (4 / den);
    if (!(barBeats > 0)) { barBeats = 4; }
    if (isNaN(beats)) { beats = 0; }
    return { playing: playing, beats: beats, barBeats: barBeats, tempo: tempo };
  } catch (e) {
    return null;
  }
}

function emitMidi(out) {
  if (!out) { return; }
  var evs, i, ev;
  if (out.events && out.events.length) {
    evs = out.events;
  } else {
    evs = [];
    if (out.offs) { for (i = 0; i < out.offs.length; i++) { evs.push({ type: 'off', pitch: out.offs[i].pitch, velocity: 0 }); } }
    if (out.ons) { for (i = 0; i < out.ons.length; i++) { evs.push({ type: 'on', pitch: out.ons[i].pitch, velocity: out.ons[i].velocity }); } }
  }
  for (i = 0; i < evs.length; i++) {
    ev = evs[i];
    if (ev.type === 'off') { outlet(MIDI_OUT, 128, ev.pitch, 0); }
    else { outlet(MIDI_OUT, 144, ev.pitch, ev.velocity); }
  }
}

function evolveHook(prev, cycle) {
  var next = E.evolveBuild(prev, cycle, locks);
  if (next) { current = next; }
  return settings.rhythm ? mutedBuild(next) : next;
}

function processLiveClock(clockSnap, forceState) {
  var playing = !!(clockSnap && clockSnap.playing);
  if (lastTransportPlaying && !playing) { flushRhythm(); }
  lastTransportPlaying = playing;
  if (current && (!sched.build || (settings.rhythm && sched.build.notes && sched.build.notes.length))) {
    setSchedBuild(current);
  }
  var out = S.process(sched, clockSnap, { evolve: evolveHook });
  if (!settings.rhythm) { emitMidi(out); }
  if (sched.build && !settings.rhythm) { current = sched.build; }
  if (isTriggerMode()) { maybeEndTriggerOnChange(); }
  if (isChangesMode()) { maybeArmChanges(clockSnap); }
  if (out && (forceState || out.chordIndex !== lastPlayIndex || out.cycle !== lastPlayCycle || out.started !== !!sched.started ||
      (isChangesMode() && chgPlayer.index !== lastPlayIndex))) {
    sendState();
  }
  return out;
}

function maybeEndTriggerOnChange() {
  var idx, evs;
  idx = currentChordIndex();
  if (lastSoundIndex >= 0 && idx !== lastSoundIndex) {
    evs = DC.rhythm.triggerChordChange(trigPlayer);
    emitMidi({ events: evs });
    closeOpenTriggers(nowBeats());
  }
  lastSoundIndex = idx;
}

function maybeArmChanges(clockSnap) {
  var evs, pitches, vel, build;
  if (!clockSnap) { return; }
  if (!clockSnap.playing) {
    if (changesArmed) { evs = DC.rhythm.changesFlush(chgPlayer); emitMidi({ events: evs }); changesArmed = false; }
    return;
  }
  if (changesArmed) { return; }
  build = soundingBuild() || current;
  if (!build) { return; }
  pitches = E.voicingPitches(build, 0, { lead: settings.lead });
  vel = settings.velocity;
  evs = DC.rhythm.changesStart(chgPlayer, pitches, vel);
  emitMidi({ events: evs });
  changesArmed = true;
  changeLog.push({ beats: clockSnap.beats, index: 0 });
  lastSoundIndex = 0;
  sendState();
  broadcastHarmony(clockSnap, true);
}

function tick() {
  var clockSnap = readTransport();
  if (clockSnap) { lastClockSnap = clockSnap; }
  if (isLive()) {
    if (!clockSnap) { broadcastHarmony(null, false); return; }
    processLiveClock(clockSnap, false);
  } else {
    var playing = !!(clockSnap && clockSnap.playing);
    if (lastTransportPlaying && !playing) { flushRhythm(); }
    lastTransportPlaying = playing;
    if (isTriggerMode()) { maybeEndTriggerOnChange(); }
    if (liveReady && settings.rhythm && !inNotification) { maybePollClip(clockSnap); }
  }
  broadcastHarmony(clockSnap, false);
}

// Tests and a manual bang can step the clock without a Task.
function clock(playing, beats, barBeats, tempo) {
  var snap = {
    playing: !!playing,
    beats: typeof beats === 'number' ? beats : 0,
    barBeats: barBeats > 0 ? barBeats : 4,
    tempo: tempo > 0 ? tempo : 120
  };
  lastClockSnap = snap;
  var out;
  if (isLive()) {
    out = processLiveClock(snap, true);
  } else if (isTriggerMode()) {
    maybeEndTriggerOnChange();
  }
  broadcastHarmony(snap, true);
  return out;
}

function broadcastHarmony(clockSnap, force) {
  var P = DC.protocol;
  var build = soundingBuild() || current;
  if (!build || !P) { return; }
  var playing = !!(clockSnap && clockSnap.playing);
  var beats = (clockSnap && typeof clockSnap.beats === 'number') ? clockSnap.beats : 0;
  var opts = { playing: playing, beats: beats, channel: settings.buschan };
  var idx = playIndexForState();
  if (idx >= 0) {
    opts.index = idx;
    if (isLive() && (sched.started || isChangesMode() || isTriggerMode())) { opts.playing = true; }
  }
  var payload = P.fromBuild(build, opts);
  if (!payload) { return; }
  var id = P.identity(payload);
  var now = (typeof Date !== 'undefined' && Date.now) ? Date.now() : 0;
  if (!force && id === lastHarmonyId && now && (now - lastHarmonyAt) < 250) { return; }
  lastHarmonyId = id;
  lastHarmonyAt = now;
  outlet(BUS_OUT, P.encode(payload));
}

// Incoming bus messages (hello from a receiver on this channel).
function bus() {
  var raw = Array.prototype.slice.call(arguments).join(' ');
  var msg = DC.protocol.decode(raw);
  if (!msg) { return; }
  if (msg.type === 'hello' && DC.protocol.clampChan(msg.ch) === settings.buschan) {
    broadcastHarmony(readTransport(), true);
  }
}

// ---- Live API ---------------------------------------------------------------

function listFromArgs(args) {
  var a = [], i;
  if (typeof arrayfromargs === 'function') { return arrayfromargs(args); }
  for (i = 0; i < args.length; i++) { a.push(args[i]); }
  return a;
}

function passMidi(a) {
  var args = [MIDI_OUT], i;
  if (typeof outlet === 'undefined' || !a || !a.length) { return; }
  for (i = 0; i < a.length; i++) { args.push(a[i]); }
  outlet.apply(null, args);
}

function isNoteStatus(st) {
  st = st & 0xF0;
  return st === 0x90 || st === 0x80;
}

function midiDataBytes(st) {
  var hi = st & 0xF0;
  if (hi === 0xC0 || hi === 0xD0) { return 1; }
  if (st >= 0xF0) {
    if (st === 0xF1 || st === 0xF3) { return 1; }
    if (st === 0xF2) { return 2; }
    return 0;
  }
  return 2;
}

// Max midiin emits raw MIDI one byte at a time, with running status.
// Never pass a lone data byte to midiout: after a note-on list that
// leaves running status, a stray velocity (often 80-127) would start
// a hanging high note.
function feedMidiByte(b) {
  b = Math.round(+b) & 0xFF;
  if (b >= 0xF8) { return; }
  if (b >= 0x80) {
    midiRaw.status = b;
    midiRaw.data = [];
    midiRaw.need = midiDataBytes(b);
    if (midiRaw.need === 0 && b !== 0xF0 && b !== 0xF7) { passMidi([b]); }
    return;
  }
  if (!(midiRaw.status >= 0x80) || midiRaw.need <= 0) { return; }
  midiRaw.data.push(b);
  if (midiRaw.data.length >= midiRaw.need) {
    var msg = [midiRaw.status], i;
    for (i = 0; i < midiRaw.data.length; i++) { msg.push(midiRaw.data[i]); }
    midiRaw.data = [];
    handleMidiIn(msg);
  }
}

function midiin() {
  var a = listFromArgs(arguments), i;
  if (a.length >= 2 && isNoteStatus(Number(a[0]))) {
    handleMidiIn(a);
    return;
  }
  if (a.length >= 2 && Number(a[0]) >= 0x80 && Number(a[0]) < 0xF8) {
    handleMidiIn(a);
    return;
  }
  for (i = 0; i < a.length; i++) { feedMidiByte(a[i]); }
}

// midiparse outlet 0: pitch, velocity (velocity 0 is a note-off).
function midinote(pitch, vel) {
  if (pitch instanceof Array) { vel = pitch[1]; pitch = pitch[0]; }
  handleNoteEvent(Math.round(+pitch), Math.round(+vel || 0));
}

function handleNoteEvent(pitch, vel) {
  if (isNaN(pitch) || pitch < 0 || pitch > 127) { return; }
  if (!isTriggerMode()) {
    passMidi((vel > 0) ? [144, pitch, vel] : [128, pitch, 0]);
  }
  if (!settings.rhythm) { return; }
  if (vel > 0) { onRhythmNoteOn(pitch, vel); }
  else { onRhythmNoteOff(pitch); }
}

function handleMidiIn(a) {
  var st, pitch, vel;
  if (!a || !a.length) { return; }
  st = Number(a[0]);
  if (!isNoteStatus(st) || a.length < 2) {
    if (!isNoteStatus(st) && st >= 0x80) { passMidi(a); }
    return;
  }
  pitch = Number(a[1]);
  vel = (a.length > 2) ? Number(a[2]) : 0;
  if ((st & 0xF0) === 0x80) { vel = 0; }
  handleNoteEvent(pitch, vel);
}

function onRhythmNoteOn(pitch, vel) {
  var build, idx, pitches, evs, outVel, chordCount;
  build = soundingBuild() || current;
  if (!build) { return; }
  if (isTriggerMode()) {
    idx = currentChordIndex();
    pitches = E.voicingPitches(build, idx, { lead: settings.lead });
    outVel = DC.rhythm.scaleVelocity(vel, settings.velocity);
    evs = DC.rhythm.triggerOn(trigPlayer, nowMs(), pitch, outVel, pitches);
    emitMidi({ events: evs });
    if (!openTrigBeats[String(pitch)]) {
      openTrigBeats[String(pitch)] = { start: nowBeats(), velocity: vel, chord: idx };
    }
    lastSoundIndex = idx;
    broadcastHarmony(lastClockSnap, true);
    return;
  }
  if (isChangesMode()) {
    chordCount = (build.chords && build.chords.length) ? build.chords.length : 0;
    if ((!lastClockSnap || !lastClockSnap.playing) && chgPlayer.index < 0) {
      if (!DC.rhythm.passesFollow(vel, settings.follow)) { return; }
      evs = DC.rhythm.changesStart(chgPlayer, E.voicingPitches(build, 0, { lead: settings.lead }), settings.velocity);
      emitMidi({ events: evs });
      changeLog.push({ beats: nowBeats(), index: 0 });
      lastSoundIndex = 0;
      sendState();
      broadcastHarmony(lastClockSnap, true);
      return;
    }
    idx = (chgPlayer.index < 0) ? 0 : ((chgPlayer.index + 1) % Math.max(1, chordCount));
    evs = DC.rhythm.changesHit(chgPlayer, nowMs(), vel, settings.follow, chordCount, E.voicingPitches(build, idx, { lead: settings.lead }), settings.velocity);
    if (evs && evs.length) {
      emitMidi({ events: evs });
      changeLog.push({ beats: nowBeats(), index: chgPlayer.index });
      lastSoundIndex = chgPlayer.index;
      sendState();
      broadcastHarmony(lastClockSnap, true);
    }
  }
}

function onRhythmNoteOff(pitch) {
  var evs, rec, end;
  if (isTriggerMode()) {
    evs = DC.rhythm.triggerOff(trigPlayer, nowMs(), pitch);
    emitMidi({ events: evs });
    rec = openTrigBeats[String(pitch)];
    if (rec) {
      end = nowBeats();
      triggerLog.push({
        start: rec.start,
        duration: Math.max(0.0625, end - rec.start),
        velocity: rec.velocity,
        chord: rec.chord
      });
      delete openTrigBeats[String(pitch)];
    }
  }
}

function closeOpenTriggers(endBeats) {
  var k, rec;
  for (k in openTrigBeats) {
    if (!openTrigBeats.hasOwnProperty(k)) { continue; }
    rec = openTrigBeats[k];
    triggerLog.push({
      start: rec.start,
      duration: Math.max(0.0625, endBeats - rec.start),
      velocity: rec.velocity,
      chord: rec.chord
    });
  }
  openTrigBeats = {};
}

function midilearn(pitch, vel) {
  if (pitch instanceof Array) { vel = pitch[1]; pitch = pitch[0]; }
  if (!liveReady || !isLive() || !settings.rhythm || settings.rlock) { return; }
  var beats = lastClockSnap && typeof lastClockSnap.beats === 'number' ? lastClockSnap.beats : 0;
  if (!lastClockSnap || !lastClockSnap.playing) { return; }
  DC.rhythm.setLearnWindow(learnBuf, DC.rhythm.learnBars(settings.rlearn), lastClockSnap.barBeats || 4);
  DC.rhythm.learnNote(learnBuf, pitch, vel, beats);
  if (!(vel > 0)) { snapshotLearn(true); }
}

function snapshotLearn(rebuild) {
  if (!isLive() || !settings.rhythm || settings.rlock) { return; }
  if (!lastClockSnap) { return; }
  DC.rhythm.setLearnWindow(learnBuf, DC.rhythm.learnBars(settings.rlearn), lastClockSnap.barBeats || 4);
  var snap = DC.rhythm.learnSnapshot(learnBuf, lastClockSnap.beats);
  var pat = DC.rhythm.extractPattern(snap.notes, {
    gridBeats: DC.rhythm.gridBeats(settings.rgrid),
    lengthBeats: snap.lengthBeats,
    barBeats: lastClockSnap.barBeats || 4
  });
  if (adoptPattern(pat) && rebuild) {
    refresh();
    if (sched.started && sched.playing) { queueLiveBuild(current, 'chord'); }
  }
}

function reextractPattern() {
  if (isLive()) { snapshotLearn(true); }
  else if (liveReady) { pullClipPattern(); refresh(); }
}

function adoptPattern(pat) {
  var id = DC.rhythm.patternId(pat);
  if (id === lastPatternId) { return false; }
  compPattern = (pat && !pat.empty) ? pat : null;
  lastPatternId = id;
  return true;
}

function maybePollClip(clockSnap) {
  clipPollTicks += 1;
  if (clipPollTicks < 50) { return; } // ~500 ms at a 10 ms tick
  clipPollTicks = 0;
  if (pullClipPattern()) { refresh(); }
}

function pullClipPattern() {
  if (!liveReady || isLive() || !settings.rhythm) { return false; }
  if (inNotification) { defer(function () { if (pullClipPattern()) { refresh(); } }); return false; }
  if (typeof LiveAPI === 'undefined') { return adoptClipRhythm(null, 0); }
  try {
    var clip = findRhythmClip();
    if (!clip) { return adoptClipRhythm(null, 0); }
    var range = clipRange(clip);
    var notes = readClipNotes(clip, range);
    var sig = String(clip.id) + ':' + range.start + ':' + range.length + ':' + (notes ? notes.length : 0) + ':' + settings.rmode + ':' + settings.follow;
    var same = (sig === lastClipSig);
    lastClipSig = sig;
    adoptClipRhythm(notes || [], range.length);
    return !same;
  } catch (e) {
    post('dooblr-chords: could not read rhythm clip: ' + e + '\n');
    return false;
  }
}

function adoptClipRhythm(notes, lengthBeats) {
  var tempo = (lastClockSnap && lastClockSnap.tempo) ? lastClockSnap.tempo : 120;
  var window = DC.rhythm.windowBeats(tempo, 10);
  var trigs = (notes && notes.length) ? DC.rhythm.collapseTriggers(notes, { windowBeats: window, follow: 100, tempo: tempo }) : [];
  var chg = (notes && notes.length) ? DC.rhythm.changeSlotsFromNotes(notes, {
    lengthBeats: lengthBeats,
    follow: settings.follow,
    windowBeats: window,
    tempo: tempo,
    chordCount: settings.length
  }) : null;
  var beforeT = lastTriggers ? lastTriggers.length : 0;
  var beforeC = lastChangeSet && lastChangeSet.slots ? lastChangeSet.slots.length : 0;
  lastTriggers = (trigs && trigs.length) ? trigs : null;
  lastChangeSet = (chg && chg.slots && chg.slots.length) ? chg : null;
  var afterT = lastTriggers ? lastTriggers.length : 0;
  var afterC = lastChangeSet && lastChangeSet.slots ? lastChangeSet.slots.length : 0;
  return afterT !== beforeT || afterC !== beforeC;
}

function clipOfSlot(track, index) {
  if (!(index >= 0)) { return null; }
  var slot = new LiveAPI(track.unquotedpath + ' clip_slots ' + index);
  if (!slot || Number(slot.id) === 0) { return null; }
  if (Number(firstValue(slot.get('has_clip'))) !== 1) { return null; }
  var clip = new LiveAPI(slot.unquotedpath + ' clip');
  if (!clip || Number(clip.id) === 0) { return null; }
  if (Number(firstValue(clip.get('is_midi_clip'))) !== 1) { return null; }
  return clip;
}

function findRhythmClip() {
  var track = findTrack();
  if (!track) { return null; }
  var clip = clipOfSlot(track, Number(firstValue(track.get('playing_slot_index'))));
  if (clip) { return clip; }
  clip = clipOfSlot(track, Number(firstValue(track.get('fired_slot_index'))));
  if (clip) { return clip; }
  try {
    var slot = new LiveAPI('live_set view highlighted_clip_slot');
    if (slot && Number(slot.id) !== 0 && Number(firstValue(slot.get('has_clip'))) === 1) {
      var parent = new LiveAPI(slot.unquotedpath + ' canonical_parent');
      if (parent && Number(parent.id) === Number(track.id)) {
        clip = new LiveAPI(slot.unquotedpath + ' clip');
        if (clip && Number(clip.id) !== 0 && Number(firstValue(clip.get('is_midi_clip'))) === 1) { return clip; }
      }
    }
  } catch (e) {}
  return null;
}

function readClipNotes(clip, range) {
  var raw, notes;
  try {
    raw = clip.call('get_notes_extended', 0, 128, range.start, range.length);
    notes = parseNotesExtended(raw, range);
    if (notes) { return notes; }
  } catch (e) {}
  try {
    raw = clip.call('get_notes', range.start, 0, range.length, 128);
    notes = parseNotesLegacy(raw, range);
    if (notes) { return notes; }
  } catch (e2) {}
  return [];
}

function parseNotesExtended(raw, range) {
  if (raw instanceof Array) { raw = raw.join(' '); }
  var parsed = JSON.parse(String(raw));
  var src = (parsed && parsed.notes) ? parsed.notes : [];
  var out = [], i, n, st;
  for (i = 0; i < src.length; i++) {
    n = src[i];
    st = Number(n.start_time) - range.start;
    if (st < -1e-6 || st >= range.length) { continue; }
    out.push({
      pitch: n.pitch, start_time: Math.max(0, st), duration: Number(n.duration),
      velocity: n.velocity, mute: n.mute
    });
  }
  return out;
}

function flattenAtoms(raw) {
  var out = [], i;
  if (raw == null) { return out; }
  if (typeof raw === 'string') { return String(raw).split(/\s+/); }
  if (!(raw instanceof Array)) { return [raw]; }
  for (i = 0; i < raw.length; i++) {
    if (raw[i] instanceof Array) { out = out.concat(flattenAtoms(raw[i])); }
    else { out.push(raw[i]); }
  }
  return out;
}

function parseNotesLegacy(raw, range) {
  var atoms = flattenAtoms(raw), out = [], i, tok, pitch, start, dur, vel, muted, st;
  for (i = 0; i < atoms.length; i++) {
    tok = String(atoms[i]);
    if (tok === 'note') {
      pitch = Number(atoms[i + 1]);
      start = Number(atoms[i + 2]);
      dur = Number(atoms[i + 3]);
      vel = Number(atoms[i + 4]);
      muted = Number(atoms[i + 5]);
      i += 5;
      st = start - range.start;
      if (st < -1e-6 || st >= range.length) { continue; }
      out.push({ pitch: pitch, start_time: Math.max(0, st), duration: dur, velocity: vel, mute: muted ? 1 : 0 });
    }
  }
  return out;
}

// The clip in the Detail View, else the clip in the highlighted slot.
function findSourceClip() {
  var paths = ['live_set view detail_clip', 'live_set view highlighted_clip_slot clip'];
  for (var i = 0; i < paths.length; i++) {
    try {
      var c = new LiveAPI(paths[i]);
      if (c && Number(c.id) !== 0) { return c; }
    } catch (e) {
      post('dooblr-chords: ' + paths[i] + ': ' + e + '\n');
    }
  }
  return null;
}

// The looped region if looping, else start to end marker. Beats.
function clipRange(clip) {
  var looping = Number(firstValue(clip.get('looping'))) === 1;
  var a = Number(firstValue(clip.get(looping ? 'loop_start' : 'start_marker')));
  var b = Number(firstValue(clip.get(looping ? 'loop_end' : 'end_marker')));
  if (!(b > a)) { a = 0; b = Number(firstValue(clip.get('length'))) || 16; }
  return { start: a, length: b - a };
}

function firstValue(v) {
  if (v instanceof Array) { return v.length ? v[0] : 0; }
  return v;
}

function findTrack() {
  var obj = new LiveAPI('this_device');
  for (var depth = 0; depth < 10; depth++) {
    obj = new LiveAPI(obj.unquotedpath + ' canonical_parent');
    if (!obj || Number(obj.id) === 0) { return null; }
    if (obj.type === 'Track') { return obj; }
  }
  return null;
}

function findEmptySlot(track) {
  var count = track.getcount('clip_slots');
  for (var i = 0; i < count; i++) {
    var slot = new LiveAPI(track.unquotedpath + ' clip_slots ' + i);
    if (Number(firstValue(slot.get('has_clip'))) === 0) { return { api: slot, index: i }; }
  }
  return null;
}

function countNotes(clip, lengthBeats) {
  try {
    var raw = clip.call('get_notes_extended', 0, 128, 0, lengthBeats);
    if (raw instanceof Array) { raw = raw.join(' '); }
    var parsed = JSON.parse(String(raw));
    return parsed.notes ? parsed.notes.length : -1;
  } catch (e) {
    return -1; // cannot verify
  }
}

// Live 11+: add_new_notes with a dictionary. Falls back to the older
// set_notes / notes / note / done sequence if the new call adds nothing.
function addNotes(clip, notes, lengthBeats) {
  var method = 'add_new_notes';
  try {
    clip.call('add_new_notes', { notes: notes });
  } catch (e) {
    post('dooblr-chords: add_new_notes failed: ' + e + '\n');
  }
  var n = countNotes(clip, lengthBeats);
  if (n === notes.length || (n < 0 && notes.length === 0)) { return method; }
  if (n < 0) { return method + ' (unverified)'; }

  method = 'set_notes';
  try {
    if (n > 0) { clip.call('remove_notes_extended', 0, 128, 0, lengthBeats); }
    clip.call('set_notes');
    clip.call('notes', notes.length);
    for (var i = 0; i < notes.length; i++) {
      var x = notes[i];
      clip.call('note', x.pitch, x.start_time.toFixed(4), x.duration.toFixed(4), x.velocity, x.mute ? 1 : 0);
    }
    clip.call('done');
  } catch (e2) {
    post('dooblr-chords: set_notes failed: ' + e2 + '\n');
    return null;
  }
  n = countNotes(clip, lengthBeats);
  return (n === notes.length || n < 0) ? method : null;
}

function slotsFromChangeLog(log, lengthBeats) {
  var slots = [], i, start, end, evs;
  evs = (log || []).slice();
  evs.sort(function (a, b) { return a.beats - b.beats; });
  if (!evs.length || !(lengthBeats > 0)) { return null; }
  for (i = 0; i < evs.length; i++) {
    start = evs[i].beats;
    end = (i + 1 < evs.length) ? evs[i + 1].beats : (start + lengthBeats);
    if (end <= start) { end = start + 0.25; }
    slots.push({ start: start, duration: end - start, end: end, chord: evs[i].index });
  }
  return slots;
}

function buildForCommit() {
  var build = soundingBuild() || current;
  var o, copy, notes, slots, lengthBeats, R = DC.rhythm;
  if (!build) { return null; }
  if (!settings.rhythm) { return build; }
  copy = shallowCopy(build);
  o = build.settings || settings;
  if (isTriggerMode() && triggerLog.length) {
    closeOpenTriggers(nowBeats());
    notes = R.triggerClipNotes(build.voicings, harmonicOf(build).slots, triggerLog, { velocity: o.velocity, lead: o.lead });
    copy.notes = E.transposeMidiNotes(notes, o.octave);
    return copy;
  }
  if (isChangesMode() && changeLog.length) {
    lengthBeats = build.lengthBeats || 16;
    slots = slotsFromChangeLog(changeLog, lengthBeats);
    if (slots && slots.length) {
      notes = R.notesForCycledSlots(build.voicings, slots, { velocity: o.velocity, humanize: o.humanize, seed: o.seed });
      copy.notes = E.transposeMidiNotes(notes, o.octave);
      copy.slots = slots;
      return copy;
    }
  }
  return build;
}

function writeClip(build, opts) {
  build = build || current;
  opts = opts || {};
  if (!build) { return false; }
  if (inNotification) {
    defer(function () { writeClip(build, opts); });
    return false;
  }
  var track = findTrack();
  if (!track) {
    setStatus('warn', 'Could not find this track, so no clip was written.');
    sendState();
    return false;
  }
  var slot = findEmptySlot(track);
  if (!slot) {
    setStatus('warn', 'Every clip slot on this track is full. Add a scene, then press Write or TO CLIP.');
    sendState();
    return false;
  }
  slot.api.call('create_clip', build.lengthBeats);
  var clip = new LiveAPI(slot.api.unquotedpath + ' clip');
  if (!clip || Number(clip.id) === 0) {
    setStatus('warn', 'Live did not create a clip in slot ' + (slot.index + 1) + '.');
    sendState();
    return false;
  }
  var name = build.clipName || '';
  if (opts.tag) { name = name + ' · ' + opts.tag; }
  clip.set('name', name);
  var method = addNotes(clip, build.notes, build.lengthBeats);
  if (!method) {
    setStatus('warn', 'Clip in slot ' + (slot.index + 1) + ' has no notes: see the Max window.');
  } else {
    setStatus('ok', 'Wrote ' + name + ' to slot ' + (slot.index + 1) + '.');
  }
  sendState();
  return !!method;
}
