import test from 'node:test';
import assert from 'node:assert/strict';
import { installTouchInput, trackpadGain } from '../web/input-touch.js';
import { createZoom, createDesktopView } from '../web/zoom.js';

function createFakeClock() {
  let now = 0;
  let nextId = 1;
  const timers = new Map();
  const origSetTimeout = globalThis.setTimeout;
  const origClearTimeout = globalThis.clearTimeout;
  const origPerfNow = globalThis.performance.now.bind(globalThis.performance);

  globalThis.performance.now = () => now;
  globalThis.setTimeout = (fn, delay = 0) => {
    const id = nextId++;
    timers.set(id, { fn, runAt: now + Math.max(0, Number(delay) || 0) });
    return id;
  };
  globalThis.clearTimeout = (id) => {
    timers.delete(id);
  };

  function advance(ms) {
    const target = now + ms;
    while (true) {
      let earliestId = null;
      let earliestAt = Infinity;
      for (const [id, entry] of timers.entries()) {
        if (entry.runAt <= target && entry.runAt < earliestAt) {
          earliestAt = entry.runAt;
          earliestId = id;
        }
      }
      if (earliestId === null) break;
      const entry = timers.get(earliestId);
      timers.delete(earliestId);
      now = entry.runAt;
      entry.fn();
    }
    now = target;
  }

  function restore() {
    timers.clear();
    globalThis.setTimeout = origSetTimeout;
    globalThis.clearTimeout = origClearTimeout;
    globalThis.performance.now = origPerfNow;
  }

  return { advance, restore };
}

function makeClassList() {
  const set = new Set();
  return {
    add: (...cs) => cs.forEach((c) => set.add(c)),
    remove: (...cs) => cs.forEach((c) => set.delete(c)),
    contains: (c) => set.has(c),
    toggle(c, force) {
      if (force === undefined) {
        if (set.has(c)) { set.delete(c); return false; }
        set.add(c);
        return true;
      }
      if (force) set.add(c);
      else set.delete(c);
      return Boolean(force);
    },
  };
}

function createTouchHarness({
  stageRect = { left: 0, top: 0, width: 400, height: 800 },
  videoWidth = 1600,
  videoHeight = 900,
  dpr = 2,
  initialMode = 'trackpad',
  touchViewer = true,
  initialPos = { x: 0.5, y: 0.5 },
} = {}) {
  const stageListeners = new Map();
  const windowListeners = new Map();
  const videoListeners = new Map();
  const softKbListeners = new Map();
  let resizeCallback = null;

  const add = (map, type, fn) => {
    if (!map.has(type)) map.set(type, new Set());
    map.get(type).add(fn);
  };
  const emit = (map, type, ev) => {
    for (const fn of map.get(type) ?? []) fn(ev);
  };

  let currentRect = { ...stageRect, right: stageRect.left + stageRect.width, bottom: stageRect.top + stageRect.height };

  globalThis.window = {
    devicePixelRatio: dpr,
    visualViewport: { addEventListener() {} },
    addEventListener: (type, fn) => add(windowListeners, type, fn),
    removeEventListener() {},
  };
  globalThis.document = {
    activeElement: null,
    getElementById: () => null,
    addEventListener() {},
    removeEventListener() {},
  };
  globalThis.ResizeObserver = class {
    constructor(cb) { resizeCallback = cb; }
    observe() {}
  };
  globalThis.MutationObserver = class {
    observe() {}
  };
  globalThis.matchMedia = () => ({ addEventListener() {} });

  const stage = {
    style: {},
    classList: makeClassList(),
    getBoundingClientRect: () => ({ ...currentRect }),
    addEventListener: (type, fn) => add(stageListeners, type, fn),
    focus() { globalThis.document.activeElement = stage; },
  };
  const video = {
    videoWidth,
    videoHeight,
    style: {},
    classList: makeClassList(),
    addEventListener: (type, fn) => add(videoListeners, type, fn),
  };
  const touchCursor = {
    hidden: true,
    style: {},
    classList: makeClassList(),
  };
  const softKeyboard = {
    value: '',
    addEventListener: (type, fn) => add(softKbListeners, type, fn),
    focus() { globalThis.document.activeElement = softKeyboard; },
    setSelectionRange() {},
  };

  const zoom = createZoom(stage, video);
  const state = {
    pos: { ...initialPos },
    buttons: 0,
    latched: new Set(),
  };
  let curMode = initialMode;
  const pointerEvents = [];
  const sent = [];

  function pointAt(clientX, clientY, clampOut = false) {
    const f = zoom.frame;
    if (!f) return null;
    const rawX = (clientX - f.left) / f.width;
    const rawY = (clientY - f.top) / f.height;
    if (!clampOut && (rawX < 0 || rawX > 1 || rawY < 0 || rawY > 1)) return null;
    return {
      x: Math.max(0, Math.min(1, rawX)),
      y: Math.max(0, Math.min(1, rawY)),
    };
  }

  function pointer(action, button, mods) {
    if (action === 'down') state.buttons |= 1 << button;
    else if (action === 'up') state.buttons &= ~(1 << button);
    pointerEvents.push({ action, button, mods, pos: { ...state.pos } });
  }

  const touch = installTouchInput({
    stage,
    zoom,
    touchViewer,
    touchCursor,
    softKeyboard,
    mode: () => curMode,
    state,
    modifiers: () => 0,
    pointAt,
    pointer,
    send: (msg) => sent.push(msg),
    transmit: (msg) => sent.push(msg),
    emitKey() {},
    enqueue: (fn) => fn(),
    paste: (fn) => fn(),
    keyTap() {},
    clearLatched() {},
    consumeLatched: () => [],
    releaseLatchedCodes() {},
  });

  function dispatchTouch(type, coords) {
    const targetTouches = coords.map(([clientX, clientY], idx) => ({ identifier: idx + 1, clientX, clientY }));
    let prevented = false;
    emit(stageListeners, type, {
      type,
      targetTouches,
      preventDefault() { prevented = true; },
    });
    return { prevented };
  }

  function setStageRect(next) {
    currentRect = { ...next, right: next.left + next.width, bottom: next.top + next.height };
    resizeCallback?.();
    emit(windowListeners, 'resize');
  }

  return {
    zoom,
    state,
    touch,
    touchCursor,
    pointerEvents,
    sent,
    dispatchTouch,
    setStageRect,
    setMode(next) { curMode = next; },
  };
}

test('two-finger deadzone ignores motion below 12px', () => {
  const h = createTouchHarness();
  h.dispatchTouch('touchstart', [[150, 400], [250, 400]]);
  // Spread +4px, travel +4px (< 12px threshold)
  h.dispatchTouch('touchmove', [[148, 404], [252, 404]]);
  assert.equal(h.zoom.scale, 1);
  assert.equal(h.sent.filter((m) => m.type === 'wheel').length, 0);
});

test('two-finger pinch locks on spread and maintains focal stability', () => {
  const h = createTouchHarness({ initialMode: 'trackpad', initialPos: { x: 0.98, y: 0.5 } });
  const p0 = [150, 400];
  const p1 = [250, 400];
  const midStart = { x: 200, y: 400 };
  const f0 = h.zoom.frame;
  const focalU = (midStart.x - f0.left) / f0.width;
  const focalV = (midStart.y - f0.top) / f0.height;

  h.dispatchTouch('touchstart', [p0, p1]);
  // Spread by 100px (span 100 -> 200) with zero midpoint travel
  h.dispatchTouch('touchmove', [[100, 400], [300, 400]]);
  assert.ok(h.zoom.scale > 1.9, `expected scale ~2, got ${h.zoom.scale}`);
  assert.equal(h.sent.filter((m) => m.type === 'wheel').length, 0);

  // Focal point under midpoint remains stable
  const f1 = h.zoom.frame;
  assert.ok(Math.abs((midStart.x - f1.left) / f1.width - focalU) < 1e-6);
  assert.ok(Math.abs((midStart.y - f1.top) / f1.height - focalV) < 1e-6);

  // Cursor at x=0.98 is clamped inside the zoomed viewport
  const leftBound = Math.max(0, (h.zoom.viewport.left - f1.left) / f1.width);
  const rightBound = Math.min(1, (h.zoom.viewport.right - f1.left) / f1.width);
  assert.ok(h.state.pos.x >= leftBound - 1e-9 && h.state.pos.x <= rightBound + 1e-9);

  // Subsequent parallel translation stays locked in pinch mode (no wheel emitted)
  h.dispatchTouch('touchmove', [[120, 420], [320, 420]]);
  assert.equal(h.sent.filter((m) => m.type === 'wheel').length, 0);

  // Ending pinch emits pointer move and no click
  const beforeEnd = h.pointerEvents.length;
  h.dispatchTouch('touchend', []);
  const endEvents = h.pointerEvents.slice(beforeEnd);
  assert.deepEqual(endEvents.map((e) => e.action), ['move']);
});

test('two-finger scroll locks on parallel travel with inverted wheel deltas', () => {
  const h = createTouchHarness({ initialMode: 'trackpad' });
  h.dispatchTouch('touchstart', [[150, 400], [250, 400]]);
  // Parallel move right +10, down +20 (totalSpread = 0, totalTravel > 12)
  h.dispatchTouch('touchmove', [[160, 420], [260, 420]]);
  assert.equal(h.zoom.scale, 1);
  const wheels = h.sent.filter((m) => m.type === 'wheel');
  assert.equal(wheels.length, 1);
  assert.equal(wheels[0].dx, -10);
  assert.equal(wheels[0].dy, -20);

  // Subsequent spread stays locked in scroll mode (does not switch to pinch)
  h.dispatchTouch('touchmove', [[120, 435], [300, 435]]);
  assert.equal(h.zoom.scale, 1);
  const wheels2 = h.sent.filter((m) => m.type === 'wheel');
  assert.equal(wheels2.length, 2);
  assert.equal(wheels2[1].dx === 0, true);
  assert.equal(wheels2[1].dy, -15);
});

test('three-finger pan moves zoomed frame and clamps cursor on touchend', () => {
  const h = createTouchHarness({ initialMode: 'trackpad', initialPos: { x: 0.5, y: 0.5 } });
  h.zoom.zoomAt(2.5, { x: 200, y: 400 });
  const beforeLeft = h.zoom.frame.left;

  h.dispatchTouch('touchstart', [[100, 350], [200, 350], [300, 350]]);
  h.dispatchTouch('touchmove', [[140, 370], [240, 370], [340, 370]]);
  assert.ok(h.zoom.frame.left > beforeLeft, 'expected 3-finger pan to shift frame right');

  const beforeEnd = h.pointerEvents.length;
  h.dispatchTouch('touchend', []);
  assert.deepEqual(h.pointerEvents.slice(beforeEnd).map((e) => e.action), ['move']);
});

test('zoomed trackpad edge movement auto-pans viewport', () => {
  const h = createTouchHarness({ initialMode: 'trackpad', initialPos: { x: 0.5, y: 0.5 } });
  h.zoom.zoomAt(3, { x: 200, y: 400 });
  const initialLeft = h.zoom.frame.left;

  h.dispatchTouch('touchstart', [[200, 400]]);
  // Push cursor toward the right edge of the viewport
  h.dispatchTouch('touchmove', [[380, 400]]);
  assert.ok(h.zoom.frame.left < initialLeft, 'expected zoomed edge auto-pan to shift frame left');
  h.dispatchTouch('touchend', []);
});

test('trackpad tap, move, and 480ms long-press drag', () => {
  const clock = createFakeClock();
  try {
    const h = createTouchHarness({ initialMode: 'trackpad', initialPos: { x: 0.5, y: 0.5 } });

    // Short tap -> move on start, down+up button 0 on end
    h.dispatchTouch('touchstart', [[200, 400]]);
    clock.advance(100);
    h.dispatchTouch('touchend', []);
    assert.deepEqual(
      h.pointerEvents.map((e) => [e.action, e.button]),
      [['move', 0], ['down', 0], ['up', 0]],
    );
    assert.equal(h.touchCursor.classList.contains('pressed'), true);
    clock.advance(100);
    assert.equal(h.touchCursor.classList.contains('pressed'), false);

    // Move >= 3px before 480ms cancels hold timer and does not click
    h.pointerEvents.length = 0;
    const posBefore = { ...h.state.pos };
    h.dispatchTouch('touchstart', [[200, 400]]);
    clock.advance(200);
    h.dispatchTouch('touchmove', [[220, 400]]);
    clock.advance(400);
    h.dispatchTouch('touchend', []);
    assert.ok(h.state.pos.x > posBefore.x);
    assert.equal(h.pointerEvents.some((e) => e.action === 'down'), false);
    assert.equal(h.state.buttons, 0);

    // Hold >= 480ms enters drag mode, moves while held, releases on touchend
    h.pointerEvents.length = 0;
    h.dispatchTouch('touchstart', [[200, 400]]);
    clock.advance(479);
    assert.equal(h.pointerEvents.some((e) => e.action === 'down'), false);
    clock.advance(1);
    assert.equal(h.state.buttons, 1);
    h.dispatchTouch('touchmove', [[240, 410]]);
    h.dispatchTouch('touchend', []);
    assert.equal(h.state.buttons, 0);
    assert.deepEqual(
      h.pointerEvents.map((e) => [e.action, e.button]),
      [['move', 0], ['down', 0], ['move', 0], ['up', 0]],
    );
  } finally {
    clock.restore();
  }
});

test('direct mode tap and drag emit expected pointer transitions', () => {
  const h = createTouchHarness({ initialMode: 'direct' });
  const f = h.zoom.frame;
  const cx = f.left + f.width * 0.25;
  const cy = f.top + f.height * 0.5;

  // Direct tap
  h.dispatchTouch('touchstart', [[cx, cy]]);
  assert.equal(h.pointerEvents.length, 0);
  h.dispatchTouch('touchend', []);
  assert.deepEqual(h.pointerEvents.map((e) => [e.action, e.button]), [['down', 0], ['up', 0]]);
  assert.ok(Math.abs(h.state.pos.x - 0.25) < 1e-6);

  // Direct drag
  h.pointerEvents.length = 0;
  h.dispatchTouch('touchstart', [[cx, cy]]);
  h.dispatchTouch('touchmove', [[cx + 20, cy + 10]]);
  assert.equal(h.state.buttons, 1);
  h.dispatchTouch('touchend', []);
  assert.equal(h.state.buttons, 0);
  assert.deepEqual(
    h.pointerEvents.map((e) => [e.action, e.button]),
    [['down', 0], ['move', 0], ['up', 0]],
  );
});

test('two-finger tap emits right click (button = 2)', () => {
  const h = createTouchHarness({ initialMode: 'trackpad' });
  h.dispatchTouch('touchstart', [[160, 400], [240, 400]]);
  h.dispatchTouch('touchend', []);
  assert.deepEqual(
    h.pointerEvents.map((e) => [e.action, e.button]),
    [['down', 2], ['up', 2]],
  );
  assert.equal(h.state.buttons, 0);
});

test('touchcancel mid-drag releases button with zero stuck buttons', () => {
  const clock = createFakeClock();
  try {
    // Direct drag interrupted by touchcancel
    const h = createTouchHarness({ initialMode: 'direct' });
    const f = h.zoom.frame;
    h.dispatchTouch('touchstart', [[f.left + 40, f.top + 40]]);
    h.dispatchTouch('touchmove', [[f.left + 70, f.top + 40]]);
    assert.equal(h.state.buttons, 1);
    assert.equal(h.touch.isTouchGestureActive(), true);

    h.dispatchTouch('touchcancel', []);
    assert.equal(h.state.buttons, 0);
    assert.equal(h.touch.isTouchGestureActive(), false);
    assert.equal(h.pointerEvents.at(-1).action, 'up');

    // Trackpad long-press drag interrupted by touchcancel
    h.setMode('trackpad');
    h.pointerEvents.length = 0;
    h.dispatchTouch('touchstart', [[200, 400]]);
    clock.advance(480);
    assert.equal(h.state.buttons, 1);
    h.dispatchTouch('touchcancel', []);
    assert.equal(h.state.buttons, 0);
    assert.equal(h.pointerEvents.at(-1).action, 'up');
  } finally {
    clock.restore();
  }
});

test('2->1 finger lift mid-pinch and mid-scroll causes no accidental click or drag', () => {
  // Mid-pinch
  const h = createTouchHarness({ initialMode: 'trackpad' });
  h.dispatchTouch('touchstart', [[150, 400], [250, 400]]);
  h.dispatchTouch('touchmove', [[110, 400], [290, 400]]);
  assert.ok(h.zoom.scale > 1.5);
  // Lift one finger -> still 1 touch remaining
  h.dispatchTouch('touchend', [[110, 400]]);
  assert.equal(h.touch.isTouchGestureActive(), true);
  // Remaining finger moves -> ignored (touches.length !== g.count)
  const scaleBefore = h.zoom.scale;
  h.dispatchTouch('touchmove', [[180, 450]]);
  assert.equal(h.zoom.scale, scaleBefore);
  // Lift last finger -> ends pinch cleanly without clicking
  h.dispatchTouch('touchend', []);
  assert.equal(h.touch.isTouchGestureActive(), false);
  assert.equal(h.pointerEvents.some((e) => e.action === 'down'), false);
  assert.equal(h.state.buttons, 0);

  // Mid-scroll
  h.pointerEvents.length = 0;
  h.sent.length = 0;
  h.dispatchTouch('touchstart', [[150, 400], [250, 400]]);
  h.dispatchTouch('touchmove', [[150, 430], [250, 430]]);
  assert.equal(h.sent.filter((m) => m.type === 'wheel').length, 1);
  h.dispatchTouch('touchend', [[150, 430]]);
  h.dispatchTouch('touchmove', [[150, 480]]);
  assert.equal(h.sent.filter((m) => m.type === 'wheel').length, 1);
  h.dispatchTouch('touchend', []);
  assert.equal(h.pointerEvents.some((e) => e.action === 'down'), false);
});

test('viewport resize mid-gesture keeps pinch and cursor clamping safe', () => {
  const h = createTouchHarness({ initialMode: 'trackpad', initialPos: { x: 0.9, y: 0.5 } });
  h.dispatchTouch('touchstart', [[150, 400], [250, 400]]);
  h.dispatchTouch('touchmove', [[100, 400], [300, 400]]);
  // Rotate viewport mid-pinch (400x800 -> 800x400)
  h.setStageRect({ left: 0, top: 0, width: 800, height: 400 });
  h.dispatchTouch('touchmove', [[80, 200], [320, 200]]);
  h.dispatchTouch('touchend', []);

  const { frame, viewport } = h.zoom;
  assert.ok(frame && viewport);
  assert.ok(h.state.pos.x >= 0 && h.state.pos.x <= 1);
  assert.ok(h.state.pos.y >= 0 && h.state.pos.y <= 1);
  assert.equal(h.state.buttons, 0);
});

test('trackpadGain scales monotonically with frame width and step size', () => {
  assert.equal(trackpadGain(NaN, 10), 1);
  assert.equal(trackpadGain(1000, 2), 1);
  assert.ok(trackpadGain(1200, 12) > trackpadGain(500, 12));
  assert.ok(trackpadGain(1200, 12) > trackpadGain(1200, 5));
});

test('createDesktopView handles fit vs actual pixel scaling and scroll offsets', () => {
  let resizeCb = null;
  let densityCb = null;
  let lastQuery = null;
  globalThis.window = {
    devicePixelRatio: 2,
    addEventListener() {},
  };
  globalThis.ResizeObserver = class {
    constructor(cb) { resizeCb = cb; }
    observe() {}
  };
  globalThis.matchMedia = (q) => {
    lastQuery = q;
    return { addEventListener(_evt, cb) { densityCb = cb; } };
  };

  const stageClasses = makeClassList();
  let scrolledTo = null;
  const stage = {
    offsetWidth: 1000,
    offsetHeight: 600,
    clientWidth: 1000,
    clientHeight: 600,
    scrollLeft: 0,
    scrollTop: 0,
    classList: stageClasses,
    getBoundingClientRect: () => ({ left: 10, top: 20, width: 1000, height: 600 }),
    scrollTo(x, y) {
      scrolledTo = [x, y];
      this.scrollLeft = x;
      this.scrollTop = y;
    },
  };
  const video = {
    videoWidth: 3840,
    videoHeight: 2160,
    style: {},
    addEventListener() {},
  };
  const extent = { hidden: true, style: {} };
  let hostScale = 2;

  const view = createDesktopView(stage, video, extent, () => hostScale);
  assert.equal(stageClasses.contains('desktopView'), true);
  assert.equal(extent.hidden, false);
  assert.equal(view.viewMode, 'fit');
  assert.equal(lastQuery, '(resolution: 2dppx)');

  // Fit mode: 1000 x 562.5 inside 1000 x 600 at DPR 2 -> 75px physical gutter snaps to 37 phys px (18.5 CSS px)
  assert.ok(Math.abs(view.frame.width - 1000) < 1e-6);
  assert.ok(Math.abs(view.frame.height - 562.5) < 1e-6);
  assert.equal(view.frame.left, 10);
  assert.equal(view.frame.top, 20 + 18.5);
  assert.equal(video.style.transform, 'translate(0px,18.5px)');

  // Switch to actual mode at DPR 2 -> 1920 x 1080 CSS px (3840 x 2160 physical px)
  view.setViewMode('actual');
  assert.equal(view.viewMode, 'actual');
  assert.equal(stageClasses.contains('actualPixels'), true);
  assert.deepEqual(scrolledTo, [0, 0]);
  assert.equal(view.frame.width, 1920);
  assert.equal(view.frame.height, 1080);
  assert.equal(extent.style.width, '1920px');
  assert.equal(extent.style.height, '1080px');

  // Scroll offsets shift frame.left and frame.top
  stage.scrollLeft = 120;
  stage.scrollTop = 80;
  assert.equal(view.frame.left, 10 - 120);
  assert.equal(view.frame.top, 20 - 80);

  // Dynamic DPR change re-measures actual mode and re-arms density listener
  globalThis.window.devicePixelRatio = 1.5;
  densityCb?.();
  assert.equal(lastQuery, '(resolution: 1.5dppx)');
  assert.equal(view.frame.width, 3840 / 1.5);
  assert.equal(view.frame.height, 2160 / 1.5);

  // Zero video dimensions produce null frame and zeroed styles
  video.videoWidth = 0;
  video.videoHeight = 0;
  resizeCb?.();
  assert.equal(view.frame, null);
  assert.equal(extent.style.width, '0px');
  assert.equal(video.style.width, '0px');

  // Switch back to fit mode clears actualPixels
  video.videoWidth = 1920;
  video.videoHeight = 1080;
  view.setViewMode('fit');
  assert.equal(stageClasses.contains('actualPixels'), false);
  assert.ok(Math.abs(view.frame.width - 1000) < 1e-6);
});

test('createDesktopView preserves physical pixel alignment across DPR, odd gutters, and fractional zoom', () => {
  let resizeCb = null;
  globalThis.window = {
    devicePixelRatio: 2,
    addEventListener() {},
  };
  globalThis.ResizeObserver = class {
    constructor(cb) { resizeCb = cb; }
    observe() {}
  };
  globalThis.matchMedia = () => ({ addEventListener() {} });

  let rect = { left: 0, top: 0, width: 1200, height: 800 };
  const stage = {
    offsetWidth: 1200,
    offsetHeight: 800,
    clientWidth: 1200,
    clientHeight: 800,
    scrollLeft: 0,
    scrollTop: 0,
    classList: makeClassList(),
    getBoundingClientRect: () => rect,
    scrollTo(x, y) { this.scrollLeft = x; this.scrollTop = y; },
  };
  const video = {
    videoWidth: 1920,
    videoHeight: 1080,
    style: {},
    addEventListener() {},
  };
  const extent = { hidden: true, style: {} };
  let hostScale = 1;
  const view = createDesktopView(stage, video, extent, () => hostScale);
  const viewResizeCb = resizeCb;

  // Actual mode snaps dpr/hostScale to an integer physical pixel ratio
  view.setViewMode('actual');
  const cases = [
    { dpr: 2, host: 1, pixelRatio: 2 },
    { dpr: 2, host: 2, pixelRatio: 1 },
    { dpr: 2, host: 1.25, pixelRatio: 2 },
    { dpr: 2, host: 1.5, pixelRatio: 1 },
    { dpr: 1, host: 1.25, pixelRatio: 1 },
    { dpr: 1, host: 1.5, pixelRatio: 1 },
    { dpr: 1, host: 2, pixelRatio: 1 },
    { dpr: 1.5, host: 1, pixelRatio: 2 },
    { dpr: 1.25, host: 1, pixelRatio: 1 },
    { dpr: 2, host: 0, pixelRatio: 2 },
    { dpr: 2, host: -1, pixelRatio: 2 },
    { dpr: 2, host: Number.NaN, pixelRatio: 2 },
  ];
  for (const { dpr, host, pixelRatio } of cases) {
    globalThis.window.devicePixelRatio = dpr;
    hostScale = host;
    viewResizeCb();
    const expectedW = (1920 * pixelRatio) / dpr;
    const expectedH = (1080 * pixelRatio) / dpr;
    assert.ok(Math.abs(view.frame.width - expectedW) < 1e-6);
    assert.ok(Math.abs(view.frame.height - expectedH) < 1e-6);
    assert.ok(Math.abs(view.frame.width * dpr - Math.round(view.frame.width * dpr)) < 1e-6);
    assert.ok(Math.abs(view.frame.height * dpr - Math.round(view.frame.height * dpr)) < 1e-6);
  }

  // Omitted getHostScale defaults to 1
  globalThis.window.devicePixelRatio = 2;
  const defaultVideo = { videoWidth: 1920, videoHeight: 1080, style: {}, addEventListener() {} };
  const defaultView = createDesktopView(stage, defaultVideo, { hidden: true, style: {} });
  defaultView.setViewMode('actual');
  assert.equal(defaultView.frame.width, 1920);
  assert.equal(defaultView.frame.height, 1080);
  resizeCb = viewResizeCb;

  // Odd physical gutter snaps to integer physical pixel (0 offset for 1px gutter; 1px offset for 2px gutter)
  view.setViewMode('fit');
  globalThis.window.devicePixelRatio = 1;
  rect = { left: 0, top: 0, width: 1920, height: 1081 };
  stage.offsetWidth = stage.clientWidth = 1920;
  stage.offsetHeight = stage.clientHeight = 1081;
  resizeCb();
  assert.equal(video.style.transform, 'translate(0px,0px)');
  assert.equal(view.frame.top, 0);

  rect = { left: 0, top: 0, width: 1920, height: 1082 };
  stage.offsetHeight = stage.clientHeight = 1082;
  resizeCb();
  assert.equal(video.style.transform, 'translate(0px,1px)');
  assert.equal(view.frame.top, 1);

  globalThis.window.devicePixelRatio = 2;
  rect = { left: 0, top: 0, width: 960, height: 540.5 };
  stage.offsetWidth = stage.clientWidth = 960;
  stage.offsetHeight = stage.clientHeight = 541;
  resizeCb();
  assert.equal(video.style.transform, 'translate(0px,0px)');
  assert.equal(view.frame.top, 0);

  rect = { left: 0, top: 0, width: 960, height: 541 };
  resizeCb();
  assert.equal(video.style.transform, 'translate(0px,0.5px)');
  assert.equal(view.frame.top, 0.5);

  // Fractional DPR bounds preserve exact physical dimensions and subtract real scrollbars
  globalThis.window.devicePixelRatio = 1.1;
  rect = { left: 0, top: 0, width: 1920 / 1.1, height: 1080 / 1.1 };
  stage.offsetWidth = stage.clientWidth = 1745;
  stage.offsetHeight = stage.clientHeight = 982;
  resizeCb();
  assert.ok(Math.abs(view.frame.width * 1.1 - 1920) < 1e-6);
  assert.ok(Math.abs(view.frame.height * 1.1 - 1080) < 1e-6);

  stage.clientWidth = 1733; // 12px scrollbar
  resizeCb();
  assert.ok(Math.abs(view.viewport.width - (1920 / 1.1 - 12)) < 1e-6);

  // Zero-sized stage returns null frame without NaN
  rect = { left: 0, top: 0, width: 0, height: 0 };
  stage.offsetWidth = stage.clientWidth = 0;
  stage.offsetHeight = stage.clientHeight = 0;
  resizeCb();
  assert.equal(view.frame, null);
});

test('native touch mode emits down/move/keep-alive/up and cancels 1st finger cleanly on 2-finger pinch upgrade', () => {
  const clock = createFakeClock();
  try {
    const h = createTouchHarness({
      stageRect: { left: 0, top: 0, width: 800, height: 450 },
      videoWidth: 1600,
      videoHeight: 900,
      initialMode: 'native',
    });
    assert.equal(h.touchCursor.hidden, true);

    // Single-finger press + stationary 50ms keep-alive (for Windows native long-press right-click) + move + lift
    h.dispatchTouch('touchstart', [[400, 225]]);
    assert.equal(h.sent.length, 1);
    assert.equal(h.sent[0].type, 'touch');
    assert.equal(h.sent[0].action, 'down');

    clock.advance(110);
    assert.equal(h.sent.length, 3);
    assert.equal(h.sent[1].action, 'move');
    assert.equal(h.sent[2].action, 'move');

    h.dispatchTouch('touchmove', [[440, 260]]);
    assert.equal(h.sent[3].action, 'move');

    h.dispatchTouch('touchend', []);
    assert.equal(h.sent[4].action, 'up');
    clock.advance(100);
    assert.equal(h.sent.length, 5); // keep-alive stopped cleanly

    // 1st finger lands -> 2nd finger lands 20ms later -> 1st finger cancelled cleanly, local pinch zoom works, zero stray pointer clicks
    h.sent.length = 0;
    h.pointerEvents.length = 0;
    h.dispatchTouch('touchstart', [[350, 225]]);
    clock.advance(20);
    h.dispatchTouch('touchstart', [[350, 225], [450, 225]]);
    assert.deepEqual(h.sent.map((e) => [e.type, e.action]), [
      ['touch', 'down'],
      ['touch', 'cancel'],
    ]);

    h.dispatchTouch('touchmove', [[300, 225], [500, 225]]);
    assert.ok(h.zoom.scale > 1);
    const frameLeftBeforePan = h.zoom.frame.left;

    // Parallel 2-finger drag while zoomed in pans the local canvas and NEVER sends wheel events
    h.dispatchTouch('touchstart', [[300, 225], [500, 225]]);
    h.dispatchTouch('touchmove', [[300, 175], [500, 175]]);
    h.dispatchTouch('touchmove', [[240, 145], [440, 145]]);
    assert.ok(h.zoom.frame.left < frameLeftBeforePan);
    assert.equal(h.sent.filter((e) => e.type === 'wheel').length, 0);
    h.dispatchTouch('touchend', [[240, 145]]);
    h.dispatchTouch('touchend', []);
    assert.equal(h.pointerEvents.length, 0);

    // Quick 2-finger stationary tap (<400ms) triggers right-click at 2-finger midpoint
    h.sent.length = 0;
    h.pointerEvents.length = 0;
    h.dispatchTouch('touchstart', [[360, 200]]);
    clock.advance(25);
    h.dispatchTouch('touchstart', [[360, 200], [440, 200]]);
    clock.advance(120);
    h.dispatchTouch('touchend', [[360, 200]]);
    h.dispatchTouch('touchend', []);
    assert.deepEqual(h.sent.map((e) => [e.type, e.action]), [
      ['touch', 'down'],
      ['touch', 'cancel'],
    ]);
    assert.deepEqual(h.pointerEvents.map((e) => [e.action, e.button]), [
      ['down', 2],
      ['up', 2],
    ]);

    // Prolonged 2-finger stationary hold (>=400ms) does NOT trigger accidental right-click
    h.pointerEvents.length = 0;
    h.dispatchTouch('touchstart', [[360, 200], [440, 200]]);
    clock.advance(450);
    h.dispatchTouch('touchend', []);
    assert.equal(h.pointerEvents.length, 0);
  } finally {
    clock.restore();
  }
});
