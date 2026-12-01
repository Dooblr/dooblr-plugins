// dooblr-chords: a scalable knob (jsui + mgraphics, ES5 only).
// The saved Live parameters stay on the hidden live.dial objects (spice,
// length). This drawing is display and mouse only — it is not a Live parameter,
// so it can be updated during init without writing into the Set / undo history.
//
// jsarguments: <param> <min> <max> <default> [style]
//   style "pct" appends a percent sign to the value.
// In:  set <value>   (no outlet)
// Out: the integer value when the user drags or double-clicks to reset

autowatch = 0;
inlets = 1;
outlets = 1;
setinletassist(0, 'set <value>');
setoutletassist(0, 'integer value on drag or reset');

mgraphics.init();
mgraphics.relative_coords = 0;
mgraphics.autofill = 0;

function argAt(i, fallback) {
  if (typeof jsarguments !== 'undefined' && jsarguments.length > i) { return jsarguments[i]; }
  return fallback;
}

var paramName = String(argAt(1, 'spice'));
var vMin = Number(argAt(2, 0));
var vMax = Number(argAt(3, 100));
var vDefault = Number(argAt(4, 35));
var style = String(argAt(5, ''));
var value = vDefault;
var dragging = false;
var dragStartY = 0;
var dragStartVal = 0;

var COL_TRACK = [0.173, 0.188, 0.22, 1];
var COL_ARC = [0.373, 0.702, 0.631, 1];
var COL_NEEDLE = [0.902, 0.91, 0.922, 1];
var COL_TEXT = [0.902, 0.91, 0.922, 1];

function clamp(v) {
  v = Math.round(Number(v));
  if (isNaN(v)) { v = vDefault; }
  if (v < vMin) { return vMin; }
  if (v > vMax) { return vMax; }
  return v;
}

function size() {
  var r = box.rect;
  return [r[2] - r[0], r[3] - r[1]];
}

function labelText() {
  if (style === 'pct') { return String(value) + ' %'; }
  return String(value);
}

// Geometry: the value sits in the centre so the arc can use almost the
// full box. In a 232x96 rect this is an 88 px diameter (min(w,h)/2 - 4).
function geometry() {
  var s = size(), w = s[0], h = s[1];
  var pad = 4;
  var rad = Math.min(w, h) / 2 - pad;
  if (rad < 16) { rad = Math.max(8, Math.min(w, h) / 2 - 2); }
  return { w: w, h: h, cx: w / 2, cy: h / 2, rad: rad };
}

function fracOf(v) {
  var span = vMax - vMin;
  if (!(span > 0)) { return 0; }
  return (v - vMin) / span;
}

function angleOf(v) {
  // Screen degrees from 3 o'clock, clockwise visually via Y-down + cairo CCW:
  // 135 deg is the 7 o'clock start, 135+270 is the 5 o'clock end.
  return (135 + 270 * fracOf(v)) * Math.PI / 180;
}

function paint() {
  var g = geometry();
  var a0 = 135 * Math.PI / 180;
  var a1 = angleOf(value);
  var aEnd = (135 + 270) * Math.PI / 180;
  var lw = Math.max(6, g.rad * 0.16);
  var needle = g.rad - lw * 0.35;

  mgraphics.set_source_rgba(COL_TRACK[0], COL_TRACK[1], COL_TRACK[2], COL_TRACK[3]);
  mgraphics.set_line_width(lw);
  mgraphics.set_line_cap('round');
  mgraphics.new_path();
  mgraphics.arc(g.cx, g.cy, g.rad, a0, aEnd);
  mgraphics.stroke();

  if (fracOf(value) > 0.001) {
    mgraphics.set_source_rgba(COL_ARC[0], COL_ARC[1], COL_ARC[2], COL_ARC[3]);
    mgraphics.new_path();
    mgraphics.arc(g.cx, g.cy, g.rad, a0, a1);
    mgraphics.stroke();
  }

  mgraphics.set_source_rgba(COL_NEEDLE[0], COL_NEEDLE[1], COL_NEEDLE[2], COL_NEEDLE[3]);
  mgraphics.set_line_width(Math.max(2, lw * 0.35));
  mgraphics.new_path();
  mgraphics.move_to(g.cx + Math.cos(a1) * g.rad * 0.22, g.cy + Math.sin(a1) * g.rad * 0.22);
  mgraphics.line_to(g.cx + Math.cos(a1) * needle, g.cy + Math.sin(a1) * needle);
  mgraphics.stroke();

  var text = labelText();
  var pt = Math.max(14, Math.min(22, Math.round(g.rad * 0.42)));
  mgraphics.select_font_face('Arial Bold');
  mgraphics.set_font_size(pt);
  var tw = mgraphics.text_measure(text)[0];
  mgraphics.set_source_rgba(COL_TEXT[0], COL_TEXT[1], COL_TEXT[2], COL_TEXT[3]);
  mgraphics.move_to(g.cx - tw / 2, g.cy + pt * 0.35);
  mgraphics.show_text(text);

  // Name sits in the empty side padding so the dial can stay ~80-90 px.
  var name = paramName.toUpperCase();
  mgraphics.select_font_face('Arial Bold');
  mgraphics.set_font_size(9);
  mgraphics.set_source_rgba(0.541, 0.569, 0.612, 1);
  mgraphics.move_to(6, 12);
  mgraphics.show_text(name);
}

function set(v) {
  value = clamp(v);
  mgraphics.redraw();
}

function bang() { mgraphics.redraw(); }
function onresize() { mgraphics.redraw(); }

function onclick(x, y) {
  dragging = true;
  dragStartY = y;
  dragStartVal = value;
}

function ondrag(x, y, but, cmd, shift) {
  var g, pixels, span, scale, next;
  if (!dragging) { return; }
  g = geometry();
  pixels = Math.max(40, g.rad * 2);
  span = vMax - vMin;
  scale = shift ? 0.15 : 1;
  next = clamp(dragStartVal + (dragStartY - y) / pixels * span / scale);
  if (next !== value) {
    value = next;
    mgraphics.redraw();
    outlet(0, value);
  }
}

function onidleout() { dragging = false; }

function ondblclick() {
  dragging = false;
  if (value === clamp(vDefault)) { return; }
  value = clamp(vDefault);
  mgraphics.redraw();
  outlet(0, value);
}

// Exported for tests (and unused in Max).
function _state() {
  var g = geometry();
  return {
    paramName: paramName, min: vMin, max: vMax, defaultValue: vDefault, style: style,
    value: value, diameter: g.rad * 2, cx: g.cx, cy: g.cy, rad: g.rad, label: labelText()
  };
}
