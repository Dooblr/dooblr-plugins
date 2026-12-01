'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { execFileSync } = require('child_process');

const ROOT = path.join(__dirname, '..');
execFileSync(process.execPath, [path.join(ROOT, 'scripts', 'build.js')], { stdio: 'ignore' });

function loadKnob(args, rect) {
  rect = rect || [0, 0, 232, 96];
  const ctx = {};
  vm.createContext(ctx);
  const ops = [];
  ctx.jsarguments = ['dooblr_knob.js'].concat(args || ['spice', 0, 100, 35, 'pct']);
  ctx.autowatch = 0;
  ctx.inlets = 0;
  ctx.outlets = 0;
  ctx.setinletassist = ctx.setoutletassist = () => {};
  ctx.box = { rect: [rect[0], rect[1], rect[0] + rect[2], rect[1] + rect[3]] };
  ctx.post = () => {};
  const outlets = [];
  ctx.outlet = function () { outlets.push(Array.prototype.slice.call(arguments)); };
  let fontSize = 10;
  ctx.mgraphics = {
    init() {},
    relative_coords: 0,
    autofill: 0,
    redraw() { ctx.paint(); },
    set_source_rgba() { ops.push(['rgba']); },
    set_line_width(w) { ops.push(['lw', w]); },
    set_line_cap() {},
    new_path() {},
    arc(x, y, r, a0, a1) { ops.push(['arc', x, y, r, a0, a1]); },
    stroke() { ops.push(['stroke']); },
    move_to() {},
    line_to() {},
    select_font_face() {},
    set_font_size(pt) { fontSize = pt; },
    text_measure(s) { return [String(s).length * fontSize * 0.55, fontSize]; },
    show_text(s) { ops.push(['text', s]); }
  };
  vm.runInContext(fs.readFileSync(path.join(ROOT, 'device', 'dooblr-chords', 'dooblr_knob.js'), 'utf8'), ctx, { filename: 'dooblr_knob.js' });
  return { ctx, ops, outlets };
}

test('spice knob fills an 88 px diameter in a 232x96 box and shows a large value', () => {
  const k = loadKnob(['spice', 0, 100, 35, 'pct'], [0, 0, 232, 96]);
  const s = k.ctx._state();
  assert.equal(s.value, 35);
  assert.equal(s.label, '35 %');
  assert.equal(s.diameter, 88);
  assert.ok(s.diameter >= 80 && s.diameter <= 90, 'diameter ' + s.diameter);
  k.ops.length = 0;
  k.ctx.paint();
  const text = k.ops.filter((o) => o[0] === 'text').map((o) => o[1]);
  assert.ok(text.indexOf('35 %') >= 0);
  const arcs = k.ops.filter((o) => o[0] === 'arc');
  assert.ok(arcs.length >= 1);
  assert.equal(arcs[0][3], 44);
});

test('length knob uses the 2-16 range, clamps, and resets on double-click', () => {
  const k = loadKnob(['length', 2, 16, 4, 'int'], [0, 0, 232, 96]);
  k.ctx.set(100);
  assert.equal(k.ctx._state().value, 16);
  k.ctx.set(0);
  assert.equal(k.ctx._state().value, 2);
  k.outlets.length = 0;
  k.ctx.ondblclick();
  assert.equal(k.ctx._state().value, 4);
  assert.deepEqual(k.outlets[k.outlets.length - 1], [0, 4]);
});

test('set does not outlet; drag outlets a new integer and does not write a Live parameter', () => {
  const k = loadKnob(['spice', 0, 100, 35, 'pct'], [0, 0, 232, 96]);
  k.ctx.set(80);
  assert.equal(k.outlets.length, 0);
  assert.equal(k.ctx._state().value, 80);
  k.ctx.onclick(116, 48);
  // From 80, 44 px up of the 88 px travel is +50 → clamp to 100.
  k.ctx.ondrag(116, 48 - 44, 0, 0, 0);
  assert.equal(k.ctx._state().value, 100);
  assert.ok(k.outlets.length >= 1);
  assert.equal(k.outlets[k.outlets.length - 1][1], 100);
});


test('0.9.1 presentation: large jsui knobs, one-row octave, hidden live.dials keep their params', () => {
  const src = JSON.parse(fs.readFileSync(path.join(ROOT, 'src', 'patcher', 'dooblr-chords.maxpat'), 'utf8'));
  const boxes = src.patcher.boxes.map((w) => w.box);
  const byVn = {};
  boxes.forEach((b) => { if (b.varname) { byVn[b.varname] = b; } });

  assert.equal(src.patcher.devicewidth, 700);
  assert.equal(byVn.spice.presentation, 0);
  assert.equal(byVn.length.presentation, 0);
  assert.equal(byVn.spice.varname, 'spice');
  assert.equal(byVn.length.varname, 'length');
  const spiceP = byVn.spice.saved_attribute_attributes.valueof;
  const lengthP = byVn.length.saved_attribute_attributes.valueof;
  assert.equal(spiceP.parameter_longname, 'Spice');
  assert.equal(spiceP.parameter_shortname, 'Spice');
  assert.equal(spiceP.parameter_mmin, 0);
  assert.equal(spiceP.parameter_mmax, 100);
  assert.deepEqual(spiceP.parameter_initial, [35]);
  assert.equal(lengthP.parameter_longname, 'Length');
  assert.equal(lengthP.parameter_mmin, 2);
  assert.equal(lengthP.parameter_mmax, 16);
  assert.deepEqual(lengthP.parameter_initial, [4]);

  const sk = byVn.spice_knob, lk = byVn.length_knob;
  assert.equal(sk.maxclass, 'jsui');
  assert.equal(lk.maxclass, 'jsui');
  assert.equal(sk.filename, 'dooblr_knob.js');
  assert.equal(sk.parameter_enable, 0);
  assert.deepEqual(sk.jsarguments, ['spice', 0, 100, 35, 'pct']);
  assert.deepEqual(lk.jsarguments, ['length', 2, 16, 4, 'int']);
  [sk, lk].forEach((k) => {
    const r = k.presentation_rect;
    const diameter = Math.min(r[2], r[3]) - 8;
    assert.ok(diameter >= 80 && diameter <= 90, k.varname + ' diameter ' + diameter);
    assert.ok(r[1] + r[3] <= 169);
    assert.ok(r[0] + r[2] <= 700);
  });

  const oct = byVn.octave.presentation_rect;
  assert.equal(byVn.octave.num_lines_presentation, 1);
  assert.ok(oct[2] >= 250, 'octave width ' + oct[2]);
  assert.ok(oct[3] >= 28, 'octave height ' + oct[3]);
  assert.ok(oct[2] / 5 >= 50, 'octave segment ' + (oct[2] / 5));
  const enums = byVn.octave.saved_attribute_attributes.valueof.parameter_enum;
  assert.deepEqual(enums, ['-2', '-1', '0', '+1', '+2']);

  assert.equal(byVn.generate.fontsize, 14);
  assert.ok(byVn.generate.presentation_rect[3] >= 32);
  assert.ok(byVn.commit.fontsize >= 13);
  assert.ok(byVn.commit.presentation_rect[3] >= 28);
  assert.ok(byVn.lead.fontsize >= 13);
  assert.ok(byVn.playmode.fontsize >= 14);
  assert.ok(byVn.playmode.presentation_rect[3] >= 30);

  const ver = boxes.find((b) => b.maxclass === 'comment' && /^v0\./.test(b.text || ''));
  assert.ok(ver && ver.text === 'v0.11.1');

  const builtKnob = path.join(ROOT, 'device', 'dooblr-chords', 'dooblr_knob.js');
  assert.ok(fs.existsSync(builtKnob));
});
