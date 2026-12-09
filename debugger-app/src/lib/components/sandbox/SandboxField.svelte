<script lang="ts">
  import { untrack } from 'svelte';
  import Robot from '../Robot.svelte';
  import Waypoint from '../Waypoint.svelte';
  import TurnOverlay from '../TurnOverlay.svelte';
  import BoomerangOverlay from '../BoomerangOverlay.svelte';
  import { settings, holesToInches } from '$lib/stores/settings.svelte';
  import {
    sandbox,
    getRoute,
    sandboxPoseAt,
    segmentAt,
    editNumber,
    editStructField,
    setCallArg,
    pathDeclFor,
    pathAnchors,
    pathStartInfo,
    beginPathDrag,
    dragPath,
    endPathDrag,
    pathInsertAnchor,
    pathAppendAnchor,
    pushUndo
  } from '$lib/stores/sandbox.svelte';
  import { viewOpts } from '$lib/stores/pursuit.svelte';
  import { moveAnchor as anchorMove, moveHandle, snapHandle, snapCoord, segControls } from '$lib/trajectory/anchors';
  import { bezierAt } from '$lib/sandbox/ramsete';
  import { toScreen } from '$lib/field/coords';
  import { backdropSrc, fieldImageRect } from '$lib/field/backdrops';
  import { movementColor, isTurn } from '$lib/trace/labels';
  import { base } from '$app/paths';
  import type { CallStmt, BoomDeclStmt, PathDeclStmt, PointLit } from '$lib/sandbox/parse';
  import type { Movement } from '$lib/trace/types';
  import type { SimSegment } from '$lib/sandbox/sim';

  /** minimal Movement stand-in so replay overlay components render 1:1 */
  function asMovement(seg: SimSegment): Movement {
    return { index: seg.stmtIndex, type: seg.fn } as unknown as Movement;
  }

  const SIZE = 144;
  const fieldRect = fieldImageRect(SIZE);
  // the OPEN AUTON's field, not settings.fieldBackdrop — Settings' picker
  // still drives Replay and the Trajectory Generator, but a sandbox route
  // carries its own game (see TabState.field).
  const fieldImg = $derived(backdropSrc(sandbox.field, base));

  const route = $derived(getRoute());
  const pose = $derived(sandboxPoseAt(sandbox.time));

  const D2R = Math.PI / 180;
  const R2D = 180 / Math.PI;

  // Speed → color ramp for the trajectory spline — the SAME ramp and
  // mapping the Trajectory Generator's field uses (pursuit.svelte.ts's
  // speedColor/speedRange: red → yellow → green, spanning the path's OWN
  // [min,max] speed so a uniformly-fast path doesn't just saturate green).
  // Reproduced locally rather than imported — that module is read-only here,
  // edited by a different session.
  const TRAJ_RAMP: [number, number, number][] = [
    [0xef, 0x44, 0x44],
    [0xfa, 0xcc, 0x15],
    [0x3e, 0xc9, 0x7e]
  ];
  function trajSpeedColor(v: number, lo: number, hi: number): string {
    const span = Math.max(1e-6, hi - lo);
    const t = Math.max(0, Math.min(1, (v - lo) / span));
    const f = t < 0.5 ? t * 2 : (t - 0.5) * 2;
    const [a, b] = t < 0.5 ? [TRAJ_RAMP[0], TRAJ_RAMP[1]] : [TRAJ_RAMP[1], TRAJ_RAMP[2]];
    const c = a.map((x, i) => Math.round(x + (b[i] - x) * f));
    return `rgb(${c[0]}, ${c[1]}, ${c[2]})`;
  }
  /** The colour window for a baked schedule: its own [min,max] |speed|, so the
   *  slowest stretch reads red and the fastest green — falls back to [0,vmax]
   *  when the path is nearly constant-speed (nothing to spread across). */
  function trajSpeedRange(rows: { v: number }[], vmax: number): { lo: number; hi: number } {
    let lo = Infinity;
    let hi = -Infinity;
    for (const r of rows) {
      const av = Math.abs(r.v);
      if (av < lo) lo = av;
      if (av > hi) hi = av;
    }
    if (!isFinite(lo) || hi - lo < 3) return { lo: 0, hi: Math.max(1, vmax) };
    return { lo, hi };
  }

  // --- handle model -----------------------------------------------------------

  // bmH1 / bmH2 / bmPad are ramsete.boomerangTo's two handle lengths and its padding.
  type Role = 'target' | 'heading' | 'distance' | 'carrot' | 'glead' | 'startpos' | 'startheading' | 'bmH1' | 'bmH2' | 'bmPad';
  const SECONDARY = new Set<Role>(['heading', 'startheading', 'carrot', 'glead', 'bmH1', 'bmH2', 'bmPad']);
  interface Handle {
    stmtIndex: number;
    role: Role;
    x: number;
    y: number;
    color: string;
    // pivot the handle orbits/extends from — used to draw a connector stem
    ox?: number;
    oy?: number;
  }

  const HEADING_KNOB_R = 13; // in — knob orbit radius for heading handles

  const handles = $derived.by((): Handle[] => {
    const out: Handle[] = [];
    const { parsed, sim } = route;
    const segByStmt = new Map(sim.segments.map((s) => [s.stmtIndex, s]));

    for (let i = 0; i < parsed.stmts.length; i++) {
      const s = parsed.stmts[i];
      if (s.kind !== 'call') continue;
      const seg = segByStmt.get(i);
      const col = movementColor(s.fn);

      const num = (k: number) => (s.args[k]?.kind === 'num' ? (s.args[k] as { lit: { value: number } }).lit.value : null);

      if (s.fn === 'chassis.setPos' && sim.startPose) {
        const x = num(0) ?? 0;
        const y = num(1) ?? 0;
        const h = num(2) ?? 0;
        out.push({ stmtIndex: i, role: 'startpos', x, y, color: '#fbbf24' });
        out.push({
          stmtIndex: i,
          role: 'startheading',
          x: x + HEADING_KNOB_R * Math.sin(h * D2R),
          y: y + HEADING_KNOB_R * Math.cos(h * D2R),
          color: '#fbbf24',
          ox: x,
          oy: y
        });
        continue;
      }
      if (!seg) continue;

      switch (s.fn) {
        case 'moveTo':
        case 'facePoint':
        case 'swingOnLeftToPoint':
        case 'swingOnRightToPoint': {
          const x = num(0);
          const y = num(1);
          if (x !== null && y !== null) out.push({ stmtIndex: i, role: 'target', x, y, color: col });
          break;
        }
        case 'face':
        case 'swingOnLeft':
        case 'swingOnRight': {
          const h = num(0);
          if (h !== null) {
            out.push({
              stmtIndex: i,
              role: 'heading',
              x: seg.end.x + HEADING_KNOB_R * Math.sin(h * D2R),
              y: seg.end.y + HEADING_KNOB_R * Math.cos(h * D2R),
              color: col,
              ox: seg.end.x,
              oy: seg.end.y
            });
          }
          break;
        }
        case 'driveForward':
        case 'driveBackward': {
          const d = num(0);
          if (d !== null) {
            // driveForward(distance, ...) / driveBackward(distance, ...) — distance
            // is a POSITIVE magnitude in both. The handle sits `distance` along the
            // held heading for forward, and `-distance` along it for backward.
            const hh = num(2) ?? seg.start.h;
            const dirSign = s.fn === 'driveBackward' ? -1 : 1;
            out.push({
              stmtIndex: i,
              role: 'distance',
              x: seg.start.x + dirSign * d * Math.sin(hh * D2R),
              y: seg.start.y + dirSign * d * Math.cos(hh * D2R),
              color: col,
              ox: seg.start.x,
              oy: seg.start.y
            });
          }
          break;
        }
        case 'ramsete.boomerangTo': {
          const g = seg.rsBoom;
          if (!g) break;
          const c0 = g.segs[0];
          out.push({ stmtIndex: i, role: 'target', x: g.target.x, y: g.target.y, color: col });
          out.push({
            stmtIndex: i,
            role: 'heading',
            x: g.target.x + HEADING_KNOB_R * Math.sin(g.heading * D2R),
            y: g.target.y + HEADING_KNOB_R * Math.cos(g.heading * D2R),
            color: col,
            ox: g.target.x,
            oy: g.target.y
          });
          out.push({ stmtIndex: i, role: 'bmH1', x: c0.b.x, y: c0.b.y, color: col, ox: c0.a.x, oy: c0.a.y });
          out.push({ stmtIndex: i, role: 'bmH2', x: c0.c.x, y: c0.c.y, color: col, ox: c0.d.x, oy: c0.d.y });
          if (g.padding > 0) out.push({ stmtIndex: i, role: 'bmPad', x: c0.d.x, y: c0.d.y, color: col, ox: g.target.x, oy: g.target.y });
          break;
        }
        case 'boomerangTo': {
          if (seg.boom) {
            const b = seg.boom;
            out.push({ stmtIndex: i, role: 'target', x: b.target.x, y: b.target.y, color: col });
            out.push({
              stmtIndex: i,
              role: 'heading',
              x: b.target.x + HEADING_KNOB_R * Math.sin(b.heading * D2R),
              y: b.target.y + HEADING_KNOB_R * Math.cos(b.heading * D2R),
              color: col,
              ox: b.target.x,
              oy: b.target.y
            });
            out.push({ stmtIndex: i, role: 'carrot', x: b.initCarrot.x, y: b.initCarrot.y, color: col });
            out.push({
              stmtIndex: i,
              role: 'glead',
              x: b.initCarrot.x + (b.target.x - b.initCarrot.x) * b.gLead,
              y: b.initCarrot.y + (b.target.y - b.initCarrot.y) * b.gLead,
              color: col
            });
          }
          break;
        }
      }
    }
    return out;
  });

  // --- drag plumbing ------------------------------------------------------------

  let svgEl: SVGSVGElement | undefined = $state();
  let drag: { stmtIndex: number; role: Role } | null = $state(null);
  // Has this drag gesture (either `drag` or `pathDrag` below — mutually
  // exclusive) committed its one undo snapshot yet? Mirrors pursuit's own
  // dragDirty (PursuitField.svelte): a drag can run many pointermove frames,
  // and pushUndo must fire exactly once per gesture, not once per frame — see
  // sandbox.svelte.ts's pushUndo doc for why a coalesce key alone isn't
  // enough for this case (a slow drag can outlast the coalescing window).
  let dragDirty = false;

  // live field coordinate under the cursor (inches), shown as a readout
  let hoverCoord = $state<{ x: number; y: number } | null>(null);

  function toFieldCoords(e: PointerEvent): { x: number; y: number } | null {
    if (!svgEl) return null;
    const m = svgEl.getScreenCTM();
    if (!m) return null;
    const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(m.inverse());
    return { x: p.x - SIZE / 2, y: SIZE / 2 - p.y };
  }

  function onHoverMove(e: PointerEvent) {
    const f = toFieldCoords(e);
    hoverCoord = f ? { x: Math.round(f.x * 10) / 10, y: Math.round(f.y * 10) / 10 } : null;
  }

  function startDrag(e: PointerEvent, h: Handle) {
    e.stopPropagation();
    e.preventDefault();
    drag = { stmtIndex: h.stmtIndex, role: h.role };
    dragDirty = false;
    sandbox.selected = h.stmtIndex;
    sandbox.playing = false;
  }

  /** fresh statement + segment after any text rewrite */
  function fresh(stmtIndex: number) {
    const r = getRoute();
    return {
      stmt: r.parsed.stmts[stmtIndex] as CallStmt | BoomDeclStmt | undefined,
      seg: r.sim.segments.find((s) => s.stmtIndex === stmtIndex),
      parsed: r.parsed
    };
  }

  function boomInitOf(stmt: CallStmt | undefined, parsed: ReturnType<typeof getRoute>['parsed']) {
    if (!stmt || stmt.kind !== 'call') return null;
    const a0 = stmt.args[0];
    if (a0?.kind === 'ident') return parsed.booms[a0.name]?.init ?? null;
    if (a0?.kind === 'struct') return a0.init;
    return null;
  }

  const round = (v: number, step: number) => Math.round(v / step) * step;

  function onDragMove(e: PointerEvent) {
    if (!drag) return;
    const f = toFieldCoords(e);
    if (!f) return;
    // Push exactly once per drag gesture, at the first frame that actually
    // edits something — every later frame just rewrites the same undo step's
    // "after" state (Feature 3).
    if (!dragDirty) {
      pushUndo();
      dragDirty = true;
    }
    const { stmtIndex, role } = drag;
    const { stmt, seg, parsed } = fresh(stmtIndex);
    if (!stmt) return;

    if (role === 'startpos' || role === 'target') {
      if (stmt.kind === 'call' && stmt.fn === 'boomerangTo') {
        const init = boomInitOf(stmt, parsed);
        if (!init) return;
        editStructField(init, 'x', round(f.x, 0.1));
        const again = fresh(stmtIndex);
        const init2 = boomInitOf(again.stmt as CallStmt, again.parsed);
        if (init2) editStructField(init2, 'y', round(f.y, 0.1));
      } else if (stmt.kind === 'call') {
        const a0 = stmt.args[0];
        const a1 = stmt.args[1];
        if (a0?.kind === 'num') editNumber(a0.lit, round(f.x, 0.1));
        const again = fresh(stmtIndex).stmt as CallStmt | undefined;
        const b1 = again?.kind === 'call' ? again.args[1] : undefined;
        if (b1?.kind === 'num') editNumber(b1.lit, round(f.y, 0.1));
        void a1;
      }
      return;
    }

    if (role === 'startheading' || role === 'heading') {
      // pivot: setPos/face → robot spot; boomerang → the target point
      let px = 0;
      let py = 0;
      if (stmt.kind === 'call' && stmt.fn === 'chassis.setPos') {
        px = stmt.args[0]?.kind === 'num' ? stmt.args[0].lit.value : 0;
        py = stmt.args[1]?.kind === 'num' ? stmt.args[1].lit.value : 0;
      } else if (stmt.kind === 'call' && stmt.fn === 'boomerangTo') {
        const init = boomInitOf(stmt, parsed);
        const bx = init?.fields.x;
        const by = init?.fields.y;
        px = bx && typeof bx.value === 'number' ? bx.value : 0;
        py = by && typeof by.value === 'number' ? by.value : 0;
      } else if (stmt.kind === 'call' && stmt.fn === 'ramsete.boomerangTo' && seg?.rsBoom) {
        px = seg.rsBoom.target.x;
        py = seg.rsBoom.target.y;
      } else if (seg) {
        px = seg.end.x;
        py = seg.end.y;
      }
      let h = Math.atan2(f.x - px, f.y - py) * R2D;
      h = round(h, 1);
      if (h < 0) h += 360;
      if (stmt.kind === 'call' && stmt.fn === 'boomerangTo') {
        const init = boomInitOf(stmt, parsed);
        if (init) editStructField(init, 'heading', h, 0);
      } else if (stmt.kind === 'call') {
        const a = stmt.fn === 'chassis.setPos' || stmt.fn === 'ramsete.boomerangTo' ? stmt.args[2] : stmt.args[0];
        if (a?.kind === 'num') editNumber(a.lit, h, 0);
      }
      return;
    }

    // ramsete.boomerangTo's lengths: each knob slides along its own line, and the text keeps the
    // length (the start handle along the direction of travel, the end handle and padding back
    // from the target along the arrival heading).
    if ((role === 'bmH1' || role === 'bmH2' || role === 'bmPad') && stmt.kind === 'call' && seg?.rsBoom) {
      const g = seg.rsBoom;
      let ox: number;
      let oy: number;
      let ux: number;
      let uy: number;
      if (role === 'bmH1') {
        ox = g.segs[0].a.x;
        oy = g.segs[0].a.y;
        ux = Math.sin(g.startHeading * D2R);
        uy = Math.cos(g.startHeading * D2R);
      } else {
        ox = role === 'bmH2' ? g.segs[0].d.x : g.target.x;
        oy = role === 'bmH2' ? g.segs[0].d.y : g.target.y;
        ux = -Math.sin(g.heading * D2R);
        uy = -Math.cos(g.heading * D2R);
      }
      const len = Math.max(0, round((f.x - ox) * ux + (f.y - oy) * uy, 0.5));
      setCallArg(stmt, role === 'bmH1' ? 3 : role === 'bmH2' ? 4 : 5, len);
      return;
    }

    if (role === 'distance' && stmt.kind === 'call' && seg) {
      const hh = stmt.args[2]?.kind === 'num' ? stmt.args[2].lit.value : seg.start.h;
      const ux = Math.sin(hh * D2R);
      const uy = Math.cos(hh * D2R);
      const proj = (f.x - seg.start.x) * ux + (f.y - seg.start.y) * uy;
      // driveForward(distance, ...) / driveBackward(distance, ...) both take a
      // POSITIVE magnitude — forward reads the projection along the held heading
      // directly, backward reads it negated (dragging further behind the start
      // grows a driveBackward's distance). Dragging past the pivot to the wrong
      // side clamps at 0 rather than writing a negative distance.
      const raw = stmt.fn === 'driveBackward' ? -proj : proj;
      const d = Math.max(0, round(raw, 0.5));
      const a0 = stmt.args[0];
      if (a0?.kind === 'num') editNumber(a0.lit, d);
      return;
    }

    if ((role === 'carrot' || role === 'glead') && stmt.kind === 'call' && seg?.boom) {
      const b = seg.boom;
      const init = boomInitOf(stmt, parsed);
      if (!init) return;
      if (role === 'carrot') {
        // project the pointer onto the lead axis behind the target
        const leadSign = b.backward ? 1 : -1;
        const ux = leadSign * Math.sin(b.heading * D2R);
        const uy = leadSign * Math.cos(b.heading * D2R);
        const proj = (f.x - b.target.x) * ux + (f.y - b.target.y) * uy;
        const initialDist = Math.hypot(b.target.x - seg.start.x, b.target.y - seg.start.y);
        if (initialDist < 1) return;
        const lead = Math.min(1.5, Math.max(0.05, proj / initialDist));
        editStructField(init, 'lead', round(lead, 0.01), 2);
      } else {
        const vx = b.target.x - b.initCarrot.x;
        const vy = b.target.y - b.initCarrot.y;
        const len2 = vx * vx + vy * vy;
        if (len2 < 1e-6) return;
        const u = ((f.x - b.initCarrot.x) * vx + (f.y - b.initCarrot.y) * vy) / len2;
        editStructField(init, 'gLead', round(Math.min(1, Math.max(0, u)), 0.01), 2);
      }
      return;
    }
  }

  // --- zoom + pan --------------------------------------------------------------
  // The svg viewBox becomes a window into the field, scaled by `zoom` and
  // centered on `center` (in viewBox/screen units). getScreenCTM reflects the
  // live viewBox, so handle drags stay pixel-accurate at any zoom.
  let zoom = $state(1);
  let center = $state({ sx: SIZE / 2, sy: SIZE / 2 });
  const ZOOM_MIN = 1;
  const ZOOM_MAX = 6;
  const clampN = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, v));

  const view = $derived.by(() => {
    const w = fieldRect.w / zoom;
    const h = fieldRect.h / zoom;
    let x = center.sx - w / 2;
    let y = center.sy - h / 2;
    // edge-clamp like a game camera, except in POV where the robot stays centred
    if (!(follow && povLock)) {
      x = clampN(x, fieldRect.x, fieldRect.x + fieldRect.w - w);
      y = clampN(y, fieldRect.y, fieldRect.y + fieldRect.h - h);
    }
    return { x, y, w, h };
  });

  // handle sizes are authored in screen units and divided by zoom so they stay
  // a constant on-screen size (don't balloon when you zoom in)
  const hs = $derived(1 / zoom);

  // during playback, the segment under the playhead is "active"; the rest fade
  const activeSeg = $derived(sandbox.playing ? segmentAt(sandbox.time) : null);
  function segOpacity(stmtIndex: number): number {
    if (sandbox.playing && activeSeg) return activeSeg.stmtIndex === stmtIndex ? 1 : 0.26;
    return 1;
  }

  /** client px → viewBox units, via the current CTM */
  function toViewPoint(clientX: number, clientY: number): { x: number; y: number } | null {
    if (!svgEl) return null;
    const m = svgEl.getScreenCTM();
    if (!m) return null;
    const p = new DOMPoint(clientX, clientY).matrixTransform(m.inverse());
    return { x: p.x, y: p.y };
  }

  function setZoom(next: number, anchorClientX?: number, anchorClientY?: number) {
    const z0 = zoom;
    const z1 = clampN(next, ZOOM_MIN, ZOOM_MAX);
    if (z1 === z0) return;
    if (anchorClientX !== undefined && anchorClientY !== undefined) {
      const a = toViewPoint(anchorClientX, anchorClientY);
      if (a) {
        // keep the point under the cursor fixed while the window rescales
        center = { sx: a.x + (center.sx - a.x) * (z0 / z1), sy: a.y + (center.sy - a.y) * (z0 / z1) };
      }
    }
    zoom = z1;
  }
  function zoomStep(mult: number) {
    setZoom(zoom * mult);
  }
  function onWheel(e: WheelEvent) {
    e.preventDefault();
    setZoom(zoom * (e.deltaY < 0 ? 1.12 : 1 / 1.12), e.clientX, e.clientY);
  }

  // --- Replay-style camera: Follow the robot + POV heading lock + zoom --------
  // While Follow is on, ease `center` toward the robot's screen position each
  // frame (frame-rate independent) so the view tracks it through playback and
  // scrubbing. POV additionally rotates the world so the robot stays upright.
  let follow = $state(false);
  let povLock = $state(false);
  let camH = $state(0); // smoothed heading (deg) for POV
  const CAM_TAU = 0.14; // s — smaller = stiffer
  const FOLLOW_ZOOM = 2.5;
  const wrapDeg = (a: number) => {
    while (a > 180) a -= 360;
    while (a < -180) a += 360;
    return a;
  };
  function toggleFollow() {
    follow = !follow;
    if (follow) {
      if (zoom < 1.5) zoom = FOLLOW_ZOOM;
      const p = sandboxPoseAt(sandbox.time);
      if (p) {
        const s = toScreen(p.x, p.y);
        center = { sx: s.sx, sy: s.sy };
        camH = p.h;
      }
    } else {
      povLock = false;
      zoom = 1;
      center = { sx: SIZE / 2, sy: SIZE / 2 };
    }
  }
  function togglePov() {
    povLock = !povLock;
    if (povLock && !follow) toggleFollow();
  }
  const worldTransform = $derived(
    follow && povLock ? `rotate(${(-camH).toFixed(3)} ${center.sx.toFixed(2)} ${center.sy.toFixed(2)})` : undefined
  );
  $effect(() => {
    if (!follow) return;
    let raf = 0;
    let last = performance.now();
    const stepCam = (now: number) => {
      const dt = Math.min((now - last) / 1000, 0.1);
      last = now;
      const p = sandboxPoseAt(sandbox.time);
      if (p) {
        const s = toScreen(p.x, p.y);
        const a = 1 - Math.exp(-dt / CAM_TAU);
        center = { sx: center.sx + (s.sx - center.sx) * a, sy: center.sy + (s.sy - center.sy) * a };
        camH = camH + wrapDeg(p.h - camH) * a;
      }
      raf = requestAnimationFrame(stepCam);
    };
    raf = requestAnimationFrame(stepCam);
    return () => cancelAnimationFrame(raf);
  });

  // Pan: drag on empty field background. A press that never moves is a
  // deselect-click instead.
  let pan: { ctm: DOMMatrix; startView: { x: number; y: number }; center0: { sx: number; sy: number }; moved: boolean } | null =
    $state(null);
  function onSvgPointerDown(e: PointerEvent) {
    if (drag || pathDrag) return; // a handle grabbed it (stopPropagation) — not our event
    const m = svgEl?.getScreenCTM();
    if (!m) return;
    const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(m.inverse());
    pan = { ctm: m, startView: { x: p.x, y: p.y }, center0: { ...center }, moved: false };
  }
  function onPointerMoveTop(e: PointerEvent) {
    if (pathDrag) {
      onPathDragMove(e);
      return;
    }
    if (drag) {
      onDragMove(e);
      return;
    }
    if (pan) {
      const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(pan.ctm.inverse());
      const dx = p.x - pan.startView.x;
      const dy = p.y - pan.startView.y;
      if (Math.abs(dx) + Math.abs(dy) > 0.4) {
        pan.moved = true;
        follow = false; // manual pan takes over from the follow cam
      }
      center = { sx: pan.center0.sx - dx, sy: pan.center0.sy - dy };
    }
  }
  function onPointerUpTop() {
    if (pathDrag) {
      pathDrag = null;
      endPathDrag();
      return;
    }
    if (drag) {
      endDrag();
      return;
    }
    if (pan) {
      // A click on open field does not change the selected STATEMENT — the caret owns that, and
      // clearing it here would also eat the first click of a double-click-to-extend. It does drop
      // the selected anchor, as a background click does in the generator.
      if (!pan.moved) sandbox.selectedAnchor = null;
      pan = null;
    }
  }

  function endDrag() {
    drag = null;
  }

  // --- path editing: the Trajectory Generator's spline editor ---------------------
  // Active when the selected statement is a path declaration, a ramsete.trajectory call, or the
  // Trajectory it bakes. The path is shown and edited as the generator's anchors — one tangent bar
  // through each anchor, the same snapping, the same double-click gestures — and every edit runs
  // the generator's own function from $lib/trajectory/anchors (see the store's editPath).
  interface EditPath {
    pathName: string;
    decl: PathDeclStmt;
  }
  const activePath = $derived.by((): EditPath | null => {
    const decl = pathDeclFor(route.parsed, sandbox.selected);
    return decl ? { pathName: decl.name, decl } : null;
  });

  // While a path is being edited the field shows ONLY its trajectory: every other movement's
  // polyline/waypoints/turns/boomerang geometry/tip handles disappear so the spline being edited
  // isn't competing with the rest of the route.
  const editingTraj = $derived(activePath !== null);
  function trajVisible(seg: SimSegment): boolean {
    return !editingTraj || (seg.fn === 'ramsete.trajectory' && seg.traj?.pathName === activePath!.pathName);
  }

  const pathAnchorList = $derived(activePath ? pathAnchors(activePath.decl) : []);

  // tangent handles for EVERY anchor — collinear, so one straight bar through the anchor
  const handleBars = $derived(
    pathAnchorList.map((a, i) => {
      const d = { x: Math.sin(a.ang * D2R), y: Math.cos(a.ang * D2R) };
      const out = i < pathAnchorList.length - 1 ? { x: a.x + d.x * a.out, y: a.y + d.y * a.out } : null;
      const inn = i > 0 ? { x: a.x - d.x * a.in, y: a.y - d.y * a.in } : null;
      return { i, a, out, inn };
    })
  );

  // The robot as this path starts — the generator draws its start pose as the robot; here the
  // robot is wherever the route has left it, so it is drawn as a ghost beside the first anchor.
  const startGhost = $derived(activePath && !sandbox.playing ? pathStartInfo(activePath.pathName) : null);

  // optional snap grid, the generator's (shared viewOpts.snap)
  const gridLines = $derived.by(() => {
    const g = viewOpts.snap;
    if (!activePath || !g) return [] as { x1: number; y1: number; x2: number; y2: number }[];
    const half = SIZE / 2;
    const lines: { x1: number; y1: number; x2: number; y2: number }[] = [];
    for (let x = -half; x <= half + 1e-6; x += g) {
      const a = toScreen(x, -half);
      const b = toScreen(x, half);
      lines.push({ x1: a.sx, y1: a.sy, x2: b.sx, y2: b.sy });
    }
    for (let y = -half; y <= half + 1e-6; y += g) {
      const a = toScreen(-half, y);
      const b = toScreen(half, y);
      lines.push({ x1: a.sx, y1: a.sy, x2: b.sx, y2: b.sy });
    }
    return lines;
  });

  type PathDrag = { name: string; kind: 'anchor'; i: number } | { name: string; kind: 'handle'; i: number; side: 'out' | 'in' };
  let pathDrag: PathDrag | null = $state(null);

  function startPathDrag(e: PointerEvent, d: PathDrag) {
    e.stopPropagation();
    e.preventDefault();
    sandbox.playing = false;
    sandbox.selectedAnchor = d.i;
    // ⌫ and the arrow keys act on the selected anchor, so the code editor must not keep focus
    (document.activeElement as HTMLElement | null)?.blur?.();
    beginPathDrag(d.name);
    pathDrag = d;
  }

  function onPathDragMove(e: PointerEvent) {
    if (!pathDrag) return;
    const f = toFieldCoords(e);
    if (!f) return;
    const d = pathDrag;
    if (d.kind === 'anchor') {
      let x = f.x;
      let y = f.y;
      if (viewOpts.snap > 0 && !e.altKey) {
        x = snapCoord(x, viewOpts.snap);
        y = snapCoord(y, viewOpts.snap);
      }
      dragPath(d.name, (a) => anchorMove(a, d.i, x, y));
    } else {
      dragPath(d.name, (a) => {
        const p = snapHandle(a[d.i], f, viewOpts.angleSnap, { shift: e.shiftKey, alt: e.altKey });
        moveHandle(a, d.i, d.side, p.x, p.y);
      });
    }
  }

  // live readout of whatever is being dragged (the generator's floating chip)
  const dragInfo = $derived.by(() => {
    if (!pathDrag) return null;
    const a = pathAnchorList[pathDrag.i];
    if (!a) return null;
    if (pathDrag.kind === 'anchor')
      return [
        ['X', a.x.toFixed(1)],
        ['Y', a.y.toFixed(1)],
        ['DIR', Math.round(a.ang) + '°']
      ];
    return [
      ['LEN', (pathDrag.side === 'out' ? a.out : a.in).toFixed(1) + '"'],
      ['ANG', Math.round(a.ang) + '°']
    ];
  });

  /** Double-click ON the curve inserts an anchor there (shape-preserving split); anywhere else
   *  appends one to the end of the path — the generator's two gestures. */
  function onFieldDblClick(e: MouseEvent) {
    if (!activePath || !svgEl) return;
    const m = svgEl.getScreenCTM();
    if (!m) return;
    const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(m.inverse());
    const fx = p.x - SIZE / 2;
    const fy = SIZE / 2 - p.y;
    const SAMPLES = 60;
    let bestSeg = -1;
    let bestT = 0.5;
    let bestD = Infinity;
    for (let si = 0; si < pathAnchorList.length - 1; si++) {
      const [a, b, c, d] = segControls(pathAnchorList[si], pathAnchorList[si + 1]);
      for (let k = 0; k <= SAMPLES; k++) {
        const t = k / SAMPLES;
        const pt = bezierAt({ a, b, c, d }, t);
        const dd = Math.hypot(pt.x - fx, pt.y - fy);
        if (dd < bestD) {
          bestD = dd;
          bestSeg = si;
          bestT = t;
        }
      }
    }
    if (bestSeg >= 0 && bestD < 4 / zoom + 2) pathInsertAnchor(activePath.pathName, bestSeg, bestT);
    else pathAppendAnchor(activePath.pathName, fx, fy);
  }

  // --- rendering helpers ----------------------------------------------------------

  // Trajectory polyline — same design as replay's Path.svelte: full-resolution
  // odometry points, joined start→end. Prepending the segment's start pose
  // closes the tiny gap to the previous segment (they share that point).
  function segPoints(seg: { start: { x: number; y: number }; ticks: { x: number; y: number }[] }): string {
    const pts = [seg.start, ...seg.ticks];
    return pts.map((p) => { const s = toScreen(p.x, p.y); return `${s.sx},${s.sy}`; }).join(' ');
  }

  function polyPoints(pts: { x: number; y: number }[]): string {
    return pts.map((p) => { const s = toScreen(p.x, p.y); return `${s.sx},${s.sy}`; }).join(' ');
  }

  const selected = $derived(sandbox.selected);
  const selBoom = $derived.by(() => {
    if (selected === null) return null;
    const seg = route.sim.segments.find((s) => s.stmtIndex === selected);
    return seg?.boom ?? null;
  });
  // segment under the playhead (whether playing or scrubbed) — drives the live
  // boomerang lead visualization while the robot runs a boomerang.
  const playheadSeg = $derived(sandbox.time > 0 ? segmentAt(sandbox.time) : null);

  // There is no drawing flip for a backward trajectory any more. `backward` now
  // reverses the PATH itself (trajectory.cpp XORs it onto every segment's
  // .reversed), so the bake already emits headings flipped 180 and negative
  // speeds — pose.h is nose-last on its own, and flipping it again here would
  // cancel out and draw the robot facing its direction of travel.
  // static lead geometry (axis + estimate tracks) shows when the boom is
  // selected for editing OR the playhead is inside it
  const activeBoom = $derived(playheadSeg?.boom ?? null);
  const showBoom = $derived(selBoom ?? activeBoom);
  // LIVE boomerang geometry at the playhead — the exact replay BoomerangOverlay
  // (staging lines, retracting carrot, trailing ghost, exit plane, turn arc),
  // fed from the sim's per-tick carrot/ghost/stage data via the override prop.
  const boomOverride = $derived.by(() => {
    const seg = playheadSeg;
    if (!seg?.boom || !seg.ticks.length) return null;
    let idx = 0;
    for (let i = 0; i < seg.ticks.length; i++) {
      if (seg.ticks[i].t <= sandbox.time) idx = i;
      else break;
    }
    const k = seg.ticks[idx];
    if (k.carrotX === undefined || k.ghostX === undefined) return null;
    const prev = seg.ticks[Math.max(0, idx - 1)];
    const b = seg.boom;
    return {
      end: b.target,
      targetH: b.heading,
      perpLine: b.perpLine,
      backward: b.backward,
      init: b.initCarrot,
      carrot: { x: k.carrotX, y: k.carrotY! },
      ghost: { x: k.ghostX, y: k.ghostY! },
      robot: { x: k.x, y: k.y, h: k.h },
      prevH: prev.h,
      stage: k.stage ?? 0,
      arcR: k.arcR ?? 1e4
    };
  });

  // Replay-identical per-segment overlays: Waypoint (target dot + exit-condition
  // halos) for target movements, TurnOverlay for turns, hdd stage circles.
  interface WpInfo {
    seg: SimSegment;
    x: number;
    y: number;
    settleR: number; // settle activation circle
    offset: number; // drivePID.targetOffset — moveTo only, the one waypoint movement that reads it
    crossD: number; // ec.d — ⊥ trip line, slid this far back toward us (-1 = cross off)
    backward: boolean; // reverse move — the line slides the other way
    heading: number; // approach heading for the ⊥ line
    stageR: number; // headingDisableDist circle (moveTo / boomerangTo)
  }
  const wpSegs = $derived.by((): WpInfo[] => {
    const out: WpInfo[] = [];
    const { parsed, sim } = route;
    const k = sandbox.knobs;
    for (const seg of sim.segments) {
      const s = parsed.stmts[seg.stmtIndex];
      if (!s || s.kind !== 'call') continue;
      let x: number | null = null;
      let y: number | null = null;
      let ecArg;
      if (s.fn === 'moveTo') {
        x = s.args[0]?.kind === 'num' ? s.args[0].lit.value : null;
        y = s.args[1]?.kind === 'num' ? s.args[1].lit.value : null;
        ecArg = s.args[2];
      } else if (s.fn === 'boomerangTo' && seg.boom) {
        x = seg.boom.target.x;
        y = seg.boom.target.y;
        ecArg = s.args[1];
      } else if (s.fn === 'ramsete.boomerangTo' && seg.rsBoom) {
        x = seg.rsBoom.target.x;
        y = seg.rsBoom.target.y;
        ecArg = s.args[6];
      } else {
        continue;
      }
      if (x === null || y === null) continue;
      // Omitted fields fall back to the left-panel defaults — except on a RAMSETE movement, whose
      // ec is a C++ default argument and so always the struct's own defaults (see sim.ts trajEc).
      const ramseteEc = s.fn === 'ramsete.boomerangTo';
      let settleR = ramseteEc ? 6 : k.ecLatWithin;
      let crossD = ramseteEc ? -1 : k.ecLatD;
      if (ecArg?.kind === 'struct') {
        const f = ecArg.init.fields;
        if (f.settleWithin && typeof f.settleWithin.value === 'number') settleR = f.settleWithin.value;
        if (f.d && typeof f.d.value === 'number') crossD = f.d.value;
      }
      out.push({
        seg,
        x,
        y,
        settleR,
        offset: s.fn === 'moveTo' ? (seg.pids?.drive.targetOffset ?? 0) : 0,
        crossD,
        backward: seg.backward,
        heading: seg.end.h,
        stageR: s.fn === 'moveTo' || s.fn === 'boomerangTo' ? knobs_hdd() : 0
      });
    }
    return out;
  });
  function knobs_hdd(): number {
    return sandbox.knobs.headingDisableDist;
  }
</script>

<svelte:window onpointermove={onPointerMoveTop} onpointerup={onPointerUpTop} />

<section class="panel field">
  <div class="panel-label">Field — sandbox</div>
  {#if route.sim.error}
    <div class="sim-error">{route.sim.error}</div>
  {/if}

  <div class="canvas">
    <!-- svelte-ignore a11y_click_events_have_key_events a11y_no_noninteractive_element_interactions -->
    <svg
      bind:this={svgEl}
      class="field-svg"
      viewBox="{view.x} {view.y} {view.w} {view.h}"
      preserveAspectRatio="xMidYMid meet"
      class:panning={pan?.moved}
      onpointerdown={onSvgPointerDown}
      onpointermove={onHoverMove}
      onpointerleave={() => (hoverCoord = null)}
      onwheel={onWheel}
      ondblclick={onFieldDblClick}
      role="application"
      aria-label="Sandbox field"
    >
      <!-- Clip to the field: an SVG viewport clips to the ELEMENT box, not the
           viewBox, and `meet` letterboxes the field inside a taller svg — without
           this, anything off-field paints into the empty strip above/below it. -->
      <defs>
        <clipPath id="sb-field-clip">
          <rect x={fieldRect.x} y={fieldRect.y} width={fieldRect.w} height={fieldRect.h} />
        </clipPath>
      </defs>
      <g clip-path="url(#sb-field-clip)">
      <!-- POV lock counter-rotates the whole scene about the camera -->
      <g transform={worldTransform}>
      <image href={fieldImg} x={fieldRect.x} y={fieldRect.y} width={fieldRect.w} height={fieldRect.h} preserveAspectRatio="none" />

      {#if gridLines.length}
        <g class="grid">
          {#each gridLines as l}
            <line x1={l.x1} y1={l.y1} x2={l.x2} y2={l.y2} vector-effect="non-scaling-stroke" />
          {/each}
        </g>
      {/if}

      <!-- simulated trajectory, per movement — replay Path.svelte design.
           trajectory gets this line too now: the robot runs the real
           RAMSETE law against a perfect actuator (item 1), so with an offset
           start it converges onto the schedule rather than riding it exactly
           — this is where the robot actually went, the glow-core spline
           below is the plan it's converging onto. -->
      {#each route.sim.segments as seg (seg.stmtIndex)}
        {#if seg.ticks.length > 0 && trajVisible(seg)}
          <polyline
            points={segPoints(seg)}
            class="traj"
            class:sel={selected === seg.stmtIndex}
            style="stroke: {movementColor(seg.fn)}; opacity: {segOpacity(seg.stmtIndex)}"
            fill="none"
            stroke-width="1.4"
            stroke-linejoin="round"
            stroke-linecap="round"
            vector-effect="non-scaling-stroke"
            onclick={(e) => {
              e.stopPropagation();
              sandbox.selected = seg.stmtIndex;
            }}
            role="presentation"
          />
        {/if}
      {/each}

      <!-- trajectory: the baked schedule as ONE glow-core spline, the
           same treatment PursuitField.svelte uses for its planned curve — this
           is the PLAN the robot is converging onto (the .traj polyline above
           is where it actually went). Colour spans the schedule's own
           [min,max] speed (trajSpeedRange), same as the generator. Reversed
           rows (v < 0) dash the core so a backing-up stretch still reads as
           backing up. -->
      <defs>
        <!-- Region in field units, not %-of-bbox: a bbox-relative region is thin
             wherever the path is, so the blur hits the edge and cuts off square. -->
        <filter id="sb-traj-glow" filterUnits="userSpaceOnUse" x="-24" y="-24" width="192" height="192">
          <feGaussianBlur stdDeviation="1.5" />
        </filter>
      </defs>
      {#each route.sim.segments as seg (seg.stmtIndex + ':sched')}
        {#if seg.traj && trajVisible(seg)}
          {@const range = trajSpeedRange(seg.traj.rows, seg.traj.profileMaxVel)}
          <g opacity={segOpacity(seg.stmtIndex)}>
            <g class="traj-glow" filter="url(#sb-traj-glow)">
              {#each seg.traj.rows as row, i}
                {#if i > 0}
                  {@const a = toScreen(seg.traj.rows[i - 1].x, seg.traj.rows[i - 1].y)}
                  {@const b = toScreen(row.x, row.y)}
                  {@const avgV = (Math.abs(seg.traj.rows[i - 1].v) + Math.abs(row.v)) / 2}
                  <line
                    x1={a.sx}
                    y1={a.sy}
                    x2={b.sx}
                    y2={b.sy}
                    stroke={trajSpeedColor(avgV, range.lo, range.hi)}
                    stroke-width={3.2}
                    stroke-linecap="round"
                  />
                {/if}
              {/each}
            </g>
            <g class="traj-core">
              {#each seg.traj.rows as row, i}
                {#if i > 0}
                  {@const a = toScreen(seg.traj.rows[i - 1].x, seg.traj.rows[i - 1].y)}
                  {@const b = toScreen(row.x, row.y)}
                  {@const avgV = (Math.abs(seg.traj.rows[i - 1].v) + Math.abs(row.v)) / 2}
                  <line
                    x1={a.sx}
                    y1={a.sy}
                    x2={b.sx}
                    y2={b.sy}
                    stroke={trajSpeedColor(avgV, range.lo, range.hi)}
                    stroke-width={1.8}
                    stroke-linecap="round"
                    stroke-dasharray={row.v < 0 ? '2.2 2.2' : undefined}
                    vector-effect="non-scaling-stroke"
                  />
                {/if}
              {/each}
            </g>
          </g>
        {/if}
      {/each}

      <!-- turn overlays — the exact replay TurnOverlay, fed the sim's ticks.
           Hidden while a trajectory is being edited (item 3). -->
      {#each route.sim.segments as seg (seg.stmtIndex + ':turn')}
        {#if isTurn(seg.fn) && seg.ticks.length > 1 && !editingTraj}
          <g opacity={segOpacity(seg.stmtIndex)}>
            <TurnOverlay
              movement={asMovement(seg)}
              trackwidth={sandbox.knobs.trackwidth}
              ticksOverride={seg.ticks}
              boundsOverride={{ start: seg.start, end: seg.end }}
            />
          </g>
        {/if}
      {/each}

      <!-- waypoints — the exact replay Waypoint (dot + exit-condition halos),
           plus the hdd stage circle, styled as in the replay field. Hidden
           while a trajectory is being edited (item 3). -->
      {#each editingTraj ? [] : wpSegs as w (w.seg.stmtIndex + ':wp')}
        {@const sp = toScreen(w.x, w.y)}
        <g opacity={segOpacity(w.seg.stmtIndex)}>
          {#if w.stageR > 0}
            <circle
              cx={sp.sx}
              cy={sp.sy}
              r={w.stageR}
              fill="none"
              stroke={movementColor(w.seg.fn)}
              stroke-width="1"
              stroke-dasharray="2 2"
              opacity="0.55"
              vector-effect="non-scaling-stroke"
            />
          {/if}
          <Waypoint x={w.x} y={w.y} settleR={w.settleR} offset={w.offset} crossD={w.crossD} backward={w.backward} heading={w.heading} />
        </g>
      {/each}

      <!-- boomerang lead geometry for EDITING (selected, or playhead inside):
           lead axis + carrot/ghost estimate tracks. Hidden while a trajectory
           is being edited (item 3). -->
      {#if showBoom && !editingTraj}
        {@const tp = toScreen(showBoom.target.x, showBoom.target.y)}
        {@const cp = toScreen(showBoom.initCarrot.x, showBoom.initCarrot.y)}
        <line x1={tp.sx} y1={tp.sy} x2={cp.sx} y2={cp.sy} class="lead-axis" vector-effect="non-scaling-stroke" />
        {#if showBoom.ghostTrack.length > 1}
          <polyline points={polyPoints(showBoom.ghostTrack)} class="ghost-track" fill="none" vector-effect="non-scaling-stroke" />
        {/if}
        {#if showBoom.carrotTrack.length > 1}
          <polyline points={polyPoints(showBoom.carrotTrack)} class="carrot-track" fill="none" vector-effect="non-scaling-stroke" />
        {/if}
      {/if}

      <!-- LIVE boomerang at the playhead — the exact replay overlay: staging
           lines (ghost/carrot/end, active stage highlighted), retracting carrot,
           trailing ghost, initial-carrot anchor, exit plane, turn arc. Hidden
           while a trajectory is being edited (item 3). -->
      {#if boomOverride && !editingTraj}
        <BoomerangOverlay override={boomOverride} />
      {/if}

      <!-- the robot as the edited path starts, where the generator draws its start pose -->
      {#if startGhost}
        <g class="start-ghost">
          <Robot x={startGhost.pose.x} y={startGhost.pose.y} h={startGhost.pose.h} width={holesToInches(settings.robotWidthHoles)} length={holesToInches(settings.robotLengthHoles)} />
        </g>
      {/if}

      <!-- robot at the playhead -->
      {#if pose}
        <Robot x={pose.x} y={pose.y} h={pose.h} width={holesToInches(settings.robotWidthHoles)} length={holesToInches(settings.robotLengthHoles)} />
      {/if}

      <!-- drag layer: invisible hit circles on the movement tips; the visible
           marks are the replay waypoint dots above. Secondary handles (heading /
           carrot / gLead) appear only for the selected movement. Hidden while a
           trajectory is being edited (item 3) — the path's own control points
           (below) are the only handles that make sense then. -->
      {#each editingTraj ? [] : handles as h (h.stmtIndex + ':' + h.role)}
        {@const sp = toScreen(h.x, h.y)}
        {@const isSel = selected === h.stmtIndex}
        {@const secondary = SECONDARY.has(h.role)}
        {#if !secondary || isSel}
          {#if secondary && h.ox !== undefined && h.oy !== undefined}
            {@const op = toScreen(h.ox, h.oy)}
            <line x1={op.sx} y1={op.sy} x2={sp.sx} y2={sp.sy} class="stem sel" style="stroke: {h.color}" vector-effect="non-scaling-stroke" />
          {/if}

          {#if h.role === 'heading' || h.role === 'startheading'}
            <circle cx={sp.sx} cy={sp.sy} r={1.6 * hs} class="knob rk" style="fill: {h.color}" onpointerdown={(e) => startDrag(e, h)} role="presentation" />
          {:else if h.role === 'carrot'}
            {@const cr = 1.7 * hs}
            <rect x={sp.sx - cr} y={sp.sy - cr} width={2 * cr} height={2 * cr} rx={0.4 * hs} transform="rotate(45 {sp.sx} {sp.sy})" class="knob carrot-knob" onpointerdown={(e) => startDrag(e, h)} role="presentation" />
          {:else if h.role === 'glead'}
            <circle cx={sp.sx} cy={sp.sy} r={1.3 * hs} class="knob glead-knob" onpointerdown={(e) => startDrag(e, h)} role="presentation" />
          {:else if h.role === 'bmH1' || h.role === 'bmH2'}
            <circle cx={sp.sx} cy={sp.sy} r={4 * hs} class="hit" onpointerdown={(e) => startDrag(e, h)} role="presentation" />
            <circle cx={sp.sx} cy={sp.sy} r={1.1 * hs} class="bm-handle" />
          {:else if h.role === 'bmPad'}
            {@const cr = 1.3 * hs}
            <rect x={sp.sx - cr} y={sp.sy - cr} width={2 * cr} height={2 * cr} transform="rotate(45 {sp.sx} {sp.sy})" class="knob bm-pad" style="fill: {h.color}" onpointerdown={(e) => startDrag(e, h)} role="presentation" />
          {:else}
            <!-- invisible drag hit for a movement tip (target / distance / start) -->
            {#if isSel}
              <circle cx={sp.sx} cy={sp.sy} r={3.4 * hs} class="halo" style="stroke: {h.color}" vector-effect="non-scaling-stroke" />
            {/if}
            <circle
              cx={sp.sx}
              cy={sp.sy}
              r={4 * hs}
              class="hit"
              onpointerdown={(e) => startDrag(e, h)}
              role="presentation"
            />
          {/if}
        {/if}
      {/each}

      <!-- path editing — the Trajectory Generator's editor: one tangent bar through each anchor
           with a dot at each end, numbered anchors, cap/stop rings. Shown while the path, its
           Trajectory, or the call that drives it is selected. -->
      {#if activePath}
        {#each handleBars as hb (hb.i)}
          {@const ap = toScreen(hb.a.x, hb.a.y)}
          {@const sel = sandbox.selectedAnchor === hb.i}
          {@const op = hb.out ? toScreen(hb.out.x, hb.out.y) : ap}
          {@const ip = hb.inn ? toScreen(hb.inn.x, hb.inn.y) : ap}
          <g class="hbar" class:sel>
            <polyline points="{ip.sx},{ip.sy} {ap.sx},{ap.sy} {op.sx},{op.sy}" class="stem" fill="none" vector-effect="non-scaling-stroke" />
            {#if hb.out}
              <g class="handle" role="presentation" onpointerdown={(e) => startPathDrag(e, { name: activePath.pathName, kind: 'handle', i: hb.i, side: 'out' })}>
                <circle cx={op.sx} cy={op.sy} r={4 * hs} class="grab" />
                <circle cx={op.sx} cy={op.sy} r={0.85 * hs} class="dot" />
              </g>
            {/if}
            {#if hb.inn}
              <g class="handle" role="presentation" onpointerdown={(e) => startPathDrag(e, { name: activePath.pathName, kind: 'handle', i: hb.i, side: 'in' })}>
                <circle cx={ip.sx} cy={ip.sy} r={4 * hs} class="grab" />
                <circle cx={ip.sx} cy={ip.sy} r={0.85 * hs} class="dot" />
              </g>
            {/if}
          </g>
        {/each}
        {#each pathAnchorList as a, i (i)}
          {@const sp = toScreen(a.x, a.y)}
          {@const stopHere = i > 0 && pathAnchorList[i - 1]?.segStopEnd}
          <g
            class="anchor"
            class:sel={sandbox.selectedAnchor === i}
            role="presentation"
            onpointerdown={(e) => startPathDrag(e, { name: activePath.pathName, kind: 'anchor', i })}
          >
            <circle cx={sp.sx} cy={sp.sy} r={5 * hs} class="hit" />
            {#if a.segMaxVel !== undefined || stopHere}
              <circle cx={sp.sx} cy={sp.sy} r={2.4 * hs} class="capring" class:stop={stopHere} vector-effect="non-scaling-stroke" />
            {/if}
            <circle cx={sp.sx} cy={sp.sy} r={0.95 * hs} class="core" />
            <text x={sp.sx + 6.5 * hs} y={sp.sy - 5.5 * hs} font-size={3.2 * hs} class="num">{i + 1}</text>
          </g>
        {/each}
      {/if}
      </g>
      </g>
    </svg>
  </div>

  {#if hoverCoord}
    <div class="coord">
      <span class="cx">{hoverCoord.x.toFixed(1)}</span><span class="csep">,</span><span class="cy">{hoverCoord.y.toFixed(1)}</span>
    </div>
  {/if}

  {#if dragInfo}
    <div class="dragchip">
      {#each dragInfo as [k, v]}
        <span class="dk">{k}</span><span class="dv">{v}</span>
      {/each}
    </div>
  {/if}

  {#if activePath}
    <div class="hint">dbl-click curve inserts · drag to shape · ⌫ delete · ⌘Z undo · ←→↑↓ nudge</div>
  {/if}

  <!-- follow cam: track the robot + POV heading lock + zoom, same as Replay -->
  <div class="cam" class:on={follow}>
    <button
      class="cam-toggle"
      class:active={follow}
      onclick={toggleFollow}
      title={follow ? 'Following robot — click for full field' : 'Follow the robot: zoom in and track it'}
    >
      <svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round">
        <circle cx="8" cy="8" r="4.3" />
        <path d="M8 0.8V3.2 M8 12.8v2.4 M0.8 8H3.2 M12.8 8h2.4" />
      </svg>
      <span>Follow</span>
    </button>
    <button
      class="cam-toggle"
      class:active={povLock}
      onclick={togglePov}
      title={povLock ? 'POV locked — the field rotates around the robot' : 'Lock camera to the robot’s heading — robot POV'}
    >
      <svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round">
        <path d="M8 1.5 L10.2 6 L8 5 L5.8 6 Z" fill="currentColor" stroke="none" />
        <path d="M3.2 11.5 A5.6 5.6 0 0 0 12.8 11.5" />
        <path d="M12.8 11.5 l0.3 -1.8 M12.8 11.5 l-1.8 -0.3" />
      </svg>
      <span>POV</span>
    </button>
    <div class="cam-zoom">
      <button class="z" onclick={() => zoomStep(1 / 1.3)} disabled={zoom <= ZOOM_MIN} aria-label="Zoom out">−</button>
      <span class="zlvl">{zoom.toFixed(1)}×</span>
      <button class="z" onclick={() => zoomStep(1.3)} disabled={zoom >= ZOOM_MAX} aria-label="Zoom in">+</button>
    </div>
  </div>
</section>

<style>
  .field {
    flex: 1;
    min-height: 0;
  }

  .canvas {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: 32px 16px 16px;
  }

  /* the field canvas only — a bare `svg` selector would also hit the camera-bar
     icons and stretch them to 100% */
  .field-svg {
    width: 100%;
    height: 100%;
    touch-action: none;
  }
  .field-svg.panning {
    cursor: grabbing;
  }

  image {
    border-radius: 6px;
  }

  .sim-error {
    position: absolute;
    top: 8px;
    right: 12px;
    z-index: 2;
    font-size: 9.5px;
    color: #f0a3a3;
    background: var(--bg-raised);
    border-radius: var(--radius-small);
    box-shadow: var(--ring);
    padding: 4px 9px;
  }

  /* replay Path.svelte look: solid, full-opacity, 1.4 non-scaling stroke */
  .traj {
    cursor: pointer;
  }
  .traj.sel {
    stroke-width: 2.4;
  }

  /* trajectory glow-core spline — same treatment as PursuitField's
     .glow/.core: the blurred underlay carries the light, the core the line.
     The glow's stroke-width is NOT non-scaling — it's meant to read as a
     field-relative blur, exactly like the generator's. */
  .traj-glow {
    opacity: 0.42;
    pointer-events: none;
  }
  .traj-core {
    pointer-events: none;
  }

  .lead-axis {
    stroke: #d9b64a;
    stroke-width: 1;
    stroke-dasharray: 3 3;
    opacity: 0.8;
  }
  .ghost-track {
    stroke: #b0b0c8;
    stroke-width: 1;
    stroke-dasharray: 4 3;
    opacity: 0.55;
  }
  .carrot-track {
    stroke: #d9b64a;
    stroke-width: 1;
    stroke-dasharray: 1.5 2.5;
    opacity: 0.6;
  }

  /* SVG drag-handle glyphs — radii scale ÷zoom (constant screen size), strokes
     stay a fixed pixel width via non-scaling-stroke */
  /* path editing — PursuitField's styles, so the two editors look the same */
  .grid line {
    stroke: rgba(255, 255, 255, 0.07);
    stroke-width: 0.75;
    pointer-events: none;
  }
  .anchor {
    cursor: grab;
  }
  .anchor:active {
    cursor: grabbing;
  }
  .anchor .hit {
    fill: transparent;
  }
  .anchor .core {
    fill: #f4f4f4;
    transition: fill 0.12s ease;
  }
  .anchor:hover .core {
    fill: #fff;
  }
  .anchor.sel .core {
    fill: #fbbf24;
  }
  .anchor .num {
    fill: rgba(255, 255, 255, 0.5);
    font-family: ui-monospace, 'SF Mono', Menlo, monospace;
    font-weight: 700;
    pointer-events: none;
  }
  .anchor.sel .num {
    fill: rgba(251, 191, 36, 0.9);
  }
  .anchor .capring {
    fill: none;
    stroke: #38bdf8;
    stroke-width: 1.3;
  }
  .anchor .capring.stop {
    stroke: #f87171;
    stroke-width: 1.8;
  }
  .hbar .stem {
    stroke: rgba(255, 255, 255, 0.22);
    stroke-width: 1;
    opacity: 0.5;
    pointer-events: none;
    transition: stroke 0.12s ease;
  }
  .hbar .handle {
    cursor: grab;
  }
  .hbar .handle:active {
    cursor: grabbing;
  }
  .hbar .handle .grab {
    fill: transparent;
  }
  .hbar .handle .dot {
    fill: rgba(240, 240, 240, 0.95);
    opacity: 0.5;
    transition: fill 0.12s ease;
  }
  .hbar .handle:hover .dot {
    fill: #fff;
  }
  .hbar.sel .stem {
    stroke: rgba(251, 191, 36, 0.55);
  }
  .hbar.sel .handle .dot {
    fill: #fbbf24;
  }
  .start-ghost {
    opacity: 0.35;
    pointer-events: none;
  }
  .dragchip {
    position: absolute;
    top: 30px;
    left: 50%;
    transform: translateX(-50%);
    display: flex;
    align-items: baseline;
    gap: 4px;
    font-family: ui-monospace, 'SF Mono', Menlo, monospace;
    font-size: 10px;
    color: var(--text-primary);
    background: rgba(0, 0, 0, 0.55);
    padding: 3px 8px;
    border-radius: var(--radius-small);
    pointer-events: none;
    font-variant-numeric: tabular-nums;
    box-shadow: 0 0 0 1px rgba(251, 191, 36, 0.3);
  }
  .dragchip .dk {
    font-size: 8px;
    font-weight: 700;
    letter-spacing: 0.04em;
    color: var(--text-ghost);
    margin-left: 4px;
  }
  .dragchip .dk:first-child {
    margin-left: 0;
  }
  .dragchip .dv {
    color: #fbbf24;
    font-weight: 700;
  }
  .hint {
    position: absolute;
    bottom: 14px;
    left: 12px;
    max-width: calc(100% - 250px);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
    font-size: 9px;
    color: var(--text-ghost);
    pointer-events: none;
  }

  .knob {
    cursor: grab;
    vector-effect: non-scaling-stroke;
    transition: opacity 0.12s ease;
  }
  .knob:active {
    cursor: grabbing;
  }
  /* round heading knob: colored fill (set inline) + white rim */
  .knob.rk {
    stroke: #ffffff;
    stroke-width: 1.2;
  }
  .carrot-knob {
    stroke: rgba(0, 0, 0, 0.5);
    stroke-width: 1;
  }
  .glead-knob {
    fill: #b0b0c8;
    stroke: rgba(0, 0, 0, 0.4);
    stroke-width: 0.8;
  }
  /* ramsete.boomerangTo: handle dots match the path editor's, padding is a small diamond */
  .bm-handle {
    fill: #f4f4f4;
    pointer-events: none;
  }
  .bm-pad {
    stroke: rgba(0, 0, 0, 0.45);
    stroke-width: 0.8;
  }
  /* draggable movement TIP: invisible hit target + on-demand marker */
  .hit {
    fill: transparent;
    cursor: grab;
  }
  .hit:active {
    cursor: grabbing;
  }
        /* selection halo ring around a target */
  .halo {
    fill: none;
    opacity: 0.5;
    stroke-width: 1.4;
    pointer-events: none;
  }
  /* connector stem from a pivot to its heading / lead handle */
  .stem {
    opacity: 0.4;
    stroke-width: 1.1;
    pointer-events: none;
  }
  .stem.sel {
    opacity: 0.7;
  }


  /* live cursor coordinate readout (top-right of the field) */
  .coord {
    position: absolute;
    top: 8px;
    right: 12px;
    z-index: 3;
    display: flex;
    align-items: baseline;
    gap: 1px;
    background: var(--bg-raised);
    border-radius: var(--radius-small);
    box-shadow: var(--ring);
    padding: 3px 8px;
    font-family: ui-monospace, 'SF Mono', Menlo, monospace;
    font-size: 10px;
    font-weight: 600;
    font-variant-numeric: tabular-nums;
    pointer-events: none;
  }
  .coord .cx {
    color: #9cdcfe;
  }
  .coord .cy {
    color: #b5cea8;
  }
  .coord .csep {
    color: var(--text-ghost);
    margin-right: 3px;
  }

  .cam {
    position: absolute;
    bottom: 10px;
    right: 12px;
    z-index: 3;
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 4px 5px;
    border-radius: 10px;
    background: rgba(18, 18, 18, 0.78);
    box-shadow: inset 0 0 0 1px rgba(255, 255, 255, 0.06), 0 2px 10px rgba(0, 0, 0, 0.4);
  }
  .cam-toggle {
    display: flex;
    align-items: center;
    gap: 5px;
    background: var(--bg-raised);
    border: none;
    border-radius: var(--radius-small);
    box-shadow: var(--ring);
    padding: 4px 9px;
    color: var(--text-dim);
    font-family: inherit;
    font-size: 10px;
    font-weight: 600;
    cursor: pointer;
    transition: color 0.15s ease, background 0.15s ease;
  }
  .cam-toggle svg {
    width: 12px;
    height: 12px;
  }
  .cam-toggle:hover {
    color: var(--text-primary);
  }
  .cam-toggle.active {
    background: rgba(255, 255, 255, 0.12);
    color: var(--text-emphasis);
    box-shadow: inset 0 0 0 1px rgba(255, 255, 255, 0.18);
  }
  .cam-zoom {
    display: flex;
    align-items: center;
    gap: 4px;
    background: var(--bg-raised);
    border-radius: var(--radius-small);
    box-shadow: var(--ring);
    padding: 2px 4px;
  }
  .z {
    background: none;
    border: none;
    color: var(--text-secondary);
    font-family: inherit;
    font-size: 14px;
    line-height: 1;
    width: 18px;
    height: 18px;
    cursor: pointer;
    border-radius: 4px;
    transition: color 0.15s ease, background 0.15s ease;
  }
  .z:hover:not(:disabled) {
    color: var(--text-primary);
    background: rgba(255, 255, 255, 0.08);
  }
  .z:disabled {
    opacity: 0.35;
    cursor: default;
  }
  .zlvl {
    font-family: ui-monospace, 'SF Mono', Menlo, monospace;
    font-size: 10px;
    font-weight: 600;
    font-variant-numeric: tabular-nums;
    color: var(--text-secondary);
    min-width: 30px;
    text-align: center;
    padding: 0;
  }
  .zlvl:hover {
    color: var(--text-primary);
  }
</style>
