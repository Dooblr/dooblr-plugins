// dooblr-chords engine: clip-driven rhythm (ES5).
// A CHANGES: onsets (optionally accent-thresholded) become chord-change points.
// B TRIGGER: each onset retriggers the current chord voicing until note-off.
var DC = (typeof DC !== 'undefined') ? DC : {};

DC.rhythm = (function () {
  var GRID_16 = 0.25;
  var GRID_32 = 0.125;
  var MIN_DUR = 0.0625;
  var LEARN_BARS = [1, 2, 4];

  function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }
  function round4(x) { return Math.round(x * 10000) / 10000; }
  function clampVel(v) { return Math.max(1, Math.min(127, Math.round(v))); }

  function gridBeats(grid) { return grid ? GRID_32 : GRID_16; }
  function learnBars(tab) { return LEARN_BARS[clamp(Math.round(+tab || 0), 0, 2)]; }

  function emptyPattern(lengthBeats, grid) {
    return { hits: [], lengthBeats: lengthBeats > 0 ? lengthBeats : 0, grid: grid || GRID_16, empty: true };
  }

  function normNote(n) {
    var start = (n.start_time !== undefined && n.start_time !== null) ? +n.start_time : +n.start;
    return {
      pitch: +n.pitch,
      start: start,
      duration: +n.duration,
      velocity: (n.velocity === undefined || n.velocity === null) ? 100 : +n.velocity,
      mute: n.mute ? 1 : 0
    };
  }

  function maxOf(arr) {
    var m = arr[0], i;
    for (i = 1; i < arr.length; i++) { if (arr[i] > m) { m = arr[i]; } }
    return m;
  }

  // Quantize onsets to the grid, collapse simultaneous notes to one hit,
  // and score accents from velocity + duration + how many notes share the onset.
  function extractPattern(notes, opts) {
    opts = opts || {};
    var grid = opts.gridBeats > 0 ? opts.gridBeats : gridBeats(opts.grid);
    var barBeats = opts.barBeats > 0 ? opts.barBeats : 4;
    var list = [], i, n, end = 0;
    for (i = 0; i < (notes || []).length; i++) {
      n = normNote(notes[i]);
      if (n.mute || !(n.duration > 0) || isNaN(n.start)) { continue; }
      if (n.start < -1e-6) { continue; }
      if (n.start < 0) { n.start = 0; }
      list.push(n);
      if (n.start + n.duration > end) { end = n.start + n.duration; }
    }
    var lengthBeats = opts.lengthBeats;
    if (!(lengthBeats > 0)) {
      lengthBeats = Math.max(barBeats, Math.ceil((end - 1e-9) / barBeats) * barBeats);
    }
    if (!list.length || !(lengthBeats > 0)) { return emptyPattern(lengthBeats, grid); }

    var buckets = {}, key, q, b;
    for (i = 0; i < list.length; i++) {
      n = list[i];
      q = Math.round(n.start / grid) * grid;
      if (q < 0) { q = 0; }
      if (q + 1e-9 >= lengthBeats) {
        if (Math.abs(q - lengthBeats) <= grid / 2 + 1e-9) { q = 0; }
        else { continue; }
      }
      q = round4(Math.round(q / grid) * grid);
      key = String(Math.round(q / grid + 1e-9));
      if (!buckets[key]) { buckets[key] = { start: q, durs: [], vels: [], count: 0 }; }
      b = buckets[key];
      b.durs.push(n.duration);
      b.vels.push(n.velocity);
      b.count += 1;
    }

    var keys = [], k;
    for (k in buckets) { if (buckets.hasOwnProperty(k)) { keys.push(k); } }
    keys.sort(function (a, c) { return buckets[a].start - buckets[c].start; });
    if (!keys.length) { return emptyPattern(lengthBeats, grid); }

    var hits = [], maxCount = 1, maxVel = 1, maxDur = grid;
    for (i = 0; i < keys.length; i++) {
      b = buckets[keys[i]];
      var vel = maxOf(b.vels), dur = maxOf(b.durs);
      if (b.count > maxCount) { maxCount = b.count; }
      if (vel > maxVel) { maxVel = vel; }
      if (dur > maxDur) { maxDur = dur; }
      hits.push({ start: round4(b.start), duration: dur, velocity: vel, count: b.count, accent: 0 });
    }

    var maxAcc = 0;
    for (i = 0; i < hits.length; i++) {
      n = hits[i];
      n.accent = (n.velocity / (maxVel || 127) + n.duration / (maxDur || 1) + n.count / (maxCount || 1)) / 3;
      if (n.accent > maxAcc) { maxAcc = n.accent; }
    }
    if (maxAcc > 0) {
      for (i = 0; i < hits.length; i++) { hits[i].accent = hits[i].accent / maxAcc; }
    }
    return { hits: hits, lengthBeats: lengthBeats, grid: grid, empty: false, maxVelocity: maxVel };
  }

  // FOLLOW 0 = no pattern (caller keeps sustained chords). 100 = every hit
  // at its extracted length. In between, drop quieter hits (threshold rises
  // as FOLLOW falls) and blend each length toward the gap to the next hit.
  function followHits(pattern, follow) {
    follow = clamp(Math.round(+follow || 0), 0, 100);
    if (follow <= 0 || !pattern || pattern.empty || !pattern.hits || !pattern.hits.length) {
      return emptyPattern(pattern ? pattern.lengthBeats : 0, pattern ? pattern.grid : GRID_16);
    }
    var thresh = (100 - follow) / 100, amt = follow / 100, kept = [], i, h;
    for (i = 0; i < pattern.hits.length; i++) {
      h = pattern.hits[i];
      if (follow >= 100 || h.accent + 1e-9 >= thresh) {
        kept.push({
          start: h.start, duration: h.duration, velocity: h.velocity,
          count: h.count, accent: h.accent
        });
      }
    }
    if (!kept.length) { return emptyPattern(pattern.lengthBeats, pattern.grid); }
    var len = pattern.lengthBeats;
    for (i = 0; i < kept.length; i++) {
      var exact = kept[i].duration;
      var next = (i + 1 < kept.length) ? kept[i + 1].start : (len + kept[0].start);
      var legato = next - kept[i].start;
      if (legato < exact) { legato = exact; }
      kept[i].duration = exact * amt + legato * (1 - amt);
    }
    return {
      hits: kept, lengthBeats: len, grid: pattern.grid, empty: false,
      follow: follow, maxVelocity: pattern.maxVelocity
    };
  }

  function uniquePitches(list) {
    var out = [], seen = {}, i;
    for (i = 0; i < list.length; i++) {
      if (!seen[list[i]]) { seen[list[i]] = true; out.push(list[i]); }
    }
    return out;
  }

  // Re-attack each chord voicing on the (followed) pattern. Hits loop in
  // phase with beat 0 (bar-aligned when lengthBeats is a whole number of
  // bars). A hit may not cross the next chord change, and a re-attack of
  // the same pitch ends the previous note first.
  function applyComp(voicings, slots, pattern, opts) {
    opts = opts || {};
    var followed = followHits(pattern, opts.follow);
    if (followed.empty) { return null; }
    var vel0 = (opts.velocity > 0) ? opts.velocity : 100;
    var ref = followed.maxVelocity > 0 ? followed.maxVelocity : 127;
    var h = Math.max(0, Math.min(100, opts.humanize || 0)) / 100;
    var R = DC.rng;
    var out = [], noteIndex = 0, i, j, k, slot, hits, v, start, end, dur, vel, pitch;
    var plen = followed.lengthBeats;

    function slotHits(slotStart, slotEnd) {
      var acc = [], c0, c1, c, t, hi;
      if (!(plen > 0)) { return acc; }
      c0 = Math.floor(slotStart / plen) - 1;
      c1 = Math.floor(slotEnd / plen) + 1;
      for (c = c0; c <= c1; c++) {
        for (hi = 0; hi < followed.hits.length; hi++) {
          t = c * plen + followed.hits[hi].start;
          if (t + 1e-9 >= slotStart && t < slotEnd - 1e-9) {
            acc.push({ t: t, hit: followed.hits[hi] });
          }
        }
      }
      acc.sort(function (a, b) { return a.t - b.t; });
      return acc;
    }

    for (i = 0; i < voicings.length; i++) {
      slot = slots && slots[i] ? slots[i] : { start: 0, duration: 0, end: 0 };
      var slotStart = slot.start, slotEnd = (slot.end !== undefined) ? slot.end : (slot.start + slot.duration);
      if (slots && slots[i + 1] && slots[i + 1].start < slotEnd) { slotEnd = slots[i + 1].start; }
      hits = slotHits(slotStart, slotEnd);
      v = uniquePitches(voicings[i].notes || []);
      // Next attack time per pitch, so re-attacks do not overlap.
      var nextAt = {};
      for (j = hits.length - 1; j >= 0; j--) {
        var planned = Math.min(slotEnd, hits[j].t + hits[j].hit.duration);
        for (k = 0; k < v.length; k++) {
          pitch = v[k];
          if (nextAt[pitch] === undefined) { nextAt[pitch] = planned; }
          else { nextAt[pitch] = planned; }
        }
      }
      // Forward pass: clip each note to the next same-pitch start and the chord end.
      var nextStart = {};
      for (j = hits.length - 1; j >= 0; j--) {
        for (k = 0; k < v.length; k++) {
          nextStart[j + ':' + v[k]] = nextStart['n:' + v[k]];
        }
        for (k = 0; k < v.length; k++) { nextStart['n:' + v[k]] = hits[j].t; }
      }
      for (j = 0; j < hits.length; j++) {
        for (k = 0; k < v.length; k++) {
          pitch = v[k];
          start = hits[j].t;
          end = Math.min(slotEnd, start + hits[j].hit.duration);
          var nxt = nextStart[j + ':' + pitch];
          if (typeof nxt === 'number' && nxt < end) { end = nxt; }
          vel = vel0 * (hits[j].hit.velocity / ref);
          if (h > 0 && R && R.stream) {
            var s = R.stream(opts.seed, noteIndex, R.P_HUMANIZE);
            start += s.signed() * 0.05 * h;
            vel += s.signed() * 14 * h;
          }
          noteIndex++;
          if (start < slotStart) { start = slotStart; }
          if (start < 0) { start = 0; }
          if (start >= end) { start = Math.max(slotStart, end - MIN_DUR); }
          if (start >= end) { continue; }
          dur = end - start;
          if (dur < MIN_DUR && end + 1e-9 < slotEnd && (typeof nxt !== 'number' || start + MIN_DUR <= nxt + 1e-9)) {
            dur = Math.min(MIN_DUR, slotEnd - start);
            if (typeof nxt === 'number') { dur = Math.min(dur, nxt - start); }
          }
          if (!(dur > 0)) { continue; }
          out.push({
            pitch: pitch, start_time: round4(start), duration: round4(dur),
            velocity: clampVel(vel), mute: 0, chord: i
          });
        }
      }
    }
    out.sort(function (a, b) {
      if (a.start_time !== b.start_time) { return a.start_time - b.start_time; }
      return a.pitch - b.pitch;
    });
    return out;
  }

  function patternId(pattern) {
    if (!pattern || pattern.empty || !pattern.hits || !pattern.hits.length) { return 'empty'; }
    var s = String(pattern.lengthBeats), i, h;
    for (i = 0; i < pattern.hits.length; i++) {
      h = pattern.hits[i];
      s += '|' + round4(h.start) + ':' + round4(h.duration) + ':' + Math.round(h.velocity);
    }
    return s;
  }

  // Rolling MIDI learn buffer for LIVE mode. Times are song beats.
  function createLearn(opts) {
    opts = opts || {};
    return {
      events: [],
      held: {},
      bars: opts.bars > 0 ? opts.bars : 2,
      barBeats: opts.barBeats > 0 ? opts.barBeats : 4,
      locked: false
    };
  }

  function setLearnWindow(buf, bars, barBeats) {
    if (bars > 0) { buf.bars = bars; }
    if (barBeats > 0) { buf.barBeats = barBeats; }
  }

  function pruneLearn(buf, now) {
    var window = (buf.bars || 2) * (buf.barBeats || 4);
    var cut = now - window, i, ev, kept = [];
    for (i = 0; i < buf.events.length; i++) {
      ev = buf.events[i];
      if (ev.start + ev.duration >= cut || (ev.open && ev.start >= cut - window)) { kept.push(ev); }
    }
    buf.events = kept;
  }

  function learnNote(buf, pitch, vel, beats) {
    if (!buf || buf.locked) { return; }
    pitch = Math.round(+pitch);
    vel = Math.round(+vel || 0);
    beats = +beats || 0;
    var key = String(pitch), ev;
    if (vel > 0) {
      ev = { pitch: pitch, start: beats, duration: 0, velocity: vel, open: 1, mute: 0 };
      buf.events.push(ev);
      buf.held[key] = ev;
    } else {
      ev = buf.held[key];
      if (ev) {
        ev.duration = Math.max(MIN_DUR, beats - ev.start);
        ev.open = 0;
        delete buf.held[key];
      }
    }
    pruneLearn(buf, beats);
  }

  // Snapshot the last `bars` bars as clip-style notes with start at 0.
  function learnSnapshot(buf, now) {
    var window = (buf.bars || 2) * (buf.barBeats || 4);
    var origin = now - window, out = [], i, ev, start, dur, end;
    if (!(window > 0)) { return { notes: [], lengthBeats: 0 }; }
    for (i = 0; i < buf.events.length; i++) {
      ev = buf.events[i];
      end = ev.open ? now : (ev.start + ev.duration);
      if (end <= origin || ev.start >= now) { continue; }
      start = Math.max(ev.start, origin) - origin;
      dur = Math.min(end, now) - (start + origin);
      if (!(dur > 0)) { continue; }
      out.push({ pitch: ev.pitch, start_time: start, duration: dur, velocity: ev.velocity, mute: 0 });
    }
    return { notes: out, lengthBeats: window };
  }

  // 10 ms expressed in beats at the given tempo (default 120).
  function windowBeats(tempo, ms) {
    if (!(tempo > 0)) { tempo = 120; }
    if (!(ms > 0)) { ms = 10; }
    return (ms / 1000) * (tempo / 60);
  }

  function passesFollow(vel, follow) {
    follow = clamp(Math.round(+follow || 0), 0, 100);
    if (follow >= 100) { return true; }
    var thresh = (100 - follow) / 100;
    return (Number(vel) / 127) + 1e-9 >= thresh;
  }

  function scaleVelocity(incoming, setting) {
    var v = Math.round(Number(incoming) * (Number(setting) || 100) / 127);
    return clamp(v, 1, 127);
  }

  // Collapse notes whose starts fall within windowBeats into one trigger/hit.
  function collapseTriggers(notes, opts) {
    opts = opts || {};
    var window = opts.windowBeats > 0 ? opts.windowBeats : windowBeats(opts.tempo, opts.windowMs);
    var follow = (opts.follow === undefined || opts.follow === null) ? 100 : opts.follow;
    var list = [], i, n;
    for (i = 0; i < (notes || []).length; i++) {
      n = normNote(notes[i]);
      if (n.mute || isNaN(n.start) || n.start < -1e-6) { continue; }
      if (n.start < 0) { n.start = 0; }
      if (opts.requireDuration && !(n.duration > 0)) { continue; }
      list.push(n);
    }
    list.sort(function (a, b) { return a.start - b.start; });
    var groups = [], g, j;
    for (i = 0; i < list.length; i++) {
      n = list[i];
      if (!g || n.start - g.start > window + 1e-9) {
        g = { start: n.start, end: n.start + Math.max(n.duration, 0), velocity: n.velocity, count: 1 };
        groups.push(g);
      } else {
        g.count += 1;
        if (n.velocity > g.velocity) { g.velocity = n.velocity; }
        if (n.start + n.duration > g.end) { g.end = n.start + n.duration; }
      }
    }
    var out = [];
    for (j = 0; j < groups.length; j++) {
      g = groups[j];
      if (!passesFollow(g.velocity, follow)) { continue; }
      out.push({
        start: round4(g.start),
        duration: Math.max(MIN_DUR, g.end - g.start),
        velocity: g.velocity,
        count: g.count
      });
    }
    return out;
  }

  function chordIndexAt(slots, t) {
    var i;
    if (!slots || !slots.length) { return 0; }
    for (i = 0; i < slots.length; i++) {
      if (t + 1e-9 >= slots[i].start && t < (slots[i].end !== undefined ? slots[i].end : slots[i].start + slots[i].duration) - 1e-12) {
        return i;
      }
    }
    if (t + 1e-9 >= slots[slots.length - 1].end) { return slots.length - 1; }
    return 0;
  }

  function slotEnd(slots, index) {
    var s;
    if (!slots || !slots[index]) { return 1e9; }
    s = slots[index];
    return (s.end !== undefined) ? s.end : (s.start + s.duration);
  }

  // CHANGES: onsets become slot start times. The progression of `chordCount`
  // chords is cycled if there are more hits. Empty -> null (caller falls back).
  function changeSlotsFromNotes(notes, opts) {
    opts = opts || {};
    var lengthBeats = opts.lengthBeats;
    var hits = collapseTriggers(notes, {
      windowBeats: opts.windowBeats || windowBeats(opts.tempo, 10),
      follow: (opts.follow === undefined) ? 100 : opts.follow,
      tempo: opts.tempo
    });
    if (!hits.length || !(lengthBeats > 0)) { return null; }
    var chordCount = opts.chordCount > 0 ? opts.chordCount : hits.length;
    var slots = [], i, start, end, idx;
    for (i = 0; i < hits.length; i++) {
      start = hits[i].start;
      if (start >= lengthBeats - 1e-9) { continue; }
      end = (i + 1 < hits.length) ? hits[i + 1].start : lengthBeats;
      if (end <= start) { continue; }
      idx = slots.length % chordCount;
      slots.push({ start: round4(start), duration: round4(end - start), end: round4(end), chord: idx });
    }
    if (!slots.length) { return null; }
    return { slots: slots, lengthBeats: lengthBeats, hits: hits };
  }

  function uniquePitchesOf(list) {
    return uniquePitches(list || []);
  }

  // CLIP write for TRIGGER: each collapsed clip onset retriggers the voicing
  // of the chord that occupies that time on the (bars-per-chord) slot grid.
  function triggerClipNotes(voicings, slots, triggers, opts) {
    opts = opts || {};
    var velSet = (opts.velocity > 0) ? opts.velocity : 100;
    var lead = !!opts.lead;
    var out = [], i, j, tr, idx, v, start, end, endSlot, vel, pitches, pitch;
    for (i = 0; i < (triggers || []).length; i++) {
      tr = triggers[i];
      start = tr.start;
      idx = (typeof tr.chord === 'number') ? tr.chord : chordIndexAt(slots, start);
      if (idx < 0) { idx = 0; }
      if (!voicings || !voicings.length) { continue; }
      idx = idx % voicings.length;
      endSlot = slotEnd(slots, chordIndexAt(slots, start));
      end = start + (tr.duration > 0 ? tr.duration : MIN_DUR);
      if (end > endSlot) { end = endSlot; }
      if (end <= start) { continue; }
      vel = scaleVelocity(tr.velocity, velSet);
      pitches = uniquePitchesOf(voicings[idx].notes);
      if (lead && pitches.length) {
        pitches = [pitches[pitches.length - 1]];
      }
      for (j = 0; j < pitches.length; j++) {
        pitch = pitches[j];
        out.push({
          pitch: pitch, start_time: round4(start), duration: round4(end - start),
          velocity: vel, mute: 0, chord: idx
        });
      }
    }
    out.sort(function (a, b) {
      if (a.start_time !== b.start_time) { return a.start_time - b.start_time; }
      return a.pitch - b.pitch;
    });
    return out;
  }

  // Cycle voicings across an arbitrary slot list (CHANGES write).
  function notesForCycledSlots(voicings, slots, opts) {
    opts = opts || {};
    if (!slots || !slots.length || !voicings || !voicings.length) { return []; }
    var cycled = [], i, idx, src;
    for (i = 0; i < slots.length; i++) {
      idx = (typeof slots[i].chord === 'number') ? slots[i].chord : (i % voicings.length);
      src = voicings[idx % voicings.length];
      cycled.push(src);
    }
    return DC.render.notes(cycled, {
      chordBeats: opts.chordBeats || 4,
      velocity: opts.velocity || 100,
      humanize: opts.humanize || 0,
      seed: opts.seed,
      slots: slots
    });
  }

  function clampedPitches(list) {
    var out = [], seen = {}, i, p;
    for (i = 0; i < (list || []).length; i++) {
      p = Math.round(+list[i]);
      if (p < 0) { p = 0; }
      if (p > 127) { p = 127; }
      if (isNaN(p) || seen[p]) { continue; }
      seen[p] = 1;
      out.push(p);
    }
    return out;
  }

  // ---- realtime TRIGGER player (ref-counted output pitches) -----------------

  function createTriggerPlayer(opts) {
    opts = opts || {};
    return {
      refs: {},
      groups: {},
      open: {},
      lastOn: -1e12,
      lastGroup: null,
      nextId: 1,
      windowMs: opts.windowMs > 0 ? opts.windowMs : 10,
      events: []
    };
  }

  function emitEv(player, type, pitch, vel) {
    var ev = { type: type, pitch: pitch, velocity: vel || 0 };
    player.events.push(ev);
    return ev;
  }

  function refOn(player, pitch, vel) {
    var k = String(pitch), n = player.refs[k] || 0;
    if (n <= 0) { emitEv(player, 'on', pitch, vel); player.refs[k] = 1; }
    else { player.refs[k] = n + 1; }
  }

  function refOff(player, pitch) {
    var k = String(pitch), n = player.refs[k] || 0;
    if (n <= 0) { player.refs[k] = 0; return; }
    if (n === 1) { emitEv(player, 'off', pitch, 0); player.refs[k] = 0; }
    else { player.refs[k] = n - 1; }
  }

  function triggerOn(player, nowMs, midiPitch, vel, outPitches) {
    var evs, g, i, p;
    player.events = [];
    midiPitch = Math.round(+midiPitch);
    vel = Math.round(+vel || 0);
    if (player.lastGroup && (nowMs - player.lastOn) <= player.windowMs + 1e-9) {
      g = player.lastGroup;
      g.held[String(midiPitch)] = 1;
      g.count += 1;
      if (vel > g.velocity) { g.velocity = vel; }
      player.open[String(midiPitch)] = g.id;
      return player.events;
    }
    g = { id: player.nextId++, held: {}, pitches: clampedPitches(outPitches), velocity: vel, count: 1 };
    g.held[String(midiPitch)] = 1;
    player.groups[g.id] = g;
    player.open[String(midiPitch)] = g.id;
    player.lastGroup = g;
    player.lastOn = nowMs;
    for (i = 0; i < g.pitches.length; i++) { refOn(player, g.pitches[i], vel); }
    return player.events;
  }

  function triggerOff(player, nowMs, midiPitch) {
    var key = String(Math.round(+midiPitch)), id = player.open[key], g, p, i;
    player.events = [];
    if (id === undefined) { return player.events; }
    delete player.open[key];
    g = player.groups[id];
    if (!g) { return player.events; }
    delete g.held[key];
    var left = 0, k;
    for (k in g.held) { if (g.held.hasOwnProperty(k)) { left += 1; } }
    if (left > 0) { return player.events; }
    for (i = 0; i < g.pitches.length; i++) { refOff(player, g.pitches[i]); }
    delete player.groups[id];
    if (player.lastGroup && player.lastGroup.id === id) { player.lastGroup = null; }
    return player.events;
  }

  function triggerHeld(player) {
    var out = [], k;
    for (k in player.refs) {
      if (player.refs.hasOwnProperty(k) && player.refs[k] > 0) { out.push(+k); }
    }
    out.sort(function (a, b) { return a - b; });
    return out;
  }

  // Always release the exact pitches that are currently sounding, then
  // clear bookkeeping. Used for chord changes, transport stop, and mode
  // switches so a voicing or octave change cannot leave an orphaned on.
  function triggerFlush(player) {
    var pitches, i;
    player.events = [];
    pitches = triggerHeld(player);
    for (i = 0; i < pitches.length; i++) { emitEv(player, 'off', pitches[i], 0); }
    player.refs = {};
    player.groups = {};
    player.open = {};
    player.lastGroup = null;
    player.lastOn = -1e12;
    return player.events;
  }

  function triggerChordChange(player) {
    return triggerFlush(player);
  }

  // ---- realtime CHANGES player (sustained chords, advance on hits) ----------

  function createChangesPlayer() {
    return { index: -1, pitches: [], velocity: 100, lastOn: -1e12, events: [], windowMs: 10 };
  }

  function changesOff(player) {
    var i;
    for (i = 0; i < player.pitches.length; i++) { emitEv(player, 'off', player.pitches[i], 0); }
    player.pitches = [];
  }

  function changesOn(player, pitches, vel) {
    var i;
    player.pitches = (pitches || []).slice();
    player.velocity = vel;
    for (i = 0; i < player.pitches.length; i++) { emitEv(player, 'on', player.pitches[i], vel); }
  }

  function changesHit(player, nowMs, vel, follow, chordCount, pitches, outVel) {
    player.events = [];
    if (!passesFollow(vel, follow)) { return player.events; }
    if (player.lastOn >= 0 && (nowMs - player.lastOn) <= player.windowMs + 1e-9) { return player.events; }
    player.lastOn = nowMs;
    if (chordCount <= 0) { return player.events; }
    var next = (player.index < 0) ? 0 : ((player.index + 1) % chordCount);
    changesOff(player);
    player.index = next;
    changesOn(player, pitches, outVel);
    return player.events;
  }

  function changesStart(player, pitches, outVel) {
    player.events = [];
    if (player.pitches.length) { changesOff(player); }
    player.index = 0;
    player.lastOn = -1e12;
    changesOn(player, pitches, outVel);
    return player.events;
  }

  function changesFlush(player) {
    player.events = [];
    changesOff(player);
    player.index = -1;
    player.lastOn = -1e12;
    return player.events;
  }

  return {
    GRID_16: GRID_16, GRID_32: GRID_32, LEARN_BARS: LEARN_BARS,
    gridBeats: gridBeats, learnBars: learnBars,
    emptyPattern: emptyPattern, extractPattern: extractPattern,
    followHits: followHits, applyComp: applyComp, patternId: patternId,
    createLearn: createLearn, setLearnWindow: setLearnWindow,
    learnNote: learnNote, learnSnapshot: learnSnapshot,
    windowBeats: windowBeats, passesFollow: passesFollow, scaleVelocity: scaleVelocity,
    collapseTriggers: collapseTriggers, changeSlotsFromNotes: changeSlotsFromNotes,
    chordIndexAt: chordIndexAt, triggerClipNotes: triggerClipNotes,
    notesForCycledSlots: notesForCycledSlots,
    createTriggerPlayer: createTriggerPlayer,
    triggerOn: triggerOn, triggerOff: triggerOff,
    triggerChordChange: triggerChordChange, triggerFlush: triggerFlush, triggerHeld: triggerHeld,
    createChangesPlayer: createChangesPlayer,
    changesHit: changesHit, changesStart: changesStart, changesFlush: changesFlush
  };
})();
