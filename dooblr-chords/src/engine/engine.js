// dooblr-chords engine: facade used by the Max glue and the tests (ES5).
var DC = (typeof DC !== 'undefined') ? DC : {};

DC.engine = (function () {
  var T = DC.theory, C = DC.chords, G = DC.generator, V = DC.voicing, RN = DC.render;
  var A = DC.analysis, DV = DC.derive, MF = DC.midifile, L = DC.lead;

  var VERSION = '0.11.1';
  var KINDS = [{ id: 'var', label: 'VAR', long: 'Variation' }, { id: 'b', label: 'B', long: 'B section' }];
  var DURATIONS = [
    { label: '1/2', beats: 2 },
    { label: '1', beats: 4 },
    { label: '2', beats: 8 }
  ];
  var SEED_MAX = 99999;

  var DEFAULTS = {
    root: 0, mode: 1, length: 4, duration: 1, color: 35, chromatic: 10,
    register: 60, spread: 25, bass: 1, velocity: 100, humanize: 0, seed: 1, kind: 0,
    lead: 0, density: 50, notes: 3,
    playmode: 0, evolve: 0, buschan: 0, spice: 35, octave: 0,
    rhythm: 0, follow: 100, rgrid: 0, rlearn: 1, rlock: 0, rmode: 1
  };

  function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

  // Engine notes: 3 = triad, 4 = 7th, 5 = 9th, 6 = 11th (or 13 if 11 clashes).
  // The live.tab enum is TRI, 7TH, 9TH, 11TH (indices 0..3).
  var NOTES_LABELS = { 3: 'TRI', 4: '7th', 5: '9th', 6: '11th' };
  function notesFromTab(i) {
    i = Math.round(+i || 0);
    if (i < 0) { i = 0; }
    if (i > 3) { i = 3; }
    return i + 3;
  }
  function tabFromNotes(n) { return clamp(Math.round(n), 3, 6) - 3; }
  function normalizeNotes(v) {
    var n = Math.round(+v || 0);
    if (n <= 2) { return 3; }
    return clamp(n, 3, 6);
  }
  function notesLabel(n) { return NOTES_LABELS[normalizeNotes(n)] || 'TRI'; }

  function normalize(s) {
    var o = {}, k;
    for (k in DEFAULTS) { if (DEFAULTS.hasOwnProperty(k)) { o[k] = (s && s[k] !== undefined && s[k] !== null) ? +s[k] : DEFAULTS[k]; } }
    o.root = T.mod12(Math.round(o.root));
    o.mode = clamp(Math.round(o.mode), 0, T.MODES.length - 1);
    o.length = clamp(Math.round(o.length), 2, 16);
    o.duration = clamp(Math.round(o.duration), 0, DURATIONS.length - 1);
    o.color = clamp(Math.round(o.color), 0, 100);
    o.chromatic = clamp(Math.round(o.chromatic), 0, 100);
    o.register = clamp(Math.round(o.register), 36, 72);
    o.spread = clamp(o.spread, 0, 100);
    o.bass = o.bass ? 1 : 0;
    o.velocity = clamp(Math.round(o.velocity), 1, 127);
    o.humanize = clamp(o.humanize, 0, 100);
    o.seed = clamp(Math.round(o.seed), 1, SEED_MAX);
    o.kind = clamp(Math.round(o.kind), 0, KINDS.length - 1);
    o.lead = o.lead ? 1 : 0;
    o.density = clamp(Math.round(o.density), 0, 100);
    o.notes = normalizeNotes(o.notes);
    o.playmode = o.playmode ? 1 : 0;
    o.evolve = clamp(Math.round(o.evolve), 0, 3);
    o.buschan = clamp(Math.round(o.buschan), 0, 3);
    o.spice = clamp(Math.round(o.spice), 0, 100);
    o.octave = clamp(Math.round(o.octave), -2, 2);
    o.rhythm = o.rhythm ? 1 : 0;
    o.follow = clamp(Math.round(o.follow), 0, 100);
    o.rgrid = o.rgrid ? 1 : 0;
    o.rlearn = clamp(Math.round(o.rlearn), 0, 2);
    o.rlock = o.rlock ? 1 : 0;
    o.rmode = o.rmode ? 1 : 0;
    return o;
  }

  // The main-view Octave tab is -2, -1, 0, +1, +2 (indices 0..4).
  // The engine and the saved musical value are whole octaves -2..+2.
  function octaveFromTab(i) { return clamp(Math.round(+i || 0), 0, 4) - 2; }
  function tabFromOctave(n) { return clamp(Math.round(+n || 0), -2, 2) + 2; }

  function clampMidi(p) {
    p = Math.round(+p);
    if (p < 0) { return 0; }
    if (p > 127) { return 127; }
    return p;
  }

  // Shift generated clip / LIVE notes by whole octaves and clamp to MIDI 0..127.
  // Pitch classes are unchanged unless a note hits the 0 or 127 wall.
  // Voicings are left alone so the harmony bus (pitch classes, bassMidi at
  // register) stays correct for receivers.
  function transposeMidiNotes(notes, oct) {
    var d = Math.round(+oct || 0) * 12, i, n, k, out;
    if (!notes || !notes.length) { return notes; }
    if (!d) { return notes; }
    out = [];
    for (i = 0; i < notes.length; i++) {
      n = {};
      for (k in notes[i]) { if (notes[i].hasOwnProperty(k)) { n[k] = notes[i][k]; } }
      n.pitch = clampMidi(notes[i].pitch + d);
      out.push(n);
    }
    return out;
  }

  // MIDI pitches of the voicing at index, unique, octave-shifted, Lead = top note.
  function voicingPitches(build, index, opts) {
    opts = opts || {};
    if (!build || !build.voicings || !build.voicings.length) { return []; }
    var n = build.voicings.length;
    var i = Math.round(+index || 0) % n;
    if (i < 0) { i += n; }
    var list = build.voicings[i].notes || [];
    var seen = {}, out = [], j, p, raw, oct = (build.settings && build.settings.octave) ? build.settings.octave : 0;
    var lead = (opts.lead !== undefined) ? opts.lead : (build.settings && build.settings.lead);
    for (j = 0; j < list.length; j++) {
      raw = list[j];
      if (raw != null && typeof raw === 'object' && raw.pitch != null) { raw = raw.pitch; }
      raw = +raw;
      if (isNaN(raw)) { continue; }
      p = clampMidi(raw + oct * 12);
      if (!seen[p]) { seen[p] = 1; out.push(p); }
    }
    out.sort(function (a, b) { return a - b; });
    if (lead && out.length) { return [out[out.length - 1]]; }
    return out;
  }

  function octaveSuffix(o) {
    if (!o || !o.octave) { return ''; }
    return ' \u00B7 ' + (o.octave > 0 ? ('+' + o.octave) : String(o.octave));
  }

  function rhythmSuffix(o) {
    if (!(o && o.rhythm)) { return ''; }
    return o.rmode ? ' \u00B7 TRIG' : ' \u00B7 CHG';
  }

  // "C min · 4 · TRI · Col35 Chr10"  (ASCII key name; the dot is U+00B7)
  function clipName(s) {
    var o = normalize(s);
    var name = T.keyNameAscii(o.root, o.mode) + ' ' + T.MODES[o.mode].short + ' \u00B7 ' + o.length +
      ' \u00B7 ' + notesLabel(o.notes) + ' \u00B7 Col' + o.color + ' Chr' + o.chromatic + octaveSuffix(o) +
      rhythmSuffix(o);
    return o.lead ? ('Lead \u00B7 ' + name) : name;
  }

  function newSeed(u) { return 1 + Math.floor(u * SEED_MAX); }

  // Clip name for a derived clip: "riff · VAR · A min · TRI · Col35 Chr10" or
  // "riff · B III · A min · 9th · Col35 Chr10". The source name is shortened.
  function derivedClipName(o, source, region) {
    var nm = String((source && source.name) || 'Clip');
    if (nm.length > 18) { nm = nm.substring(0, 17) + '\u2026'; }
    var kind = KINDS[o.kind].label + (o.kind === 1 && region ? ' ' + region.id.replace(/\u266D/g, 'b') : '');
    var name = nm + ' \u00B7 ' + kind + ' \u00B7 ' + T.keyNameAscii(o.root, o.mode) + ' ' + T.MODES[o.mode].short +
      ' \u00B7 ' + notesLabel(o.notes) + ' \u00B7 Col' + o.color + ' Chr' + o.chromatic + octaveSuffix(o) +
      rhythmSuffix(o);
    return o.lead ? ('Lead \u00B7 ' + name) : name;
  }

  // Read a Standard MIDI File (array of byte values) into a source analysis.
  function sourceFromMidi(bytes, name) {
    var smf = MF.parse(bytes);
    return analyzeSource(smf.notes, { lengthBeats: smf.lengthBeats, name: name || smf.name });
  }

  // Analyse clip notes ({pitch, start | start_time, duration, velocity, mute}).
  // Throws an Error with a readable message when no chords are found.
  function analyzeSource(notes, opts) {
    var an = A.analyze(notes, opts);
    an.keyName = T.keyName(an.key.root, an.key.mode) + ' ' + T.MODES[an.key.mode].name;
    return an;
  }

  // What the display shows about the source, read in the key (root, mode).
  function sourceDisplay(an, root, mode) {
    var ch = A.toChords(an, root, mode), names = [], romans = [];
    for (var i = 0; i < ch.length; i++) { names.push(C.name(ch[i], root, mode)); romans.push(C.roman(ch[i])); }
    return {
      name: an.name || 'Clip', detectedKey: an.keyName, key: T.keyName(root, mode) + ' ' + T.MODES[mode].name,
      chords: names, romans: romans, bars: an.lengthBeats / 4
    };
  }

  // Build everything a host needs: chords (with display names), voicings,
  // clip notes, clip length in beats and clip name.
  // source (optional): { analysis, keep: { rhythm } }. With a source the
  // progression is a VARIATION or B SECTION of it (settings.kind) instead of
  // a fresh one; Length equal to the source's chord count keeps its rhythm.
  
  var PLAYMODES = ['CLIP', 'LIVE'];
  var EVOLVE_LABELS = ['Off', '1 cycle', '2 cycles', '4 cycles'];
  var EVOLVE_EVERY = [0, 1, 2, 4];
  function evolveEvery(tab) { return EVOLVE_EVERY[clamp(Math.round(+tab || 0), 0, 3)]; }

  // Rebuild a progression after a light Evolve mutation. Keeps slots, length,
  // ending, and heading; only inner unlocked chords may change.
  function evolveBuild(prev, cycle, locks) {
    if (!prev || !prev.chords || !prev.chords.length) { return prev; }
    var o = normalize(prev.settings), i;
    var ev = DV.evolveChords(prev.chords, o, locks, o.seed, cycle);
    var chords = ev.chords, changed = ev.changed;
    var beats = DURATIONS[o.duration].beats;
    var slots = null, lengthBeats = prev.lengthBeats;
    if (prev.slots && prev.slots.length) {
      slots = [];
      for (i = 0; i < prev.slots.length; i++) {
        slots.push({ start: prev.slots[i].start, duration: prev.slots[i].duration, end: prev.slots[i].start + prev.slots[i].duration });
      }
    } else if (prev.display && prev.display.length && prev.display[0].beats) {
      var t = 0;
      slots = [];
      for (i = 0; i < prev.display.length; i++) {
        var d = prev.display[i].beats;
        slots.push({ start: t, duration: d, end: t + d });
        t += d;
      }
    }
    for (i = 0; i < chords.length; i++) { C.applyNotes(chords[i], o.notes); }
    var vopts = { register: o.register, spread: o.spread, bass: o.bass, notes: o.notes };
    var voicings = V.voiceAll(chords, o.root, vopts);
    var extras = {
      triggers: (prev && prev.triggers) || null,
      changeSlots: (prev && prev.changeSlots) || null
    };
    var notes = renderChordNotes(o, chords, voicings, beats, slots, lengthBeats, extras);
    notes = transposeMidiNotes(notes, o.octave);
    var display = [];
    for (i = 0; i < chords.length; i++) {
      var ch = chords[i];
      display.push({
        name: C.name(ch, o.root, o.mode), roman: C.roman(ch), func: ch.func, source: ch.source,
        locked: !!(locks && locks[i]), changed: !!(changed && changed[i]),
        beats: (slots && slots[i]) ? slots[i].duration : beats
      });
    }
    var out = {
      settings: o, chords: chords, display: display, voicings: voicings, notes: notes,
      ending: prev.ending, lengthBeats: lengthBeats, clipName: prev.clipName, keyName: prev.keyName,
      derived: prev.derived, rhythm: prev.rhythm, heading: prev.heading, evolved: true, cycle: cycle,
      slots: slots, gridSlots: (prev && prev.gridSlots) || slots,
      gridLengthBeats: (prev && prev.gridLengthBeats) || lengthBeats,
      triggers: extras.triggers, changeSlots: extras.changeSlots
    };
    return out;
  }

  function renderChordNotes(o, chords, voicings, beats, slots, lengthBeats, extras) {
    var R = DC.rhythm, notes, cyc, i;
    extras = extras || {};
    if (o.rhythm && o.rmode === 1 && extras.triggers && extras.triggers.length && R) {
      notes = R.triggerClipNotes(voicings, slots, extras.triggers, { velocity: o.velocity, lead: o.lead });
      if (notes && notes.length) { return notes; }
    }
    if (o.rhythm && o.rmode === 0 && extras.changeSlots && extras.changeSlots.length && R) {
      slots = extras.changeSlots;
      if (extras.lengthBeats > 0) { lengthBeats = extras.lengthBeats; }
      if (o.lead) {
        cyc = [];
        for (i = 0; i < slots.length; i++) { cyc.push(chords[i % chords.length]); }
        return L.notes(cyc, o, { chordBeats: beats, slots: slots, lengthBeats: lengthBeats });
      }
      return R.notesForCycledSlots(voicings, slots, {
        chordBeats: beats, velocity: o.velocity, humanize: o.humanize, seed: o.seed
      });
    }
    if (o.lead) {
      return L.notes(chords, o, { chordBeats: beats, slots: slots, lengthBeats: lengthBeats });
    }
    return RN.notes(voicings, { chordBeats: beats, velocity: o.velocity, humanize: o.humanize, seed: o.seed, slots: slots });
  }

  function build(settings, locks, source, extras) {
    var o = normalize(settings), i;
    var chords, ending, slots = null, lengthBeats, changed = null, rhythm = 'uniform', region = null;
    var beats = DURATIONS[o.duration].beats;
    var vopts = { register: o.register, spread: o.spread, bass: o.bass, notes: o.notes };
    if (source && source.analysis) {
      var d = DV.derive(source.analysis, o, KINDS[o.kind].id, locks, source.keep || null);
      chords = d.chords; ending = d.ending; slots = d.slots; lengthBeats = d.lengthBeats;
      changed = d.changed; rhythm = d.rhythm; region = d.region;
    } else {
      var prog = G.generate({ root: o.root, mode: o.mode, length: o.length, color: o.color, chromatic: o.chromatic, seed: o.seed }, locks);
      chords = prog.chords; ending = prog.ending; lengthBeats = beats * o.length;
    }
    if (!slots) {
      slots = [];
      for (i = 0; i < chords.length; i++) { slots.push({ start: i * beats, duration: beats, end: (i + 1) * beats }); }
    }
    for (i = 0; i < chords.length; i++) { C.applyNotes(chords[i], o.notes); }
    var voicings = V.voiceAll(chords, o.root, vopts);
    extras = extras || {};
    var gridSlots = slots, gridLengthBeats = lengthBeats;
    if (o.rhythm && o.rmode === 0 && extras.changeSlots && extras.changeSlots.length) {
      slots = extras.changeSlots;
      if (extras.lengthBeats > 0) { lengthBeats = extras.lengthBeats; }
    }
    var notes = renderChordNotes(o, chords, voicings, beats, gridSlots, gridLengthBeats, extras);
    notes = transposeMidiNotes(notes, o.octave);
    var display = [];
    for (i = 0; i < chords.length; i++) {
      var ch = chords[i];
      display.push({
        name: C.name(ch, o.root, o.mode), roman: C.roman(ch), func: ch.func, source: ch.source,
        locked: !!(locks && locks[i]), changed: !!(changed && changed[i]),
        beats: (slots && slots[i]) ? slots[i].duration : beats
      });
    }
    var keyName = T.keyName(o.root, o.mode) + ' ' + T.MODES[o.mode].name;
    var out = {
      settings: o, chords: chords, display: display, voicings: voicings, notes: notes,
      ending: ending, lengthBeats: lengthBeats, clipName: clipName(o), keyName: keyName,
      derived: null, rhythm: rhythm, heading: o.lead ? 'LEAD' : 'PROGRESSION',
      slots: slots, gridSlots: gridSlots, gridLengthBeats: gridLengthBeats,
      triggers: extras.triggers || null, changeSlots: extras.changeSlots || null
    };
    if (source && source.analysis) {
      var regionText = '';
      if (region) {
        regionText = 'in ' + T.simpleName(T.mod12(region.root), T.keyUsesFlats(o.root, o.mode)) + (region.minor ? ' minor' : ' major') +
          ' (' + region.id.replace(/^b/, T.accidental(-1)) + ')';
      }
      var derHead = KINDS[o.kind].long.toUpperCase();
      out.derived = { kind: KINDS[o.kind].id, label: KINDS[o.kind].long + (regionText ? ' ' + regionText : ''),
        heading: o.lead ? ('LEAD \u00B7 ' + derHead) : derHead, regionText: regionText, region: region ? region.id : null, rhythm: rhythm,
        source: sourceDisplay(source.analysis, o.root, o.mode) };
      out.heading = out.derived.heading;
      out.clipName = derivedClipName(o, source.analysis, region);
    }
    return out;
  }

  return {
    VERSION: VERSION, DURATIONS: DURATIONS, DEFAULTS: DEFAULTS, SEED_MAX: SEED_MAX, KINDS: KINDS,
    normalize: normalize, notesFromTab: notesFromTab, tabFromNotes: tabFromNotes, notesLabel: notesLabel,
    octaveFromTab: octaveFromTab, tabFromOctave: tabFromOctave, transposeMidiNotes: transposeMidiNotes, clampMidi: clampMidi,
    clipName: clipName, newSeed: newSeed, build: build, evolveBuild: evolveBuild,
    PLAYMODES: PLAYMODES, EVOLVE_LABELS: EVOLVE_LABELS, evolveEvery: evolveEvery,
    sourceFromMidi: sourceFromMidi, analyzeSource: analyzeSource, sourceDisplay: sourceDisplay,
    isMidiPath: MF.isMidiPath, baseName: MF.baseName,
    rhythmSuffix: rhythmSuffix, voicingPitches: voicingPitches, rhythmLearnBars: DC.rhythm ? DC.rhythm.learnBars : function (t) { return [1, 2, 4][t] || 2; }
  };
})();


// Spice is an additive macro (0-100, default 35) that sets Color and Chromatic
// together along a fixed curve through the factory default (35, 35, 10).
// Color and Chromatic keep their original names, varnames and saved values.
DC.spice = (function () {
  function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }
  function colorFromSpice(s) { return clamp(Math.round(+s || 0), 0, 100); }
  function chromaticFromSpice(s) {
    s = clamp(Math.round(+s || 0), 0, 100);
    if (s <= 35) { return Math.round(s * 10 / 35); }
    return 10 + Math.round((s - 35) * 90 / 65);
  }
  function spiceFromParts(color, chromatic) {
    var c = clamp(Math.round(+color || 0), 0, 100);
    var k = clamp(Math.round(+chromatic || 0), 0, 100);
    if (Math.abs(chromaticFromSpice(c) - k) <= 2) { return c; }
    var fromK = k <= 10 ? Math.round(k * 35 / 10) : 35 + Math.round((k - 10) * 65 / 90);
    return clamp(Math.round((c + fromK) / 2), 0, 100);
  }
  return {
    DEFAULT: 35,
    colorFromSpice: colorFromSpice,
    chromaticFromSpice: chromaticFromSpice,
    spiceFromParts: spiceFromParts
  };
})();
