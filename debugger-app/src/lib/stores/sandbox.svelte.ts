// Sandbox mode state — route code text (the single source of truth), sim
// knobs (left panel), per-movement effort overrides, saved autos, selection +
// playback. Parse + simulation are memoized here so every component reads the
// same computed route.
//
// Feature 1 (editor tabs): the workspace is a list of independent buffers
// (sandbox.tabs), each with its own code/knobs/efforts, its own dirty
// signature, and its own undo/redo history (Feature 3). Only ONE tab is
// "live" at a time — the active tab's fields are mirrored out to
// sandbox.code/knobs/efforts, because that's what the rest of the app (the
// field, the params panel, getRoute()) reads and writes directly. Switching
// tabs stashes the outgoing buffer back into its own TabState, then hydrates
// the live fields from the incoming one (stashActiveTab/hydrateActiveTab).
// sandbox.openAuton and sandbox.dirty are kept in sync with the ACTIVE tab by
// a couple of small reactive effects rather than becoming real getters, so
// every existing call site that reads sandbox.openAuton/sandbox.dirty keeps
// working unchanged.

import {
  parseRoute,
  migrateCode,
  rewriteNumber,
  setStructField,
  fmtNum,
  type ParseResult,
  type StructInit,
  type PointLit,
  type PathDeclStmt,
  type CallStmt
} from '$lib/sandbox/parse';
import { simulate, DEFAULT_KNOBS, type SimKnobs, type SimResult, type Pose, type EffortOverrides } from '$lib/sandbox/sim';
import type { BezierSegment } from '$lib/sandbox/ramsete';
import {
  anchorsFromSegments,
  pathSegments,
  appendAnchor,
  nextAnchorPoint,
  insertAnchor,
  midpointSegment,
  deleteAnchor,
  editAnchor,
  nudgeAnchor,
  setSegmentCap,
  setSegmentStop,
  mirrorAnchors,
  reverseAnchors,
  dir,
  norm,
  round,
  type Anchor,
  type MirrorAxis
} from '$lib/trajectory/anchors';
import { settings, holesToInches } from '$lib/stores/settings.svelte';
import { normalizeBackdropId, type FieldBackdrop } from '$lib/field/backdrops';

const STORAGE_KEY = 'lucaslib-debugger.sandbox';

// Bezier paths (std::vector<BezierSegment>) live entirely in the route text —
// unlike the retired [TRAJECTORY] marker, there is no side-channel spline data
// for the store to keep. A control-point drag rewrites the PointLit literals
// in place via editPoint(), the same way any other numeric field does.

const DEFAULT_CODE = `// Sandbox route — real LucasLib calls, paste-ready for auton.cpp.
// Targets, headings and leads are draggable on the field; the text
// rewrites itself. Sim-only behavior lives in the left panel.
// NOTE: backward defaults to false — set 'backward = true;' to drive reversed.
// driveForward()/driveBackward() ignore it entirely — distance is always a
// positive magnitude, and which function you call is the only direction.

chassis.setPos(0, -62.5, 0);

driveForward(24, {.settleWithin = 1});
face(90);
moveTo(48, -24, {.t = 3000});

BoomParams goal {.x = 24, .y = 24, .heading = 315, .lead = 0.5, .gLead = 0.3};
facePoint(goal);
boomerangTo(goal, {.settleWithin = 2});

driveBackward(12);

// ramsete.trajectory follows a baked spline with the RAMSETE law instead of a
// point-to-point PID — the better tool for a long, curved run where chasing a
// single target would fight the path's own geometry. createTrajectory bakes it;
// its own backward argument, not the global, sets the direction. The second
// segment's .a repeats the first segment's .d so the two stay joined (the
// parser rejects a gap over 0.05"). .maxVel caps just its own segment, so
// splitting a curve is how you slow one stretch of it without touching the rest.
std::vector<BezierSegment> path = {
  {.a = {32, 16}, .b = {40, 30}, .c = {30, 48}, .d = {12, 54}},
  {.a = {12, 54}, .b = {-4, 60}, .c = {-20, 60}, .d = {-30, 54}, .maxVel = 24}
};
ramsete.trajectory(createTrajectory(path));

// ramsete.boomerangTo builds one curve from wherever the robot is to a pose and
// follows it the same way: target, arrival heading, the two handle lengths, and
// padding — the last inches driven dead straight.
ramsete.boomerangTo(-48, 24, 180, 18, 18, 6);
`;

/** A saved auton = one .txt file in the "sandbox autons" folder. */
export interface SavedAuton {
  name: string; // = file name (without .txt)
  savedAt: number; // file mtime, ms epoch
  content: string; // full file text (params header + code)
}

/**
 * One editor tab (Feature 1) — its own buffer, its own "matches disk"
 * signature, its own undo/redo. Lucas flips between saved versions of one
 * route (sawp v1 … v4), so tabs must hold genuinely independent state, not
 * one shared buffer that just relabels itself; every field below is either
 * copied out of/into sandbox.code/knobs/efforts on switch (stashActiveTab /
 * hydrateActiveTab) or, for cleanSig/undo/redo, lives ONLY on the tab and
 * never gets mirrored anywhere.
 */
export interface TabState {
  id: string; // stable {#each} key, see makeId()
  name: string | null; // the saved file this tab is open as; null = untitled
  code: string;
  knobs: SimKnobs;
  efforts: EffortOverrides;
  /** the field backdrop THIS auton runs on. Deliberately per-tab and NOT
   *  settings.fieldBackdrop: a route is written against one game's field, so
   *  the backdrop belongs to the route the same way its knobs do. Settings'
   *  own picker still drives Replay and the Trajectory Generator; the sandbox
   *  simply doesn't read it. */
  field: FieldBackdrop;
  cleanSig: string; // this tab's own "matches disk" signature, see tabSignature()
  undo: string[]; // this tab's own undo stack (Feature 3) — snapshots of `code`
  redo: string[];
}

interface PersistedTab {
  name: string | null;
  code: string;
  knobs: Record<string, number | boolean>;
  efforts: EffortOverrides;
  /** absent in blobs written before the per-auton field existed — those tabs
   *  inherit settings.fieldBackdrop on load, so what the sandbox was already
   *  showing is what it keeps showing. */
  field?: FieldBackdrop;
  /** the tab's own cleanSig at its last save/load — persisted VERBATIM
   *  (never recomputed from `code`) so a reload can tell a tab that still
   *  has unsaved changes from one that matches disk. Recomputing it from the
   *  persisted code instead would silently launder every tab clean on every
   *  reload, which defeats the whole point of the unsaved dot. */
  cleanSig: string;
}

interface Persisted {
  tabs: PersistedTab[];
  activeTab: number;
  /** bumped when a knob's MEANING changes, so stale values get re-defaulted —
   *  shared across every tab, since they were all written by the same app
   *  version's understanding of what each knob means. */
  knobsVersion?: number;
}

// 2 = the lib's CROSS rewrite: crossR is gone and crossD flipped from "exit within
//     this distance of the ⊥ line" to "which side of it", where 0 is ARMED (line on
//     the target) and negative is off. A stored crossD of 0 meant OFF under v1, so
//     carrying it over would silently arm cross on every move.
// 3 = turns gained setR/setD settle, and extA changed from "the settle activation
//     zone" to a separate UNGATED exit. A stored extA of 10 would now hard-exit
//     every turn 10° short without waiting for it to stop.
// 4: exit conditions became t / v / d / settleWithin with a speed-based settle.
//    (The field was called settleGate for a few days; the lib renamed it to
//    settleWithin, and the knob keys renamed with it — stale ecLatGate /
//    ecTurnGate entries simply no longer match a key and fall back to default.)
// 5: ecLatV / ecTurnV's own DEFAULTS changed (exitConditions.h: lateral 10 -> 2
//    in/s, turn 10 -> 0.35 rad/s) — the old values were far too fast to ever
//    gate a real settle (turn especially: 10 rad/s = 573 deg/s, unreachable). A
//    stale persisted 10 would silently keep the broken early-exit behavior.
// 6: robotWeight changed unit — pounds (2-10) to kilograms (1-20). A stale
//    pounds value clamped into the new range would silently be reinterpreted
//    as that many kilograms (e.g. a stored 6 lb becoming 6 kg), so it resets
//    to the default alongside the EC knobs below instead of just clamping.
// 7: laterals gained the no-overshoot brake envelope that turns already had
//    (lateralPowMag in sim.ts), which changes what driveKp DOES: it can no
//    longer overshoot, so it only sets how hard the robot pushes under the
//    curve. A gain tuned for the old P-only law (0.45) leaves the movement
//    crawling in, so it resets to the new 2 V/in default.
const KNOBS_VERSION = 7;

/**
 * Reset the knobs whose MEANING changed with a version bump — a stale value is
 * worse than no value once the number means something different. Shared by
 * load() (localStorage) and parseRouteFile() (a saved auton file), because
 * both restore knobs written under an older version.
 */
function migrateKnobs(knobs: SimKnobs) {
  knobs.robotWeight = DEFAULT_KNOBS.robotWeight;
  knobs.driveKp = DEFAULT_KNOBS.driveKp;
  knobs.ecLatT = DEFAULT_KNOBS.ecLatT;
  knobs.ecLatV = DEFAULT_KNOBS.ecLatV;
  knobs.ecLatD = DEFAULT_KNOBS.ecLatD;
  knobs.ecLatWithin = DEFAULT_KNOBS.ecLatWithin;
  knobs.ecTurnT = DEFAULT_KNOBS.ecTurnT;
  knobs.ecTurnV = DEFAULT_KNOBS.ecTurnV;
  knobs.ecTurnD = DEFAULT_KNOBS.ecTurnD;
  knobs.ecTurnWithin = DEFAULT_KNOBS.ecTurnWithin;
}

/** Pull same-version values that are corrupt or hand-edited back into range. */
function clampKnobs(knobs: SimKnobs) {
  knobs.robotWeight = Math.min(20, Math.max(1, knobs.robotWeight));
}

// --- tabs (Feature 1) -----------------------------------------------------------

function makeId(): string {
  return `${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 8)}`;
}

/**
 * A tab's "does this match what was last saved/loaded" fingerprint — the
 * per-tab replacement for the old module-level routeSignature/cleanSignature
 * pair (see sandbox.dirty's own doc below for why dirty tracking is its own
 * effect). trackwidth stays excluded for the same reason it always was: it's
 * a derived pass-through of the global robot width (overwritten every render
 * regardless of which tab is open), not something any one document owns —
 * closing over it here would mark every tab dirty the moment Settings'
 * robot width changes.
 */
function tabSignature(code: string, knobs: SimKnobs, efforts: EffortOverrides, field: FieldBackdrop): string {
  const { trackwidth, ...restKnobs } = knobs;
  void trackwidth;
  // `field` is in here because serializeRoute writes it into the file header —
  // anything that round-trips to disk has to be able to make a tab dirty, or
  // switching an auton's field would leave the .txt silently stale.
  return code + '␟' + JSON.stringify(restKnobs) + '␟' + JSON.stringify(efforts) + '␟' + field;
}

/** A brand-new untitled tab, starter code + default knobs — clean the moment
 *  it's created, empty undo/redo (nothing to undo into yet). Takes the field
 *  from whoever is opening it (normally the tab you were just on), since a
 *  new auton for the same game wants the same backdrop far more often than it
 *  wants an empty one. */
function makeTab(field: FieldBackdrop): TabState {
  const code = DEFAULT_CODE;
  const knobs: SimKnobs = { ...DEFAULT_KNOBS };
  const efforts: EffortOverrides = {};
  return {
    id: makeId(),
    name: null,
    code,
    knobs,
    efforts,
    field,
    cleanSig: tabSignature(code, knobs, efforts, field),
    undo: [],
    redo: []
  };
}

function load(): { tabs: TabState[]; activeTab: number } {
  if (typeof localStorage !== 'undefined') {
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      if (raw) {
        const p = JSON.parse(raw) as Partial<Persisted>;
        if (Array.isArray(p.tabs) && p.tabs.length) {
          const tabs = p.tabs.map((pt): TabState => {
            const knobs: SimKnobs = { ...DEFAULT_KNOBS };
            const rawKnobs = pt?.knobs as Record<string, number | boolean> | undefined;
            for (const k of Object.keys(DEFAULT_KNOBS) as (keyof SimKnobs)[]) {
              const v = rawKnobs?.[k];
              // knobs are numbers or booleans (omniWheels) — type-match the default
              if (typeof v === typeof DEFAULT_KNOBS[k]) (knobs as unknown as Record<string, number | boolean>)[k] = v!;
            }
            if (p.knobsVersion !== KNOBS_VERSION) migrateKnobs(knobs);
            clampKnobs(knobs);
            const code = typeof pt?.code === 'string' && pt.code.trim() ? migrateCode(pt.code) : DEFAULT_CODE;
            const efforts = pt?.efforts ?? {};
            // No field key = written before this was per-auton, so inherit the
            // global one the sandbox used to read (see PersistedTab.field).
            const field = pt?.field ? normalizeBackdropId(pt.field) : settings.fieldBackdrop;
            return {
              id: makeId(),
              name: typeof pt?.name === 'string' ? pt.name : null,
              code,
              knobs,
              efforts,
              field,
              // Restore the tab's own checkpoint verbatim so a tab with
              // unsaved changes reloads still showing its dot (see
              // PersistedTab.cleanSig's own doc) — a blob written before this
              // field existed has none, and the safe fallback there is to
              // treat it as clean rather than fabricate a mismatch.
              cleanSig: typeof pt?.cleanSig === 'string' ? pt.cleanSig : tabSignature(code, knobs, efforts, field),
              undo: [],
              redo: []
            };
          });
          const activeTab = typeof p.activeTab === 'number' ? Math.min(Math.max(0, p.activeTab), tabs.length - 1) : 0;
          return { tabs, activeTab };
        }
      }
    } catch {
      // corrupt — reset
    }
  }
  return { tabs: [makeTab(settings.fieldBackdrop)], activeTab: 0 };
}

const initial = load();

export const sandbox = $state<{
  tabs: TabState[];
  activeTab: number;
  code: string;
  knobs: SimKnobs;
  efforts: EffortOverrides;
  /** the ACTIVE tab's field backdrop, mirrored out of tabs[activeTab].field
   *  exactly like code/knobs/efforts. SandboxField reads this instead of
   *  settings.fieldBackdrop; write to it to change the open auton's field. */
  field: FieldBackdrop;
  saved: SavedAuton[];
  /** selected statement index (into parse result stmts), or null */
  selected: number | null;
  /** the selected anchor of the active path — the generator's own `pursuit.selected`. Drives the
   *  anchor widget, Insert midpoint, ⌫ and the arrow-key nudge. Cleared whenever `selected`
   *  changes, which is also when the path panel closes. */
  selectedAnchor: number | null;
  /** set by an edit made from outside the editor: text at or after `at` moved by `delta` chars.
   *  SandboxCode moves its caret with it, so the caret stays on the statement it was on. */
  caretShift: { at: number; delta: number } | null;
  /** the ACTIVE tab's file name, or null for untitled (Feature 1) — kept in
   *  sync with tabs[activeTab].name by a reactive effect below rather than
   *  becoming a real getter, so every existing call site that reads
   *  sandbox.openAuton keeps working unchanged. */
  openAuton: string | null;
  /** true once the ACTIVE tab's code/knobs/efforts have changed since its
   *  last load or save. Drives the header's unsaved dot and Save's disabled
   *  state; every OTHER tab's own dot comes from isTabDirty() instead. */
  dirty: boolean;
  time: number; // playhead ms over the simulated route
  playing: boolean;
}>({
  tabs: initial.tabs,
  activeTab: initial.activeTab,
  code: initial.tabs[initial.activeTab].code,
  knobs: { ...initial.tabs[initial.activeTab].knobs },
  efforts: { ...initial.tabs[initial.activeTab].efforts },
  field: initial.tabs[initial.activeTab].field,
  saved: [], // populated from the "sandbox autons" folder via refreshSavedAutons()
  selected: null,
  selectedAnchor: null,
  caretShift: null,
  openAuton: initial.tabs[initial.activeTab].name,
  dirty: false,
  time: 0,
  playing: false
});

// selectedAnchor only means something for the path being edited — a stale index from a different
// path is worse than none. Keyed by the PATH, not the statement, so moving between a path's
// declaration and the call that drives it keeps the anchor.
let lastSelectionKey: string | null = null;
$effect.root(() => {
  $effect(() => {
    const idx = sandbox.selected;
    const key = idx === null ? null : (pathDeclFor(getRoute().parsed, idx)?.name ?? `stmt:${idx}`);
    if (key !== lastSelectionKey) {
      lastSelectionKey = key;
      sandbox.selectedAnchor = null;
    }
  });
});

/** Replace the route text from outside the editor; everything at or after `at` (an offset in the
 *  OLD text) moves by the length difference, which the code panel applies to its caret. */
function setCode(next: string, at: number): void {
  const delta = next.length - sandbox.code.length;
  sandbox.code = next;
  if (!delta) return;
  const prev = sandbox.caretShift;
  sandbox.caretShift = prev ? { at: Math.min(prev.at, at), delta: prev.delta + delta } : { at, delta };
}

// Trackwidth is NOT a knob: it tracks the robot-settings width minus 3 in
// (wheel centers sit inboard of the chassis edge).
$effect.root(() => {
  $effect(() => {
    sandbox.knobs.trackwidth = Math.max(6, holesToInches(settings.robotWidthHoles) - 3);
  });
  // Persist the whole workspace (Feature 1): every tab's own buffer, plus
  // which one is focused. Saved autons live as files in the folder, not in
  // localStorage — this is just enough for a reload to restore the tab strip
  // as it was.
  //
  // This effect only READS $state (sandbox.tabs, sandbox.activeTab, and —
  // for the active slot specifically — the live-mirrored sandbox.code/knobs/
  // efforts) and writes to localStorage, never back into sandbox.tabs. An
  // earlier version of this effect also wrote tabs[activeTab] through from
  // the live buffer so OTHER code could read it continuously; nothing
  // actually needs that (isTabDirty reads sandbox.dirty for the active tab,
  // not tabs[activeTab].code — see its own doc), and a reactive effect that
  // both reads and writes state derived from the same source risks exactly
  // the "is this effect updating something it depends on" loop Svelte's
  // dev-mode diagnostics flag. stashActiveTab() below still does the
  // equivalent write explicitly, but only at the one moment it's actually
  // needed: right before switching away from a tab.
  $effect(() => {
    if (typeof localStorage === 'undefined') return;
    const activeTab = sandbox.activeTab;
    const data: Persisted = {
      tabs: sandbox.tabs.map((t, i) =>
        i === activeTab
          ? {
              name: t.name,
              code: sandbox.code,
              knobs: { ...sandbox.knobs },
              efforts: { ...sandbox.efforts },
              field: sandbox.field,
              cleanSig: t.cleanSig
            }
          : { name: t.name, code: t.code, knobs: { ...t.knobs }, efforts: { ...t.efforts }, field: t.field, cleanSig: t.cleanSig }
      ),
      activeTab,
      knobsVersion: KNOBS_VERSION
    };
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(data));
    } catch {
      // quota — ignore
    }
  });
});

// --- dirty tracking (per-tab, Feature 1) -------------------------------------
// "Dirty" = the ACTIVE tab's code/knobs/efforts differ from the signature
// taken at its last load or save (TabState.cleanSig). Deliberately its own
// effect rather than folded into the persist effect above — that effect
// fires on every keystroke too (it has to, to keep localStorage current), so
// if it also set `dirty = true` unconditionally, LOADING a file would flip
// dirty on merely by writing sandbox.code/knobs/efforts, which is exactly
// backwards. Comparing against the tab's own cleanSig instead means
// loading/saving can clear it by updating that signature, and nothing else
// can set it by accident.
/** Mark the ACTIVE tab's buffer as matching what's on disk (or the starter
 *  code) — called by the save flows (a freshly created/opened tab is already
 *  clean the moment makeTab()/tabFromRouteText() builds its cleanSig). */
function markClean() {
  const tab = sandbox.tabs[sandbox.activeTab];
  if (tab) tab.cleanSig = tabSignature(sandbox.code, sandbox.knobs, sandbox.efforts, sandbox.field);
  sandbox.dirty = false;
}
$effect.root(() => {
  $effect(() => {
    const tab = sandbox.tabs[sandbox.activeTab];
    sandbox.dirty = tab ? tabSignature(sandbox.code, sandbox.knobs, sandbox.efforts, sandbox.field) !== tab.cleanSig : false;
  });
  // sandbox.openAuton mirrors tabs[activeTab].name — see the field's own doc
  // above for why this stays a plain synced field instead of a getter.
  $effect(() => {
    sandbox.openAuton = sandbox.tabs[sandbox.activeTab]?.name ?? null;
  });
});

/** Whether tab `i` differs from its own last-saved/loaded signature — drives
 *  each tab's unsaved dot in the strip. The active tab reads the live
 *  mirrored buffer (its own tabs[i].code is stale until the persist effect's
 *  write-through catches up); every other tab reads its own stored fields
 *  directly, since nothing else keeps them live. */
export function isTabDirty(i: number): boolean {
  const t = sandbox.tabs[i];
  if (!t) return false;
  if (i === sandbox.activeTab) return sandbox.dirty;
  return tabSignature(t.code, t.knobs, t.efforts, t.field) !== t.cleanSig;
}

// --- undo / redo (Feature 3) --------------------------------------------------
// Mirrors pursuit.svelte.ts's pushHistory/undo/redo in shape, but the
// snapshot is just the route TEXT (sandbox.code) — knobs/efforts aren't part
// of what ⌘Z restores. History lives ON the tab (TabState.undo/redo) rather
// than in a module-level stack, so switching tabs switches history with the
// buffer: undo can never reach across tabs, because there is no shared stack
// for it to reach through.

const HIST_CAP = 120; // matches pursuit's cap
const COALESCE_MS = 700; // matches pursuit's COALESCE_MS

let lastUndoKey = '';
let lastUndoAt = 0;

/**
 * Record sandbox.code onto the ACTIVE tab's undo stack before a change. Pass
 * a `coalesceKey` for continuous edits (typing, a slider drag) so a burst of
 * same-key pushes within {@link COALESCE_MS} collapses into one undo step —
 * the same contract as pursuit's pushHistory. A drag on the field instead
 * pushes with NO key, gated by a `dragDirty` flag local to the drag handler
 * (SandboxField.svelte) so it fires exactly once at gesture start — a slow,
 * deliberate drag can easily run past the coalescing window, where relying on
 * time alone would incorrectly split one drag into several undo steps.
 */
export function pushUndo(coalesceKey = ''): void {
  const tab = sandbox.tabs[sandbox.activeTab];
  if (!tab) return;
  const now = Date.now();
  if (coalesceKey && coalesceKey === lastUndoKey && now - lastUndoAt < COALESCE_MS && tab.undo.length) {
    lastUndoAt = now;
    tab.redo = [];
    return;
  }
  tab.undo.push(sandbox.code);
  if (tab.undo.length > HIST_CAP) tab.undo.shift();
  tab.redo = [];
  lastUndoKey = coalesceKey;
  lastUndoAt = now;
}

/** Undo the active tab's last recorded change. Caret placement after an
 *  undo is the caller's job (SandboxCode.svelte calls SandboxEditor's
 *  syncExternalChange) — this function only owns the text. */
export function undo(): void {
  const tab = sandbox.tabs[sandbox.activeTab];
  if (!tab || !tab.undo.length) return;
  tab.redo.push(sandbox.code);
  if (tab.redo.length > HIST_CAP) tab.redo.shift();
  sandbox.code = tab.undo.pop()!;
  lastUndoKey = ''; // the next push starts a fresh coalescing window
}

export function redo(): void {
  const tab = sandbox.tabs[sandbox.activeTab];
  if (!tab || !tab.redo.length) return;
  tab.undo.push(sandbox.code);
  if (tab.undo.length > HIST_CAP) tab.undo.shift();
  sandbox.code = tab.redo.pop()!;
  lastUndoKey = '';
}

// --- memoized parse + sim ---------------------------------------------------

export interface Route {
  parsed: ParseResult;
  sim: SimResult;
}

let cacheKey = '';
let cacheVal: Route | null = null;

/** Parse + simulate the current code (memoized). Reactive: reads code+knobs+efforts. */
export function getRoute(): Route {
  const key = sandbox.code + '␟' + JSON.stringify(sandbox.knobs) + '␟' + JSON.stringify(sandbox.efforts);
  if (key !== cacheKey || !cacheVal) {
    const parsed = parseRoute(sandbox.code);
    const sim = simulate(parsed, { ...sandbox.knobs }, { ...sandbox.efforts });
    cacheKey = key;
    cacheVal = { parsed, sim };
  }
  return cacheVal;
}

/** Interpolated robot pose at the playhead (null before setPos parses). */
export function sandboxPoseAt(time: number): Pose | null {
  const { sim } = getRoute();
  if (!sim.startPose) return null;
  let last: Pose = sim.startPose;
  for (const seg of sim.segments) {
    const ticks = seg.ticks;
    if (!ticks.length) continue;
    if (time < ticks[0].t) return last;
    if (time <= ticks[ticks.length - 1].t) {
      // binary search inside this segment
      let lo = 0;
      let hi = ticks.length - 1;
      while (hi - lo > 1) {
        const mid = (lo + hi) >> 1;
        if (ticks[mid].t <= time) lo = mid;
        else hi = mid;
      }
      const a = ticks[lo];
      const b = ticks[Math.min(lo + 1, ticks.length - 1)];
      const span = b.t - a.t;
      const u = span > 0 ? (time - a.t) / span : 0;
      let dh = b.h - a.h;
      while (dh > 180) dh -= 360;
      while (dh < -180) dh += 360;
      return { x: a.x + (b.x - a.x) * u, y: a.y + (b.y - a.y) * u, h: a.h + dh * u };
    }
    last = { x: ticks[ticks.length - 1].x, y: ticks[ticks.length - 1].y, h: ticks[ticks.length - 1].h };
  }
  return sim.endPose ?? last;
}

/** The segment whose time span contains the playhead. */
export function segmentAt(time: number) {
  const { sim } = getRoute();
  for (const seg of sim.segments) {
    if (!seg.ticks.length) continue;
    if (time <= seg.ticks[seg.ticks.length - 1].t) return seg;
  }
  return sim.segments[sim.segments.length - 1] ?? null;
}

// --- two-way sync edits -------------------------------------------------------
// All edits rewrite sandbox.code in place. Ranges come from the CURRENT parse,
// so callers must re-read getRoute() after each edit (drags do this per frame).
//
// editNumber/editStructField/editPoint deliberately push NO undo history of
// their own — they're the primitives a per-frame field drag calls many times
// a second (SandboxField.svelte), and pushing here would record one snapshot
// per frame instead of one per gesture. The caller pushes once, at drag
// start, via a dragDirty flag (mirrors pursuit's own moveAnchor/moveHandle,
// which are equally push-free for the same reason).

export function editNumber(lit: { start: number; end: number }, value: number, decimals = 1) {
  setCode(rewriteNumber(sandbox.code, lit, value, decimals), lit.end);
}

export function editStructField(init: StructInit, name: string, value: number, decimals = 1) {
  setCode(setStructField(sandbox.code, init, name, value, decimals), init.start);
}

/**
 * Set positional argument `index` of a call to a number: rewrite it when it is written, or append
 * it when it is the next argument after the last written one (a defaulted trailing argument).
 */
export function setCallArg(stmt: CallStmt, index: number, value: number, decimals = 1) {
  const arg = stmt.args[index];
  if (arg?.kind === 'num') {
    setCode(rewriteNumber(sandbox.code, arg.lit, value, decimals), arg.lit.end);
    return;
  }
  if (arg || index !== stmt.args.length) return;
  const close = sandbox.code.lastIndexOf(')', stmt.end - 1);
  if (close < stmt.start) return;
  setCode(sandbox.code.slice(0, close) + `${index > 0 ? ', ' : ''}${fmtNum(value, decimals)}` + sandbox.code.slice(close), close);
}

/** Move one BezierSegment control point; rewrites both literals in one pass. */
export function editPoint(pt: PointLit, x: number, y: number, decimals = 1) {
  // Rewrite y first — it sits AFTER x in the source (`{x, y}`) — so x's
  // [start,end) range is still valid for the second rewrite.
  let code = rewriteNumber(sandbox.code, pt.y, y, decimals);
  code = rewriteNumber(code, pt.x, x, decimals);
  setCode(code, pt.x.start);
}

// --- path editing -----------------------------------------------------------------
// A path lives only in the route text, as a std::vector<BezierSegment>. Every edit reads it as the
// Trajectory Generator's anchors, runs the generator's own edit from $lib/trajectory/anchors on
// them, and writes the segments back over the declaration — so a spline is created and shaped in
// the sandbox exactly the way it is in the generator.

/** Plain-object form of one BezierSegment, as read out of (and written back into) the text. */
export type SegModel = BezierSegment;

/** BezierSegment's own in-struct scalar defaults — an emitted field is only
 *  written when it differs from these (mirrors BEZIER_SEG in spec.ts). */
const SEG_DEFAULTS = { reversed: false, stopEnd: false, maxVel: -1, maxAccel: -1 };

/** A parsed path declaration's segments as plain BezierSegment objects. */
export function segsFromPathDecl(decl: PathDeclStmt): SegModel[] {
  return decl.segs.map((seg) => {
    const pt = (k: 'a' | 'b' | 'c' | 'd') => ({
      x: seg.points[k]?.x.value ?? 0,
      y: seg.points[k]?.y.value ?? 0
    });
    return {
      a: pt('a'),
      b: pt('b'),
      c: pt('c'),
      d: pt('d'),
      reversed: (seg.fields.reversed?.value as boolean | undefined) ?? SEG_DEFAULTS.reversed,
      stopEnd: (seg.fields.stopEnd?.value as boolean | undefined) ?? SEG_DEFAULTS.stopEnd,
      maxVel: (seg.fields.maxVel?.value as number | undefined) ?? SEG_DEFAULTS.maxVel,
      maxAccel: (seg.fields.maxAccel?.value as number | undefined) ?? SEG_DEFAULTS.maxAccel
    };
  });
}

function fmtSeg(seg: SegModel): string {
  const pt = (p: { x: number; y: number }) => `{${fmtNum(p.x)}, ${fmtNum(p.y)}}`;
  let s = `{.a = ${pt(seg.a)}, .b = ${pt(seg.b)}, .c = ${pt(seg.c)}, .d = ${pt(seg.d)}`;
  if ((seg.reversed ?? false) !== SEG_DEFAULTS.reversed) s += `, .reversed = ${seg.reversed}`;
  if ((seg.stopEnd ?? false) !== SEG_DEFAULTS.stopEnd) s += `, .stopEnd = ${seg.stopEnd}`;
  if ((seg.maxVel ?? -1) !== SEG_DEFAULTS.maxVel) s += `, .maxVel = ${fmtNum(seg.maxVel as number)}`;
  if ((seg.maxAccel ?? -1) !== SEG_DEFAULTS.maxAccel) s += `, .maxAccel = ${fmtNum(seg.maxAccel as number)}`;
  return s + '}';
}

function declText(name: string, segs: SegModel[]): string {
  const body = segs.map((s) => '  ' + fmtSeg(s)).join(',\n');
  return `std::vector<BezierSegment> ${name} = {\n${body}\n};`;
}

/** Replace a path declaration's segment list, keeping the surrounding text. No undo push. */
function writePath(decl: PathDeclStmt, segs: SegModel[]): void {
  setCode(sandbox.code.slice(0, decl.start) + declText(decl.name, segs) + sandbox.code.slice(decl.end), decl.end);
}

/** The path a statement edits: the declaration itself, or the path behind a ramsete.trajectory call
 *  (through its createTrajectory, or the Trajectory it names) or a Trajectory declaration. */
export function pathDeclFor(parsed: ParseResult, idx: number | null): PathDeclStmt | null {
  if (idx === null) return null;
  const s = parsed.stmts[idx];
  if (!s) return null;
  if (s.kind === 'pathDecl') return s;
  const name = trajPathName(parsed, s);
  return name ? (parsed.paths[name] ?? null) : null;
}

/** The path name a trajectory statement bakes, declared or not. */
export function trajPathName(parsed: ParseResult, s: ParseResult['stmts'][number]): string | null {
  if (s.kind === 'trajDecl') return s.expr.path?.name ?? null;
  if (s.kind !== 'call' || s.fn !== 'ramsete.trajectory') return null;
  const a0 = s.args[0];
  if (a0?.kind === 'createTraj') return a0.expr.path?.name ?? null;
  if (a0?.kind === 'ident') return parsed.trajs[a0.name]?.expr.path?.name ?? null;
  return null;
}

/** The path declaration the CURRENT selection is editing. */
export function activePathDecl(): PathDeclStmt | null {
  return pathDeclFor(getRoute().parsed, sandbox.selected);
}

/** A path declaration as the generator's anchors. */
export function pathAnchors(decl: PathDeclStmt): Anchor[] {
  return anchorsFromSegments(segsFromPathDecl(decl));
}

/**
 * Run one of the generator's edits on path `name` and write the result back. The edit mutates the
 * anchors it is handed, or returns a replacement array (mirror / reverse). `undoKey` coalesces like
 * the generator's own pushHistory keys; '' is one discrete step.
 */
export function editPath(name: string, edit: (anchors: Anchor[]) => Anchor[] | void, undoKey = ''): void {
  const decl = getRoute().parsed.paths[name];
  if (!decl) return;
  const anchors = pathAnchors(decl);
  if (anchors.length < 2) return;
  const result = edit(anchors) ?? anchors;
  pushUndo(undoKey);
  writePath(decl, pathSegments(result));
}

// A drag edits the anchors as they were when it began, never the text it wrote last frame: the
// text holds control points rounded to 0.1", and re-deriving every handle's direction from them
// each frame would let the handles creep for as long as the drag lasts.
let dragBase: { name: string; anchors: Anchor[] } | null = null;

/** Start a field drag on path `name`: one undo step for the whole gesture. */
export function beginPathDrag(name: string): void {
  const decl = getRoute().parsed.paths[name];
  dragBase = decl ? { name, anchors: pathAnchors(decl) } : null;
  if (dragBase) pushUndo();
}

/** One frame of a field drag — the edit runs on a fresh copy of the drag's starting anchors. */
export function dragPath(name: string, edit: (anchors: Anchor[]) => void): void {
  if (!dragBase || dragBase.name !== name) return;
  const decl = getRoute().parsed.paths[name];
  if (!decl) return;
  const anchors = dragBase.anchors.map((a) => ({ ...a }));
  edit(anchors);
  writePath(decl, pathSegments(anchors));
}

export function endPathDrag(): void {
  dragBase = null;
}

export function pathAppendAnchor(name: string, x: number, y: number): void {
  let idx: number | null = null;
  editPath(name, (a) => {
    idx = appendAnchor(a, x, y);
  });
  sandbox.selectedAnchor = idx;
}

export function pathAddAnchor(name: string): void {
  let idx: number | null = null;
  editPath(name, (a) => {
    const p = nextAnchorPoint(a);
    idx = appendAnchor(a, p.x, p.y);
  });
  sandbox.selectedAnchor = idx;
}

export function pathInsertAnchor(name: string, seg: number, t: number): void {
  let idx: number | null = null;
  editPath(name, (a) => {
    if (seg < 0 || seg >= a.length - 1) return;
    idx = insertAnchor(a, seg, t);
  });
  sandbox.selectedAnchor = idx;
}

export function pathInsertMidpoint(name: string): void {
  let idx: number | null = null;
  editPath(name, (a) => {
    idx = insertAnchor(a, midpointSegment(a, sandbox.selectedAnchor), 0.5);
  });
  sandbox.selectedAnchor = idx;
}

export function pathDeleteAnchor(name: string, i: number): void {
  const decl = getRoute().parsed.paths[name];
  if (!decl || decl.segs.length < 2) return; // keep a valid path
  editPath(name, (a) => {
    deleteAnchor(a, i);
  });
  sandbox.selectedAnchor = null;
}

export function pathEditAnchor(name: string, i: number, patch: Partial<Anchor>): void {
  editPath(name, (a) => editAnchor(a, i, patch), 'edit:' + name + ':' + i);
}

export function pathNudgeAnchor(name: string, i: number, dx: number, dy: number): void {
  editPath(name, (a) => nudgeAnchor(a, i, dx, dy), 'nudge:' + name + ':' + i);
}

export function pathSetSegmentCap(name: string, i: number, cap: number | null): void {
  editPath(name, (a) => {
    setSegmentCap(a, i, cap);
  }, 'cap:' + name + ':' + i);
}

export function pathSetSegmentStop(name: string, i: number, stop: boolean): void {
  editPath(name, (a) => {
    setSegmentStop(a, i, stop);
  }, 'stop:' + name + ':' + i);
}

export function pathMirror(name: string, axis: MirrorAxis): void {
  editPath(name, (a) => mirrorAnchors(a, axis));
}

export function pathReverse(name: string): void {
  editPath(name, (a) => reverseAnchors(a));
  sandbox.selectedAnchor = null;
}

/** The robot's simulated pose right before statement `idx` — the last
 *  movement's end pose, or the nearest preceding chassis.setPos if that came
 *  later than the last movement (a bare re-seed with nothing simulated after
 *  it yet), or the route's start pose if neither exists. */
export function poseBeforeStmt(idx: number): Pose | null {
  const { parsed, sim } = getRoute();
  let bestSeg: { i: number; pose: Pose } | null = null;
  for (const seg of sim.segments) {
    if (seg.stmtIndex < idx && (!bestSeg || seg.stmtIndex > bestSeg.i)) bestSeg = { i: seg.stmtIndex, pose: seg.end };
  }
  let setPosIdx = -1;
  let setPosPose: Pose | null = null;
  for (let i = 0; i < idx; i++) {
    const s = parsed.stmts[i];
    if (s.kind === 'call' && s.fn === 'chassis.setPos') {
      const num = (k: number) => {
        const a = (s as CallStmt).args[k];
        return a?.kind === 'num' ? a.lit.value : 0;
      };
      setPosIdx = i;
      setPosPose = { x: num(0), y: num(1), h: num(2) };
    }
  }
  if (setPosIdx > (bestSeg?.i ?? -1)) return setPosPose;
  return bestSeg?.pose ?? sim.startPose;
}

/** Whether the global `backward` is true when statement `idx` runs. */
function globalBackwardAt(idx: number): boolean {
  const { parsed } = getRoute();
  let back = false;
  for (let i = 0; i < idx && i < parsed.stmts.length; i++) {
    const s = parsed.stmts[i];
    if (s.kind === 'assign' && s.target === 'backward') back = s.value.value === true;
  }
  return back;
}

/** The first statement that drives path `name`, and the robot's pose and travel direction as it starts. */
export function pathStartInfo(name: string): { stmtIdx: number; pose: Pose; travel: number } | null {
  const { parsed } = getRoute();
  for (let i = 0; i < parsed.stmts.length; i++) {
    const s = parsed.stmts[i];
    if (s.kind !== 'call' || s.fn !== 'ramsete.trajectory' || trajPathName(parsed, s) !== name) continue;
    const pose = poseBeforeStmt(i);
    if (!pose) return null;
    const a0 = s.args[0];
    const expr = a0?.kind === 'createTraj' ? a0.expr : a0?.kind === 'ident' ? parsed.trajs[a0.name]?.expr : undefined;
    const backward = expr?.backward?.value ?? false;
    return { stmtIdx: i, pose, travel: pose.h + (backward ? 180 : 0) };
  }
  return null;
}

/**
 * Put the path's first anchor on the robot, leaving along the direction it will travel — the
 * generator's start pose, which is the robot by construction. A path that starts off the robot is
 * legal (the law converges onto it), but it is usually a leftover from editing an earlier movement.
 */
export function pathStartAtRobot(name: string): void {
  const info = pathStartInfo(name);
  if (!info) return;
  editPath(name, (a) => editAnchor(a, 0, { x: info.pose.x, y: info.pose.y, ang: info.travel }));
}

/** How far the path's first anchor is from the robot when it starts, inches (null = not driven). */
export function pathStartGap(name: string, decl: PathDeclStmt): number | null {
  const info = pathStartInfo(name);
  const a = decl.segs[0]?.points.a;
  if (!info || !a) return null;
  return Math.hypot(a.x.value - info.pose.x, a.y.value - info.pose.y);
}

/**
 * "+ Create spline" — the call names a path that isn't declared yet. The new path starts the way
 * every generator path starts: its first anchor is the robot's pose at this point in the route,
 * pointing the way it will drive, and the second is appended 24" straight ahead exactly as a
 * double-click on the field appends one. Double-click the field to keep extending it from there.
 *
 * A bare `ramsete.trajectory(name)` is wrapped in createTrajectory on the way, with `true` when the
 * global backward is set at that line — the schedule's direction is createTrajectory's argument.
 */
export function createSplineFor(callIdx: number): void {
  const { parsed } = getRoute();
  const stmt = parsed.stmts[callIdx];
  if (!stmt) return;

  let name: string | null = null;
  let declAt = stmt; // the new declaration goes above this statement
  let wrap: { start: number; end: number; text: string } | null = null;
  let backward = false;

  if (stmt.kind === 'trajDecl') {
    name = stmt.expr.path?.name ?? null;
    backward = stmt.expr.backward?.value ?? false;
  } else if (stmt.kind === 'call' && stmt.fn === 'ramsete.trajectory') {
    const a0 = stmt.args[0];
    if (a0?.kind === 'createTraj') {
      name = a0.expr.path?.name ?? null;
      backward = a0.expr.backward?.value ?? false;
    } else if (a0?.kind === 'ident' && parsed.trajs[a0.name]) {
      const td = parsed.trajs[a0.name];
      name = td.expr.path?.name ?? null;
      backward = td.expr.backward?.value ?? false;
      declAt = td;
    } else if (a0?.kind === 'ident') {
      name = a0.name;
      backward = globalBackwardAt(callIdx);
      wrap = { start: a0.start, end: a0.end, text: `createTrajectory(${a0.name}${backward ? ', true' : ''})` };
    }
  }
  if (!name || parsed.paths[name]) return;

  const pose = poseBeforeStmt(callIdx) ?? { x: 0, y: 0, h: 0 };
  const travel = norm(pose.h + (backward ? 180 : 0));
  const anchors: Anchor[] = [{ x: round(pose.x), y: round(pose.y), ang: round(travel), out: 8.4, in: 8.4 }];
  const ahead = dir(travel);
  appendAnchor(anchors, pose.x + ahead.x * 24, pose.y + ahead.y * 24);

  pushUndo();
  let code = sandbox.code;
  if (wrap) code = code.slice(0, wrap.start) + wrap.text + code.slice(wrap.end);
  const lineStart = code.lastIndexOf('\n', declAt.start - 1) + 1;
  code = code.slice(0, lineStart) + declText(name, pathSegments(anchors)) + '\n' + code.slice(lineStart);
  setCode(code, lineStart);
  // the new decl is one whole statement ahead of everything below it
  sandbox.selected = callIdx + 1;
}

/** Reset the ACTIVE tab's code back to the starter route — the "reset"
 *  button. Pushes its own undo step (a discrete, whole-buffer replacement,
 *  like pursuit's loadTemplate) so ⌘Z can bring the previous text back. */
export function resetSandboxCode() {
  pushUndo();
  sandbox.code = DEFAULT_CODE;
  sandbox.efforts = {};
  sandbox.selected = null;
  sandbox.time = 0;
  sandbox.playing = false;
}

// --- tab management (Feature 1) ----------------------------------------------

/** Copy the live mirrored buffer into its own tab record. The persist effect
 *  above does this too on every keystroke, but switching tabs needs it to
 *  happen synchronously and before activeTab moves — see switchTab. */
function stashActiveTab(): void {
  const t = sandbox.tabs[sandbox.activeTab];
  if (!t) return;
  t.code = sandbox.code;
  t.knobs = { ...sandbox.knobs };
  t.efforts = { ...sandbox.efforts };
  t.field = sandbox.field;
}

/** Mirror tabs[activeTab] into the live buffer everything else reads
 *  (sandbox.code/knobs/efforts) — the other half of the swap above. */
function hydrateActiveTab(): void {
  const t = sandbox.tabs[sandbox.activeTab];
  if (!t) return;
  sandbox.code = t.code;
  sandbox.knobs = { ...t.knobs };
  sandbox.efforts = { ...t.efforts };
  sandbox.field = t.field;
}

/** Selection/playback state means nothing carried over from a different
 *  tab's statements — cleared after every tab-changing operation below. */
function resetTransientUiState(): void {
  sandbox.selected = null;
  sandbox.selectedAnchor = null;
  sandbox.time = 0;
  sandbox.playing = false;
}

/**
 * Switch the focused tab: stash the outgoing buffer into its own record,
 * move activeTab, then hydrate the live buffer from the incoming tab.
 * Undo/redo and cleanSig live ON each tab already, so switching never has to
 * touch them — that's what makes undo per-tab "for free" here.
 */
export function switchTab(index: number): void {
  if (index < 0 || index >= sandbox.tabs.length || index === sandbox.activeTab) return;
  stashActiveTab();
  sandbox.activeTab = index;
  hydrateActiveTab();
  resetTransientUiState();
}

/**
 * Close tab `i`. Does NOT confirm — the caller (SandboxCode's × handler)
 * checks isTabDirty and confirms first, the same split the old
 * confirmDiscard/loadAuton pairing already used (the store performs the
 * mutation, the component owns the confirm() dialog). Closing the active tab
 * hydrates whichever tab slides into its place; closing the last tab leaves
 * one fresh untitled tab rather than an empty strip.
 */
export function closeTab(i: number): void {
  if (!sandbox.tabs[i]) return;
  const wasActive = i === sandbox.activeTab;
  sandbox.tabs.splice(i, 1);
  if (sandbox.tabs.length === 0) sandbox.tabs.push(makeTab(sandbox.field));
  if (wasActive) {
    sandbox.activeTab = Math.min(i, sandbox.tabs.length - 1);
    hydrateActiveTab();
    resetTransientUiState();
  } else if (i < sandbox.activeTab) {
    sandbox.activeTab--;
  }
}

/** New — open a fresh untitled tab from the starter code and focus it. Tabs
 *  are additive: New never touches any other tab's buffer, unlike the old
 *  single-document newAuton this replaces. */
export function newAuton(): void {
  stashActiveTab();
  sandbox.tabs.push(makeTab(sandbox.field));
  sandbox.activeTab = sandbox.tabs.length - 1;
  hydrateActiveTab();
  resetTransientUiState();
}

export function togglePlaySandbox() {
  const { sim } = getRoute();
  if (sandbox.time >= sim.duration) sandbox.time = 0;
  sandbox.playing = !sandbox.playing;
}

// --- route text format ---------------------------------------------------------
// A route is a plain-text file: one `//!params {…}` comment header (paste-safe —
// it's a C++ comment) carrying the name + left-panel sliders + per-movement
// efforts, then the route code verbatim. Files open + edit in any text editor.

const PARAM_PREFIX = '//!params ';

/** Serialize the current route (name + knobs + efforts header, then code). */
export function serializeRoute(name?: string): string {
  const meta = {
    name,
    knobs: { ...sandbox.knobs },
    efforts: { ...sandbox.efforts },
    field: sandbox.field,
    // Stamped so parseRouteFile can tell a file written under an older knob
    // meaning from a current one. A file saved before this existed has no
    // version, which is exactly the case that needs migrating.
    knobsVersion: KNOBS_VERSION
  };
  return `${PARAM_PREFIX}${JSON.stringify(meta)}\n${sandbox.code}`;
}

/** Parse a route text file's `//!params` header (if present) into
 *  knobs/efforts, migrating knobsVersion exactly like load() does for the
 *  localStorage blob — a saved FILE can predate the current knob meanings
 *  just as easily as a browser session can. Pure: returns a fresh
 *  {code, knobs, efforts} instead of writing anywhere, so the live-buffer
 *  loader (loadRouteText) and the new-tab loader (tabFromRouteText) share one
 *  implementation of the round-trip instead of two. */
function parseRouteFile(text: string): {
  code: string;
  knobs: SimKnobs;
  efforts: EffortOverrides;
  /** null when the header carries no field — the caller decides what to
   *  inherit rather than this silently picking one, since a file written
   *  before autons had their own field says nothing about which it wants. */
  field: FieldBackdrop | null;
} {
  const normalized = text.replace(/\r\n?/g, '\n');
  const nl = normalized.indexOf('\n');
  const firstLine = nl === -1 ? normalized : normalized.slice(0, nl);
  let code = normalized;
  const knobs: SimKnobs = { ...DEFAULT_KNOBS };
  let efforts: EffortOverrides = {};
  let field: FieldBackdrop | null = null;
  if (firstLine.startsWith(PARAM_PREFIX)) {
    try {
      // A stale header may still carry a "trajectories" key from the retired
      // [TRAJECTORY] marker — it's simply not read here, so old saved autons
      // still load fine, just without any spline data (there is none anymore;
      // a path is real code below the header now).
      const meta = JSON.parse(firstLine.slice(PARAM_PREFIX.length)) as {
        knobs?: Record<string, number | boolean>;
        efforts?: EffortOverrides;
        knobsVersion?: number;
        field?: FieldBackdrop;
      };
      if (meta.knobs) {
        for (const k of Object.keys(DEFAULT_KNOBS) as (keyof SimKnobs)[]) {
          const v = meta.knobs[k];
          if (typeof v === typeof DEFAULT_KNOBS[k]) (knobs as unknown as Record<string, number | boolean>)[k] = v!;
        }
        // A saved file carries knobs written under whatever version was current
        // when it was saved, so it needs the same migration localStorage gets in
        // load(). Without this an auton saved before version 6 hands over a
        // WEIGHT IN POUNDS and it is silently read as that many kilograms — the
        // numbers are both plausible, so nothing looks wrong; the robot just
        // accelerates half as hard.
        if (meta.knobsVersion !== KNOBS_VERSION) migrateKnobs(knobs);
        clampKnobs(knobs);
      }
      if (meta.efforts) efforts = { ...meta.efforts };
      // normalize so a hand-edited or renamed backdrop id can't leave the
      // sandbox pointing at a PNG that isn't there
      if (meta.field) field = normalizeBackdropId(meta.field);
    } catch {
      // malformed header — treat the whole thing as code
    }
    code = nl === -1 ? '' : normalized.slice(nl + 1);
  }
  return { code: migrateCode(code), knobs, efforts, field };
}

/** Build a brand-new tab from a saved auton's file text — used by loadAuton
 *  when the file isn't already open in a tab. Clean the moment it's created
 *  (it matches what's on disk by definition) and starts with empty
 *  undo/redo: a freshly opened document has no prior state in THIS tab to
 *  undo into. */
function tabFromRouteText(text: string, name: string): TabState {
  const r = parseRouteFile(text);
  // A file saved before autons carried a field falls back to whatever the tab
  // you opened it from is on, the same inheritance makeTab uses.
  const field = r.field ?? sandbox.field;
  return {
    id: makeId(),
    name,
    code: r.code,
    knobs: r.knobs,
    efforts: r.efforts,
    field,
    cleanSig: tabSignature(r.code, r.knobs, r.efforts, field),
    undo: [],
    redo: []
  };
}

/** Load a route text file into the ACTIVE tab's live buffer in place — kept
 *  for the same round-trip parseRouteFile backs (do not break it: knobs are
 *  migrated on knobsVersion here exactly as they are for tabFromRouteText and
 *  the localStorage load() path). Every real "open" now goes through
 *  loadAuton -> tabFromRouteText (a NEW tab) instead of this, but it stays
 *  exported for anything that legitimately wants to replace the CURRENT
 *  tab's content outright. */
export function loadRouteText(text: string) {
  const r = parseRouteFile(text);
  sandbox.code = r.code;
  sandbox.knobs = r.knobs;
  sandbox.efforts = r.efforts;
  sandbox.field = r.field ?? sandbox.field;
  sandbox.selected = null;
  sandbox.time = 0;
  sandbox.playing = false;
  // loading a route text file is itself a clean checkpoint.
  markClean();
}

// --- saved autons (folder-backed) ----------------------------------------------
// Saved autons are real .txt files in the "sandbox autons" folder, served by the
// /api/autons dev endpoint. The picker drawer is the folder listing; saving
// writes a file. Opening a file focuses its tab if one is already open,
// otherwise opens a new one (Feature 1) — see loadAuton below.

const AUTONS_API = '/api/autons';

/** Reload the saved-auton menu from the folder. */
export async function refreshSavedAutons() {
  try {
    const res = await fetch(AUTONS_API);
    if (res.ok) sandbox.saved = (await res.json()) as SavedAuton[];
  } catch {
    // dev endpoint unavailable (e.g. static build) — leave the list as-is
  }
}

/** Write the current buffer to a file in the folder (name = file name). The
 *  low-level primitive both saveCurrentAuton and saveAutonAs write through —
 *  neither one prompts, so this is the only place that talks to the API. */
export async function saveAuton(name: string): Promise<void> {
  const trimmed = name.trim() || 'untitled';
  try {
    await fetch(AUTONS_API, {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ name: trimmed, content: serializeRoute(trimmed) })
    });
  } catch {
    // ignore write failure
  }
  await refreshSavedAutons();
}

/** Save — writes back to the open document, no name prompt. A no-op when
 *  untitled (nothing to overwrite); the header's Save button falls through
 *  to Save as in that case instead of calling this (see SandboxCode's onSave). */
export async function saveCurrentAuton(): Promise<void> {
  const tab = sandbox.tabs[sandbox.activeTab];
  if (!tab?.name) return;
  await saveAuton(tab.name);
  markClean();
}

/** Save as — the only place a name is typed. Always renames the ACTIVE TAB
 *  to the new name, whether or not a document was already open, so "Save
 *  as" reliably means "this tab is now that file." */
export async function saveAutonAs(name: string): Promise<void> {
  const trimmed = name.trim() || 'untitled';
  await saveAuton(trimmed);
  const tab = sandbox.tabs[sandbox.activeTab];
  if (tab) tab.name = trimmed;
  markClean();
}

/**
 * Open a saved auton (Feature 1). Already open in a tab → focus it instead
 * of opening a second copy; otherwise stash the current buffer, append a
 * fresh tab loaded from the file, and focus that. Callers that care about
 * confirming a dirty CLOSE (SandboxCode's × handler) do so themselves —
 * opening never loses anything, since it only ever adds or focuses a tab.
 */
export function loadAuton(name: string): void {
  const existing = sandbox.tabs.findIndex((t) => t.name === name);
  if (existing !== -1) {
    switchTab(existing);
    return;
  }
  const a = sandbox.saved.find((s) => s.name === name);
  if (!a) return;
  stashActiveTab();
  sandbox.tabs.push(tabFromRouteText(a.content, name));
  sandbox.activeTab = sandbox.tabs.length - 1;
  hydrateActiveTab();
  resetTransientUiState();
}

/** Delete a saved auton's file. Any tab still open under that name simply
 *  keeps editing an in-memory copy — Save would recreate the file, same as
 *  any text editor after its file disappears out from under it. */
export async function deleteAuton(name: string): Promise<void> {
  try {
    await fetch(`${AUTONS_API}?name=${encodeURIComponent(name)}`, { method: 'DELETE' });
  } catch {
    // ignore
  }
  await refreshSavedAutons();
}
