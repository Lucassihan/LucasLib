<script lang="ts">
  // Left column replacement for SandboxParams while the caret sits on a path, the Trajectory
  // baked from it, or the ramsete.trajectory call that drives it (see +page.svelte). It is the
  // Trajectory Generator's own left column (PursuitParams.svelte) — snap toolbar, Path, Transform,
  // the per-anchor editor — running the generator's edits on the path in the route text through
  // the store's path helpers, which rewrite sandbox.code.
  import {
    sandbox,
    getRoute,
    activePathDecl,
    pathAnchors,
    pathAddAnchor,
    pathInsertMidpoint,
    pathDeleteAnchor,
    pathEditAnchor,
    pathSetSegmentCap,
    pathSetSegmentStop,
    pathMirror,
    pathReverse,
    pathStartAtRobot,
    pathStartInfo,
    trajPathName,
    createSplineFor
  } from '$lib/stores/sandbox.svelte';
  import { viewOpts } from '$lib/stores/pursuit.svelte';
  import { pathSegments, type MirrorAxis } from '$lib/trajectory/anchors';
  import { bezierLength } from '$lib/sandbox/ramsete';
  import SliderRow from './SliderRow.svelte';
  import CoordField from '../pursuit/CoordField.svelte';

  const route = $derived(getRoute());
  const selIdx = $derived(sandbox.selected);
  const selStmt = $derived(selIdx !== null ? (route.parsed.stmts[selIdx] ?? null) : null);
  const decl = $derived(activePathDecl());
  const name = $derived(decl?.name ?? '');
  const anchors = $derived(decl ? pathAnchors(decl) : []);
  const sel = $derived(sandbox.selectedAnchor !== null ? (anchors[sandbox.selectedAnchor] ?? null) : null);
  const totalLength = $derived(pathSegments(anchors).reduce((sum, s) => sum + bezierLength(s), 0));

  // The statement names a path that isn't declared yet — Create spline seeds it.
  const createName = $derived.by(() => {
    if (decl || !selStmt) return null;
    if (selStmt.kind === 'call' && selStmt.fn === 'ramsete.trajectory' && selStmt.args[0]?.kind === 'ident') {
      const a0 = selStmt.args[0];
      if (!route.parsed.trajs[a0.name]) return a0.name;
    }
    return trajPathName(route.parsed, selStmt);
  });

  // POINTS: the baked schedule's row count, from the ramsete.trajectory that drives this path.
  const pointCount = $derived.by(() => {
    if (!decl) return 0;
    for (const seg of route.sim.segments) {
      if (seg.fn === 'ramsete.trajectory' && seg.traj?.pathName === decl.name) return seg.traj.rows.length;
    }
    return 0;
  });

  // How far the first anchor sits from the robot when this path starts.
  const start = $derived(decl ? pathStartInfo(decl.name) : null);
  const startGap = $derived(start && anchors[0] ? Math.hypot(anchors[0].x - start.pose.x, anchors[0].y - start.pose.y) : 0);

  const MIRRORS: { axis: MirrorAxis; label: string; title: string }[] = [
    { axis: 'vertical', label: '↔', title: 'Mirror left ↔ right (across x = 0)' },
    { axis: 'horizontal', label: '↕', title: 'Mirror up ↕ down (across y = 0)' },
    { axis: 'diag', label: '⤢', title: 'Reflect across the y = x diagonal' },
    { axis: 'antidiag', label: '⤡', title: 'Reflect across the y = −x diagonal' },
    { axis: 'rotate', label: '180°', title: 'Rotate 180° about the field centre' }
  ];

  const SNAPS = [
    { v: 0, l: 'Off' },
    { v: 24, l: '24″' },
    { v: 12, l: '12″' },
    { v: 6, l: '6″' }
  ];
  const ANGLE_SNAPS = [
    { v: 0, l: 'Off' },
    { v: 15, l: '15°' },
    { v: 45, l: '45°' },
    { v: 90, l: '90°' }
  ];

  const fmt = (v: number, d = 1) => {
    let s = v.toFixed(d);
    if (s.includes('.')) s = s.replace(/0+$/, '').replace(/\.$/, '');
    return s || '0';
  };
</script>

<div class="col">
  {#if decl}
    <div class="toolbar">
      <div class="snap" role="group" aria-label="Grid snap">
        <span class="snlbl">Snap</span>
        {#each SNAPS as s}
          <button class="sn" class:on={viewOpts.snap === s.v} onclick={() => (viewOpts.snap = s.v)}>{s.l}</button>
        {/each}
      </div>
      <div class="snap" role="group" aria-label="Handle angle snap">
        <span class="snlbl">Angle</span>
        {#each ANGLE_SNAPS as s}
          <button class="sn" class:on={viewOpts.angleSnap === s.v} onclick={() => (viewOpts.angleSnap = s.v)}>{s.l}</button>
        {/each}
      </div>
    </div>

    <section class="panel group">
      <div class="gtitle">Path <span class="gsub">{name} · cubic bezier spline</span></div>
      <div class="specgrid">
        <div class="spec">
          <span class="slbl">Points</span>
          <div class="sval-row"><span class="sval">{pointCount}</span></div>
        </div>
        <div class="spec">
          <span class="slbl">Length</span>
          <div class="sval-row"><span class="sval">{fmt(totalLength)}</span><span class="sunit">in</span></div>
        </div>
        <div class="spec">
          <span class="slbl">Anchors</span>
          <div class="sval-row"><span class="sval">{anchors.length}</span></div>
        </div>
      </div>
      <div class="btnrow">
        <button class="act" onclick={() => pathAddAnchor(name)}>+ Add anchor</button>
        <button class="act" onclick={() => pathInsertMidpoint(name)}>Insert midpoint</button>
      </div>
      {#if start && startGap > 0.1}
        <button class="act" onclick={() => pathStartAtRobot(name)} title="Move anchor 1 onto the robot, pointing the way it drives">
          Start at robot · {fmt(startGap)}″ off
        </button>
      {/if}
      <div class="note">Drag anchors + their gold tangent handles to shape the spline. Double-click the curve to insert an anchor, double-click empty field to extend.</div>
    </section>

    <section class="panel group">
      <div class="gtitle">Transform <span class="gsub">mirror · reverse</span></div>
      <div class="mirrorrow">
        {#each MIRRORS as m (m.axis)}
          <button class="mir" title={m.title} onclick={() => pathMirror(name, m.axis)}>{m.label}</button>
        {/each}
      </div>
      <button class="act" onclick={() => pathReverse(name)}>⇄ Reverse direction</button>
    </section>

    {#if sel && sandbox.selectedAnchor !== null}
      {@const i = sandbox.selectedAnchor}
      <section class="panel group">
        <div class="gtitle">Anchor {i + 1} <span class="gsub">{i === 0 ? 'start pose' : i === anchors.length - 1 ? 'end pose' : 'via'}</span></div>
        <div class="coordgrid">
          <CoordField label="X" value={sel.x} unit="in" onchange={(v) => pathEditAnchor(name, i, { x: v })} />
          <CoordField label="Y" value={sel.y} unit="in" onchange={(v) => pathEditAnchor(name, i, { y: v })} />
          <CoordField label={i === 0 ? 'Hdg' : 'Dir'} value={sel.ang} unit="°" decimals={0} onchange={(v) => pathEditAnchor(name, i, { ang: v })} />
        </div>
        {#if i > 0}
          <SliderRow label="Handle in" value={sel.in} min={3} max={60} step={1} unit="in" onchange={(v) => pathEditAnchor(name, i, { in: v })} />
        {/if}
        {#if i < anchors.length - 1}
          <SliderRow label="Handle out" value={sel.out} min={3} max={60} step={1} unit="in" onchange={(v) => pathEditAnchor(name, i, { out: v })} />
        {/if}
        {#if i < anchors.length - 1}
          <button
            class="act"
            class:tgl-on={sel.segMaxVel !== undefined}
            onclick={() => pathSetSegmentCap(name, i, sel.segMaxVel === undefined ? Math.round(sandbox.knobs.rsMaxVel / 2) : null)}
            title="Cap BezierSegment.maxVel for the segment leaving this anchor"
          >
            {sel.segMaxVel === undefined ? `Cap segment ${i + 1}` : `Segment ${i + 1} ≤ ${sel.segMaxVel} in/s`}
          </button>
          {#if sel.segMaxVel !== undefined}
            <SliderRow label=".maxVel" value={sel.segMaxVel} min={0} max={Math.round(sandbox.knobs.rsMaxVel)} step={1} unit="in/s" onchange={(v) => pathSetSegmentCap(name, i, v)} />
          {/if}
          <button
            class="act"
            class:tgl-on={!!sel.segStopEnd}
            onclick={() => pathSetSegmentStop(name, i, !sel.segStopEnd)}
            title="BezierSegment.stopEnd — force a full stop where this segment ends"
          >
            {sel.segStopEnd ? '⏹ Stops at segment end' : 'Stop at segment end'}
          </button>
          <div class="note">
            A cap covers the whole segment. To slow only part of a curve, insert an anchor at each end of the
            stretch — the split reproduces the curve exactly and a joint costs no speed — then cap the middle piece.
          </div>
        {/if}
        <button class="act danger" disabled={anchors.length <= 2} onclick={() => pathDeleteAnchor(name, i)}>Delete anchor</button>
      </section>
    {/if}
  {:else if createName && selIdx !== null}
    <section class="panel group">
      <div class="gtitle">Path <span class="gsub">cubic bezier spline</span></div>
      <div class="note">
        <span class="mono2">{createName}</span> isn't declared yet. Create spline starts it on the robot, pointing the way it drives, with one anchor
        24″ ahead — then double-click the field to add anchors, exactly as in the Trajectory Generator.
      </div>
      <button class="act create" onclick={() => createSplineFor(selIdx)}>+ Create spline</button>
    </section>
  {:else}
    <section class="panel group">
      <div class="gtitle">Path <span class="gsub">cubic bezier spline</span></div>
      <div class="note">Name the path in <span class="mono2">createTrajectory(path)</span> (or declare it above) to edit a spline here.</div>
    </section>
  {/if}
</div>

<style>
  .col {
    display: flex;
    flex-direction: column;
    gap: var(--gap);
    min-height: 0;
    overflow-y: auto;
  }
  .group {
    padding: 12px 14px;
    display: flex;
    flex-direction: column;
    gap: 8px;
    flex-shrink: 0;
  }
  .gtitle {
    font-size: 11px;
    font-weight: 700;
    color: var(--text-primary);
    display: flex;
    align-items: baseline;
    gap: 6px;
    flex-wrap: wrap;
  }
  .gsub {
    font-size: 8.5px;
    font-weight: 400;
    color: var(--text-ghost);
  }
  .note {
    font-size: 8.5px;
    color: var(--text-ghost);
    line-height: 1.45;
    margin: -2px 0 2px;
  }
  .mono2 {
    font-family: ui-monospace, 'SF Mono', Menlo, monospace;
    font-size: 8px;
    font-weight: 400;
    color: var(--text-ghost);
  }

  /* selected-anchor widget: X/Y/Dir tiles, same grid PursuitParams uses */
  .coordgrid {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(62px, 1fr));
    gap: 8px;
    margin-bottom: 2px;
  }
  /* Limit speed here toggled-on state — cyan (this panel's
     own accent, see .act.create below) instead of PursuitParams's amber, so
     the sandbox's path-editing controls read as one family. */
  .act.tgl-on {
    color: #06b6d4;
    background: rgba(6, 182, 212, 0.12);
  }

  /* POINTS / LENGTH / ANCHORS — same tile treatment as SandboxParams's
     drivetrain spec cards, read-only here (a span, not an input) */
  .specgrid {
    display: grid;
    grid-template-columns: 1fr 1fr 1fr;
    gap: 8px;
  }
  .spec {
    display: flex;
    flex-direction: column;
    gap: 6px;
    background: var(--bg-base);
    border-radius: var(--radius-small);
    box-shadow: var(--ring);
    padding: 8px 10px 9px;
    min-width: 0;
  }
  .slbl {
    font-size: 8.5px;
    font-weight: 700;
    letter-spacing: 0.05em;
    text-transform: uppercase;
    color: var(--text-ghost);
  }
  .sval-row {
    display: flex;
    align-items: baseline;
    gap: 4px;
  }
  .sval {
    font-family: ui-monospace, 'SF Mono', Menlo, monospace;
    font-size: 17px;
    font-weight: 700;
    color: var(--text-primary);
    font-variant-numeric: tabular-nums;
  }
  .sunit {
    font-size: 9px;
    color: var(--text-ghost);
    flex-shrink: 0;
  }

  /* action buttons + mirror row — the Trajectory Generator's own shapes
     (PursuitParams.svelte), accented cyan to match trajectory's
     movement color instead of the generator's amber */
  .btnrow {
    display: flex;
    gap: 6px;
  }
  .btnrow .act {
    flex: 1;
  }
  .act {
    flex-shrink: 0;
    padding: 7px 10px;
    font-family: inherit;
    font-size: 10px;
    font-weight: 600;
    color: var(--text-secondary);
    background: var(--bg-surface);
    border: none;
    box-shadow: var(--ring);
    border-radius: var(--radius-small);
    cursor: pointer;
    transition: color 0.15s ease, background 0.15s ease;
  }
  .act:hover:not(:disabled) {
    color: var(--text-primary);
    background: var(--bg-raised);
  }
  .act:disabled {
    opacity: 0.4;
    cursor: default;
  }
  .act.danger:hover:not(:disabled) {
    color: #f87171;
  }
  .act.create {
    color: #06b6d4;
    box-shadow:
      var(--ring),
      inset 0 0 0 1px rgba(6, 182, 212, 0.4);
  }
  .act.create:hover {
    background: rgba(6, 182, 212, 0.12);
  }

  .mirrorrow {
    display: flex;
    gap: 6px;
  }
  .mir {
    flex: 1;
    padding: 7px 0;
    border: none;
    border-radius: var(--radius-small);
    background: var(--bg-base);
    box-shadow: var(--ring);
    color: var(--text-secondary);
    font-family: inherit;
    font-size: 12px;
    font-weight: 700;
    cursor: pointer;
    transition: color 0.12s ease, background 0.12s ease;
  }
  .mir:hover {
    color: #06b6d4;
    background: var(--bg-raised);
  }

  /* snap toolbar — PursuitParams.svelte's */
  .toolbar {
    display: flex;
    align-items: center;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: 8px;
    flex-shrink: 0;
  }
  .snap {
    display: flex;
    align-items: center;
    gap: 3px;
  }
  .snlbl {
    font-size: 8.5px;
    font-weight: 700;
    letter-spacing: 0.05em;
    text-transform: uppercase;
    color: var(--text-ghost);
    margin-right: 2px;
  }
  .sn {
    padding: 4px 7px;
    border: none;
    border-radius: var(--radius-small);
    background: var(--bg-surface);
    box-shadow: var(--ring);
    color: var(--text-muted);
    font-family: inherit;
    font-size: 9px;
    font-weight: 600;
    cursor: pointer;
    transition: color 0.12s ease, background 0.12s ease;
  }
  .sn:hover {
    color: var(--text-primary);
  }
  .sn.on {
    color: var(--bg-base);
    background: #fbbf24;
  }
</style>
