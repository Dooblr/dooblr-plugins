// dooblr-chords engine: Comp rhythm — extract an onset grid from clip or
// learned MIDI notes and re-attack chord voicings with that pattern (ES5).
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

  return {
    GRID_16: GRID_16, GRID_32: GRID_32, LEARN_BARS: LEARN_BARS,
    gridBeats: gridBeats, learnBars: learnBars,
    emptyPattern: emptyPattern, extractPattern: extractPattern,
    followHits: followHits, applyComp: applyComp, patternId: patternId,
    createLearn: createLearn, setLearnWindow: setLearnWindow,
    learnNote: learnNote, learnSnapshot: learnSnapshot
  };
})();
