// The Trajectory Generator's spline model and every edit it makes, as plain functions over an
// Anchor[]. The generator's store runs them on its own anchors; the sandbox converts a
// std::vector<BezierSegment> into anchors, runs the same function, and writes the segments back
// into the route text — so a spline is created and shaped the same way in both places.
//
// Every edit mutates the array it is handed (a Svelte $state proxy in the generator, a throwaway
// copy in the sandbox) and leaves undo history and selection to the caller.

import type { BezierSegment } from '$lib/sandbox/ramsete';

/**
 * One spline anchor. Handles are ALWAYS collinear (G1-smooth): `ang` is the direction of travel
 * through the anchor (deg, field convention: 0 = +Y, CW+), `out`/`in` are the handle lengths on
 * each side. The first anchor's ang doubles as the start heading.
 */
export interface Anchor {
  x: number;
  y: number;
  ang: number; // OUTGOING travel direction through the anchor, deg
  out: number; // outgoing handle length, in (unused on the last anchor)
  in: number; // incoming handle length, in (unused on the first anchor)

  // --- properties of the SEGMENT LEAVING this anchor (unused on the last one) ---
  // BezierSegment's own fields, held on the anchor that starts the segment so they survive the
  // export unchanged. A speed cap applies to that whole segment: to slow a span INSIDE a curve,
  // split it (insertAnchor keeps the shape exactly) and cap the piece.
  segMaxVel?: number; // in/s ceiling for this segment · undefined = profile default
  segStopEnd?: boolean; // force a full stop at this segment's end
  // No generator control writes these two; they ride along so a sandbox path keeps what was typed.
  segReversed?: boolean;
  segMaxAccel?: number;
}

export interface Pt {
  x: number;
  y: number;
}

const D2R = Math.PI / 180;
const R2D = 180 / Math.PI;

/** Shortest a handle may be — long enough to stay a real tangent. */
export const MIN_HANDLE = 3;
/** Handle-length stop while dragging, inches. */
export const HANDLE_SNAP = 3;

/** Unit vector of a field heading (0 = +Y, CW+). */
export function dir(angDeg: number): Pt {
  return { x: Math.sin(angDeg * D2R), y: Math.cos(angDeg * D2R) };
}
export const dist = (a: Pt, b: Pt) => Math.hypot(b.x - a.x, b.y - a.y);
export const norm = (deg: number) => ((deg % 360) + 360) % 360;
export const round = (v: number) => Math.round(v * 10) / 10;

/** Snap a coordinate to the nearest multiple of `grid` (0 = no snap). */
export function snapCoord(v: number, grid: number): number {
  return grid > 0 ? Math.round(v / grid) * grid : v;
}

// --- the spline -----------------------------------------------------------------

/** The four cubic control points of the segment between anchors a and b. */
export function segControls(a: Anchor, b: Anchor): [Pt, Pt, Pt, Pt] {
  const da = dir(a.ang);
  const db = dir(b.ang);
  return [
    { x: a.x, y: a.y },
    { x: a.x + da.x * a.out, y: a.y + da.y * a.out },
    { x: b.x - db.x * b.in, y: b.y - db.y * b.in },
    { x: b.x, y: b.y }
  ];
}

/** The whole spline as the library's own type. Segment i is authored on anchor i. */
export function pathSegments(anchors: Anchor[]): BezierSegment[] {
  const segs: BezierSegment[] = [];
  for (let i = 0; i < anchors.length - 1; i++) {
    const [a, b, c, d] = segControls(anchors[i], anchors[i + 1]);
    const seg: BezierSegment = { a, b, c, d };
    if (anchors[i].segMaxVel !== undefined) seg.maxVel = anchors[i].segMaxVel;
    if (anchors[i].segStopEnd) seg.stopEnd = true;
    if (anchors[i].segReversed) seg.reversed = true;
    if (anchors[i].segMaxAccel !== undefined) seg.maxAccel = anchors[i].segMaxAccel;
    segs.push(seg);
  }
  return segs;
}

/**
 * The anchors a list of BezierSegments describes. Each anchor's direction comes from its outgoing
 * handle (the incoming one on the last anchor), so a joint whose two handles were typed out of line
 * is straightened onto the outgoing side the first time it is edited — an anchor has one direction.
 */
export function anchorsFromSegments(segs: BezierSegment[]): Anchor[] {
  const n = segs.length;
  if (!n) return [];
  const out: Anchor[] = [];
  for (let i = 0; i <= n; i++) {
    const p = i < n ? segs[i].a : segs[n - 1].d;
    const outLen = i < n ? dist(segs[i].a, segs[i].b) : 0;
    const inLen = i > 0 ? dist(segs[i - 1].c, segs[i - 1].d) : 0;

    let ang: number;
    if (i < n && outLen > 1e-6) ang = Math.atan2(segs[i].b.x - p.x, segs[i].b.y - p.y) * R2D;
    else if (i > 0 && inLen > 1e-6) ang = Math.atan2(p.x - segs[i - 1].c.x, p.y - segs[i - 1].c.y) * R2D;
    else {
      const q = i < n ? segs[i].d : segs[i - 1].a;
      ang = i < n ? Math.atan2(q.x - p.x, q.y - p.y) * R2D : Math.atan2(p.x - q.x, p.y - q.y) * R2D;
    }

    const a: Anchor = {
      x: p.x,
      y: p.y,
      ang: round(norm(ang)),
      out: round(i < n ? outLen : inLen),
      in: round(i > 0 ? inLen : outLen)
    };
    if (i < n) {
      const s = segs[i];
      if (s.maxVel !== undefined && s.maxVel >= 0) a.segMaxVel = s.maxVel;
      if (s.stopEnd) a.segStopEnd = true;
      if (s.reversed) a.segReversed = true;
      if (s.maxAccel !== undefined && s.maxAccel >= 0) a.segMaxAccel = s.maxAccel;
    }
    out.push(a);
  }
  return out;
}

// --- editing --------------------------------------------------------------------

export function moveAnchor(anchors: Anchor[], i: number, x: number, y: number) {
  const a = anchors[i];
  if (!a) return;
  a.x = round(x);
  a.y = round(y);
}

/**
 * Drag one of an anchor's tangent handles. Both handles stay collinear: the dragged side sets the
 * shared direction and its own length; the other side keeps its length.
 */
export function moveHandle(anchors: Anchor[], i: number, side: 'out' | 'in', x: number, y: number) {
  const a = anchors[i];
  if (!a) return;
  const vx = x - a.x;
  const vy = y - a.y;
  const len = Math.max(MIN_HANDLE, Math.hypot(vx, vy));
  let ang = Math.atan2(vx, vy) * R2D;
  if (side === 'in') ang += 180; // the in-handle points backward along the path
  a.ang = round(norm(ang));
  a[side] = round(len);
}

/**
 * Where a handle drag should land. Direction snaps to `angleSnap` (Shift forces 15°), length to
 * HANDLE_SNAP stops so both sides of an anchor can be matched by eye; Alt bypasses both.
 */
export function snapHandle(a: Pt, cursor: Pt, angleSnap: number, mods: { shift: boolean; alt: boolean }): Pt {
  let ang = Math.atan2(cursor.x - a.x, cursor.y - a.y);
  let len = Math.hypot(cursor.x - a.x, cursor.y - a.y);
  const step = mods.shift ? 15 : mods.alt ? 0 : angleSnap;
  if (step > 0) ang = Math.round(ang / D2R / step) * step * D2R;
  if (!mods.alt) len = Math.max(HANDLE_SNAP, Math.round(len / HANDLE_SNAP) * HANDLE_SNAP);
  return { x: a.x + Math.sin(ang) * len, y: a.y + Math.cos(ang) * len };
}

/** Set exact anchor fields from typed input (coordinate / heading / handle boxes). */
export function editAnchor(anchors: Anchor[], i: number, patch: Partial<Anchor>) {
  const a = anchors[i];
  if (!a) return;
  if (patch.x !== undefined) a.x = round(patch.x);
  if (patch.y !== undefined) a.y = round(patch.y);
  if (patch.ang !== undefined) a.ang = round(norm(patch.ang));
  if (patch.out !== undefined) a.out = round(Math.max(MIN_HANDLE, patch.out));
  if (patch.in !== undefined) a.in = round(Math.max(MIN_HANDLE, patch.in));
}

export function nudgeAnchor(anchors: Anchor[], i: number, dx: number, dy: number) {
  const a = anchors[i];
  if (!a) return;
  a.x = round(a.x + dx);
  a.y = round(a.y + dy);
}

/**
 * Set (or clear, with null) the speed ceiling of the segment LEAVING anchor i — BezierSegment.maxVel.
 * The last anchor starts no segment, so it has none; returns false when there is nothing to set.
 */
export function setSegmentCap(anchors: Anchor[], i: number, cap: number | null): boolean {
  const a = anchors[i];
  if (!a || i >= anchors.length - 1) return false;
  if (cap === null) delete a.segMaxVel;
  else a.segMaxVel = Math.max(0, round(cap));
  return true;
}

/** Force a full stop at the end of the segment leaving anchor i. */
export function setSegmentStop(anchors: Anchor[], i: number, stop: boolean): boolean {
  const a = anchors[i];
  if (!a || i >= anchors.length - 1) return false;
  if (stop) a.segStopEnd = true;
  else delete a.segStopEnd;
  return true;
}

/** Append an anchor at (x, y), tangents along the closing chord. Returns its index. */
export function appendAnchor(anchors: Anchor[], x: number, y: number): number {
  const last = anchors[anchors.length - 1];
  const chord = Math.max(6, dist(last, { x, y }));
  const ang = norm(Math.atan2(x - last.x, y - last.y) * R2D);
  last.out = round(chord * 0.35);
  anchors.push({ x: round(x), y: round(y), ang: round(ang), out: round(chord * 0.35), in: round(chord * 0.35) });
  return anchors.length - 1;
}

/** Where "+ Add anchor" puts the next anchor: past the end, along the path's exit direction. */
export function nextAnchorPoint(anchors: Anchor[]): Pt {
  const n = anchors.length;
  const last = anchors[n - 1];
  const prev = anchors[n - 2] ?? last;
  const d = dir(last.ang);
  const step = Math.max(18, dist(prev, last) * 0.8);
  return { x: last.x + d.x * step, y: last.y + d.y * step };
}

/** The segment "Insert midpoint" splits: the one leaving the selected anchor, else the middle one. */
export function midpointSegment(anchors: Anchor[], selected: number | null): number {
  const n = anchors.length;
  const seg = selected !== null && selected < n - 1 ? selected : Math.floor((n - 1) / 2);
  return Math.max(0, Math.min(n - 2, seg));
}

/**
 * Insert an anchor ON the spline at (segment, t) without changing its shape — de Casteljau split.
 * The neighbors keep their tangent directions; only their handle lengths shrink to the split's
 * control points. Returns the new anchor's index.
 */
export function insertAnchor(anchors: Anchor[], seg: number, t: number): number {
  const a = anchors[seg];
  const b = anchors[seg + 1];
  const [q0, q1, q2, q3] = segControls(a, b);
  const lerp = (p: Pt, q: Pt): Pt => ({ x: p.x + (q.x - p.x) * t, y: p.y + (q.y - p.y) * t });
  const l1 = lerp(q0, q1);
  const h = lerp(q1, q2);
  const r2 = lerp(q2, q3);
  const l2 = lerp(l1, h);
  const r1 = lerp(h, r2);
  const m = lerp(l2, r1);
  const ang = norm(Math.atan2(r1.x - l2.x, r1.y - l2.y) * R2D);
  a.out = round(dist(q0, l1));
  b.in = round(dist(r2, q3));
  const mid: Anchor = {
    x: round(m.x),
    y: round(m.y),
    ang: round(ang),
    in: round(Math.max(MIN_HANDLE, dist(l2, m))),
    out: round(Math.max(MIN_HANDLE, dist(m, r1)))
  };
  // The split keeps the speed plan as well as the shape: both halves keep the segment's cap,
  // direction and accel, and its stop moves to the far half, where the original segment ended.
  if (a.segMaxVel !== undefined) mid.segMaxVel = a.segMaxVel;
  if (a.segReversed) mid.segReversed = true;
  if (a.segMaxAccel !== undefined) mid.segMaxAccel = a.segMaxAccel;
  if (a.segStopEnd) {
    mid.segStopEnd = true;
    delete a.segStopEnd;
  }
  anchors.splice(seg + 1, 0, mid);
  return seg + 1;
}

/**
 * Clear segment properties left on the LAST anchor. It starts no segment, so a cap or stop sitting
 * there exports nothing and the setters refuse to touch it. Deleting or reversing can strand one.
 */
export function dropStrandedSegProps(anchors: Anchor[]) {
  const last = anchors[anchors.length - 1];
  if (!last) return;
  delete last.segMaxVel;
  delete last.segStopEnd;
  delete last.segReversed;
  delete last.segMaxAccel;
}

/** Remove anchor i. A path keeps at least two anchors; returns false when it refuses. */
export function deleteAnchor(anchors: Anchor[], i: number): boolean {
  if (anchors.length <= 2 || !anchors[i]) return false;
  anchors.splice(i, 1);
  dropStrandedSegProps(anchors);
  return true;
}

// --- transforms -------------------------------------------------------------------

export type MirrorAxis = 'vertical' | 'horizontal' | 'diag' | 'antidiag' | 'rotate';

/**
 * Mirror the whole path across a field axis (heading 0 = +Y, CW+). Positions and travel directions
 * transform together; handle lengths are unchanged.
 */
export function mirrorAnchors(anchors: Anchor[], axis: MirrorAxis): Anchor[] {
  return anchors.map((a) => {
    let x = a.x;
    let y = a.y;
    let ang = a.ang;
    switch (axis) {
      case 'vertical': // reflect across x = 0 (swap alliance left↔right)
        x = -a.x;
        ang = -a.ang;
        break;
      case 'horizontal': // reflect across y = 0
        y = -a.y;
        ang = 180 - a.ang;
        break;
      case 'diag': // reflect across y = x
        x = a.y;
        y = a.x;
        ang = 90 - a.ang;
        break;
      case 'antidiag': // reflect across y = -x
        x = -a.y;
        y = -a.x;
        ang = 270 - a.ang;
        break;
      case 'rotate': // 180° rotation about the field centre
        x = -a.x;
        y = -a.y;
        ang = a.ang + 180;
        break;
    }
    return { ...a, x: round(x), y: round(y), ang: round(norm(ang)) };
  });
}

/**
 * Reverse travel direction: flip anchor order, spin each 180°, swap handles.
 *
 * Segment properties ride on the anchor that STARTS their segment, so geometric segment j becomes
 * segment n-2-j once reversed. A stopEnd moves back one further still, onto whatever segment now
 * ARRIVES at the anchor the stop belongs to; a stop at the old finish has nowhere to land.
 */
export function reverseAnchors(old: Anchor[]): Anchor[] {
  const n = old.length;
  const flipped = old
    .slice()
    .reverse()
    .map((a) => {
      const b: Anchor = { ...a, ang: round(norm(a.ang + 180)), in: a.out, out: a.in };
      delete b.segMaxVel;
      delete b.segStopEnd;
      delete b.segReversed;
      delete b.segMaxAccel;
      return b;
    });
  for (let j = 0; j < n - 1; j++) {
    const to = flipped[n - 2 - j];
    if (old[j].segMaxVel !== undefined) to.segMaxVel = old[j].segMaxVel;
    if (old[j].segReversed) to.segReversed = true;
    if (old[j].segMaxAccel !== undefined) to.segMaxAccel = old[j].segMaxAccel;
    if (old[j].segStopEnd && n - 3 - j >= 0) flipped[n - 3 - j].segStopEnd = true;
  }
  return flipped;
}
