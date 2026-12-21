import test from 'node:test';
import assert from 'node:assert/strict';
import { installMobileUI } from '../web/mobile-ui.js';
import { installPanels } from '../web/panels.js';
import { createClipboardHarness } from './clipboard-harness.mjs';
import { APPLE_NAV, createInputHarness } from './input-harness.mjs';

const createHarness = (extraOpts = {}) => createInputHarness({ nav: APPLE_NAV, ...extraOpts });

const keyFrames = (sent) =>
  sent.filter((m) => m.type === 'key').map(({ action, code, modifiers, repeat }) => ({
    action,
    code,
    modifiers,
    repeat,
  }));

test('repeated Cmd+ArrowRight and Cmd+Enter with omitted keyup emit balanced releases on Meta up', () => {
  const { sent, dispatchStageKey } = createHarness();
  for (const code of ['ArrowRight', 'ArrowRight', 'Enter']) {
    dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
    dispatchStageKey('keydown', { code, metaKey: true });
    dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });
  }
  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'Enter', modifiers: 8, repeat: false },
    { action: 'up', code: 'Enter', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});

test('repeated and chained shortcuts while keeping MetaLeft held flush prior orphan before next down', () => {
  const { sent, dispatchStageKey } = createHarness();
  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowLeft', metaKey: true });
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowLeft', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowLeft', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});

test('genuine held-key repeats do not synthesize spurious keyup frames', () => {
  const { sent, dispatchStageKey } = createHarness();
  dispatchStageKey('keydown', { code: 'ArrowRight' });
  dispatchStageKey('keydown', { code: 'ArrowRight', repeat: true });
  dispatchStageKey('keyup', { code: 'ArrowRight' });

  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', metaKey: true, repeat: true });
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'ArrowRight', modifiers: 0, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 0, repeat: true },
    { action: 'up', code: 'ArrowRight', modifiers: 0, repeat: false },
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: true },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});

test('desktop rollover late keyup after Meta release does not emit duplicate wire keyup', () => {
  const { sent, dispatchStageKey } = createHarness();
  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', metaKey: true });
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });
  dispatchStageKey('keyup', { code: 'ArrowRight', metaKey: false });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});

test('both Meta keys held only flush orphan shortcut key when the final Meta key releases', () => {
  const { sent, dispatchStageKey } = createHarness();
  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'MetaRight', metaKey: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', metaKey: true });
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keyup', { code: 'MetaRight', metaKey: false });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'MetaRight', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaRight', modifiers: 0, repeat: false },
  ]);
});

test('co-held modifiers and pre-Meta keys (including repeats under Meta) stay held across Meta release', () => {
  const { sent, dispatchStageKey } = createHarness();
  dispatchStageKey('keydown', { code: 'ShiftLeft', shiftKey: true });
  dispatchStageKey('keydown', { code: 'KeyW', shiftKey: true });
  dispatchStageKey('keydown', { code: 'MetaLeft', shiftKey: true, metaKey: true });
  dispatchStageKey('keydown', { code: 'KeyW', shiftKey: true, metaKey: true, repeat: true });
  dispatchStageKey('keydown', { code: 'ArrowRight', shiftKey: true, metaKey: true });
  dispatchStageKey('keyup', { code: 'MetaLeft', shiftKey: true, metaKey: false });
  dispatchStageKey('keyup', { code: 'KeyW', shiftKey: true });
  dispatchStageKey('keyup', { code: 'ShiftLeft', shiftKey: false });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'ShiftLeft', modifiers: 1, repeat: false },
    { action: 'down', code: 'KeyW', modifiers: 1, repeat: false },
    { action: 'down', code: 'MetaLeft', modifiers: 9, repeat: false },
    { action: 'down', code: 'KeyW', modifiers: 9, repeat: true },
    { action: 'down', code: 'ArrowRight', modifiers: 9, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 9, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 1, repeat: false },
    { action: 'up', code: 'KeyW', modifiers: 1, repeat: false },
    { action: 'up', code: 'ShiftLeft', modifiers: 0, repeat: false },
  ]);
});

test('async Cmd+V paste with omitted KeyV keyup releases KeyV before MetaLeft on success and cancel', async () => {
  let allowPaste = true;
  let resolveGate;
  const { sent, dispatchStageKey, dispatchPaste } = createHarness({
    onBeforePaste: () => new Promise((resolve) => {
      resolveGate = () => resolve(allowPaste);
    }),
  });

  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'KeyV', metaKey: true });
  dispatchPaste();
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });
  await new Promise((r) => setTimeout(r, 5));
  resolveGate();
  await new Promise((r) => setTimeout(r, 20));

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'KeyV', modifiers: 8, repeat: false },
    { action: 'up', code: 'KeyV', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);

  sent.length = 0;
  allowPaste = false;
  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'KeyV', metaKey: true });
  dispatchPaste();
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });
  await new Promise((r) => setTimeout(r, 5));
  resolveGate();
  await new Promise((r) => setTimeout(r, 20));

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});

test('latched soft MetaLeft does not interfere with keyCombo or regular hardware keys', () => {
  const { input, sent, dispatchStageKey } = createHarness();
  input.toggleModifier('MetaLeft');
  input.keyCombo('MetaLeft', 'ArrowRight');
  dispatchStageKey('keydown', { code: 'KeyA' });
  dispatchStageKey('keyup', { code: 'KeyA' });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'ArrowRight', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
    { action: 'down', code: 'KeyA', modifiers: 0, repeat: false },
    { action: 'up', code: 'KeyA', modifiers: 0, repeat: false },
  ]);
});

test('unclaimed-focus window fallback refocuses stage and blocks overlays or focused controls', () => {
  const h = createHarness();
  globalThis.document.activeElement = h.body;

  // Unclaimed focus on body while connected -> focuses stage and forwards shortcut.
  h.dispatchWindowKey('keydown', { code: 'MetaLeft', metaKey: true });
  assert.equal(globalThis.document.activeElement, h.stage);
  assert.equal(h.stageFocusCount, 1);

  // Events targeting stage or its child (pasteCatcher) are never double-handled by window fallback.
  h.dispatchWindowKey('keydown', { target: h.stage, code: 'ArrowRight', metaKey: true });
  assert.equal(keyFrames(h.sent).length, 1);

  // Blocked when connection overlay is visible.
  globalThis.document.activeElement = h.body;
  h.connection.hidden = false;
  h.dispatchWindowKey('keydown', { code: 'KeyA' });
  assert.equal(globalThis.document.activeElement, h.body);
  h.connection.hidden = true;

  // Blocked when settings panel is open.
  h.panel.open = true;
  h.dispatchWindowKey('keydown', { code: 'KeyB' });
  assert.equal(globalThis.document.activeElement, h.body);
  h.panel.open = false;

  // Blocked when a button or input holds focus.
  const button = { tagName: 'BUTTON' };
  globalThis.document.activeElement = button;
  h.dispatchWindowKey('keydown', { target: button, code: 'Space' });
  assert.equal(globalThis.document.activeElement, button);
  assert.equal(keyFrames(h.sent).length, 1);
});

test('mobile UI mouseButton and keyBar hideBtn restore stage focus only when overlays are closed', () => {
  let stageFocuses = 0;
  const stage = { focus() { stageFocuses++; } };
  const panel = { open: false };
  const connection = { hidden: true };
  const mouseButton = { setAttribute() {}, onclick: null };
  const keyBar = {
    hidden: true,
    innerHTML: '',
    style: { setProperty() {} },
    children: [],
    replaceChildren(...nodes) { this.children = [...nodes]; },
    append(...nodes) { this.children.push(...nodes); },
  };
  const softListeners = new Map();
  const softKeyboard = {
    addEventListener(type, fn) { softListeners.set(type, fn); },
  };
  const mouseDock = {
    hidden: false,
    classList: { toggle() {}, remove() {}, add() {} },
    style: { setProperty() {} },
    querySelectorAll: () => [],
  };
  const byId = { stage, panel, connection, keyBar, softKeyboard, mouseDock, mouseButton };
  globalThis.document = {
    getElementById: (id) => byId[id] ?? null,
    createElement(tag) {
      return {
        tagName: tag.toUpperCase(),
        className: '',
        textContent: '',
        type: '',
        children: [],
        classList: { toggle() {}, add() {}, remove() {} },
        setAttribute() {},
        addEventListener() {},
        append(...nodes) { this.children.push(...nodes); },
      };
    },
  };
  globalThis.window = { innerWidth: 1024, innerHeight: 768, addEventListener() {}, scrollTo() {} };

  const prefs = { touch: 'direct' };
  installMobileUI({
    touchViewer: true,
    input: {
      isSoftKeyboardOpen: () => false,
      closeSoftKeyboard() {},
      showCursor() {},
      syncCursor() {},
      hasModifier: () => false,
      toggleModifier() {},
      keyTap() {},
      keyCombo() {},
      mouseButtonDown() {},
      mouseButtonUp() {},
      dragTrackpad() {},
      scroll() {},
    },
    zoom: { setKeyboardInset() {} },
    getPrefs: () => prefs,
    getHost: () => ({ platform: 'linux' }),
    save() {},
    closePanel() {},
    restoreStageFocus: () => {
      if (!panel.open && connection.hidden) stage.focus({ preventScroll: true });
    },
  });

  mouseButton.onclick();
  assert.equal(stageFocuses, 1);

  panel.open = true;
  mouseButton.onclick();
  assert.equal(stageFocuses, 1);
  panel.open = false;

  const origSetTimeout = globalThis.setTimeout;
  globalThis.setTimeout = () => 0;
  try {
    softListeners.get('focus')();
    const botRow = keyBar.children[1];
    const hideBtn = botRow.children[botRow.children.length - 1];
    hideBtn.onclick();
    assert.equal(stageFocuses, 2);
  } finally {
    globalThis.setTimeout = origSetTimeout;
  }
});

test('non-Apple clients preserve overlapping keys held under Meta without synthetic keyup', () => {
  const { sent, dispatchStageKey } = createHarness({
    nav: { platform: 'Win32', userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)' },
  });
  dispatchStageKey('keydown', { code: 'MetaLeft', metaKey: true });
  dispatchStageKey('keydown', { code: 'KeyA', metaKey: true });
  dispatchStageKey('keydown', { code: 'KeyB', metaKey: true });
  dispatchStageKey('keyup', { code: 'KeyA', metaKey: true });
  dispatchStageKey('keyup', { code: 'KeyB', metaKey: true });
  dispatchStageKey('keyup', { code: 'MetaLeft', metaKey: false });

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'KeyA', modifiers: 8, repeat: false },
    { action: 'down', code: 'KeyB', modifiers: 8, repeat: false },
    { action: 'up', code: 'KeyA', modifiers: 8, repeat: false },
    { action: 'up', code: 'KeyB', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});

test('dismissing a transfer toast restores stage focus only when connection and panel overlays are closed', () => {
  const h = createClipboardHarness();
  const connection = { id: 'connection', hidden: false };
  const panel = { id: 'panel', open: false };
  const origGet = globalThis.document.getElementById;
  globalThis.document.getElementById = (id) => {
    if (id === 'connection') return connection;
    if (id === 'panel') return panel;
    return origGet(id);
  };
  const dismiss = origGet('transferToastDismiss');

  // Connection overlay visible -> must NOT focus stage.
  dismiss.focus();
  dismiss.onclick();
  assert.notEqual(globalThis.document.activeElement, h.stage);

  // Settings panel open -> must NOT focus stage.
  connection.hidden = true;
  panel.open = true;
  dismiss.focus();
  dismiss.onclick();
  assert.notEqual(globalThis.document.activeElement, h.stage);

  // Connected and panel closed -> restores stage focus.
  panel.open = false;
  dismiss.focus();
  dismiss.onclick();
  assert.equal(globalThis.document.activeElement, h.stage);
});

test('closing settings panel delegates focus restoration and does not steal focus while #connection is visible', () => {
  const panelListeners = new Map();
  let stageFocuses = 0;
  const authToken = { id: 'authToken' };
  const stage = {
    focus() {
      stageFocuses++;
      globalThis.document.activeElement = stage;
    },
  };
  const connection = { id: 'connection', hidden: false };
  const panel = {
    open: true,
    dataset: {},
    setAttribute() {},
    show() { this.open = true; },
    close() {
      this.open = false;
      panelListeners.get('close')?.();
    },
    addEventListener(type, fn) { panelListeners.set(type, fn); },
    contains: () => false,
  };
  const noopBtn = { setAttribute() {}, hidden: false, dataset: {}, style: { setProperty() {} } };
  const byId = {
    panel,
    connection,
    panelContent: { replaceChildren() {} },
    updateButton: { ...noopBtn },
    displayButton: { ...noopBtn },
    qualityButton: { ...noopBtn },
    fileButton: { ...noopBtn },
  };
  globalThis.document = {
    body: { tagName: 'BODY' },
    documentElement: { tagName: 'HTML' },
    activeElement: authToken,
    getElementById: (id) => byId[id] ?? null,
    addEventListener() {},
  };

  const restoreStageFocus = (expectedEl) => {
    if (panel.open || !connection.hidden) return;
    const active = globalThis.document.activeElement;
    if (!active || active === globalThis.document.body || active === globalThis.document.documentElement ||
      (expectedEl && (active === expectedEl || expectedEl.contains?.(active)))) {
      stage.focus({ preventScroll: true });
    }
  };

  const panels = installPanels({
    panel,
    toolbar: { contains: () => false },
    zoom: {},
    touchViewer: false,
    input: { releaseAll() {} },
    getHost: () => ({}),
    setHost() {},
    getDisplay: () => ({ id: 'd1' }),
    setDisplay() {},
    getPrefs: () => ({}),
    getCurrent: () => null,
    save() {},
    streamMode: () => ({ fps: 60 }),
    codecName: (c) => c,
    selectDisplay() {},
    beginSelection: () => 1,
    getSelectionGeneration: () => 1,
    isSelectionCurrent: () => true,
    connect() {},
    load() {},
    refreshBadges() {},
    refreshHud() {},
    scheduleHide() {},
    clearHideTimer() {},
    onHostUpdate() {},
    restoreStageFocus,
  });

  // Closing panel while #connection is visible must NOT steal focus from #authToken.
  panels.closePanel();
  assert.equal(stageFocuses, 0);
  assert.equal(globalThis.document.activeElement, authToken);

  // Closing panel while connected restores focus to stage.
  connection.hidden = true;
  panel.open = true;
  globalThis.document.activeElement = globalThis.document.body;
  panels.closePanel();
  assert.equal(stageFocuses, 1);
  assert.equal(globalThis.document.activeElement, stage);
});

test('Windows host forwards HangulMode as Lang1 across Lang1, AltRight, degraded keyup, and empty code', () => {
  const winNav = { platform: 'Win32', userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)' };
  const { sent, input, dispatchStageKey, dispatchWindowKey } = createHarness({
    nav: winNav,
    getHost: () => ({ platform: 'windows' }),
  });

  // Direct Lang1 + HangulMode
  const d1 = dispatchStageKey('keydown', { code: 'Lang1', key: 'HangulMode' });
  const u1 = dispatchStageKey('keyup', { code: 'Lang1', key: 'HangulMode' });
  assert.equal(d1.prevented, true);
  assert.equal(u1.prevented, true);

  // AltRight + HangulMode with repeat and degraded keyup (key: 'Alt')
  dispatchStageKey('keydown', { code: 'AltRight', key: 'HangulMode' });
  dispatchStageKey('keydown', { code: 'AltRight', key: 'Process', repeat: true });
  dispatchStageKey('keyup', { code: 'AltRight', key: 'Alt' });

  // AltRight + HangulMode cleared by releaseAll() followed by late degraded keyup
  dispatchStageKey('keydown', { code: 'AltRight', key: 'HangulMode' });
  input.releaseAll();
  dispatchStageKey('keyup', { code: 'AltRight', key: 'Alt' });

  // Omitted keyup on AltRight + HangulMode followed by ordinary AltRight
  dispatchStageKey('keydown', { code: 'AltRight', key: 'HangulMode' });
  dispatchStageKey('keydown', { code: 'AltRight', key: 'Alt', altKey: true });
  dispatchStageKey('keyup', { code: 'AltRight', key: 'Alt', altKey: false });

  // Empty and Unidentified codes with repeat + degraded keyup on both stage and window fallback handlers,
  // including interleaved unrelated missing-code events and location-preserving repeats.
  for (const emptyCode of ['', 'Unidentified']) {
    dispatchStageKey('keydown', { code: emptyCode, key: 'HangulMode', keyCode: 21, location: 2 });
    dispatchStageKey('keydown', { code: emptyCode, key: 'AudioVolumeUp', keyCode: 175, repeat: true });
    dispatchStageKey('keyup', { code: emptyCode, key: 'AudioVolumeUp', keyCode: 175 });
    dispatchStageKey('keyup', { code: emptyCode, key: 'Unidentified', keyCode: 175 });
    dispatchStageKey('keydown', { code: emptyCode, key: 'Process', keyCode: 229, location: 0, repeat: true });
    dispatchStageKey('keydown', { code: emptyCode, key: 'Alt', keyCode: 18, location: 1, repeat: true });
    dispatchStageKey('keyup', { code: emptyCode, key: 'Alt', keyCode: 18, location: 1 });
    dispatchStageKey('keyup', { code: emptyCode, key: 'Alt', keyCode: 18, location: 2 });

    globalThis.document.activeElement = globalThis.document.body;
    dispatchWindowKey('keydown', { code: emptyCode, key: 'HangulMode', keyCode: 21, location: 2 });
    globalThis.document.activeElement = globalThis.document.body;
    dispatchWindowKey('keydown', { code: emptyCode, key: 'AudioVolumeUp', keyCode: 175, repeat: true });
    assert.equal(globalThis.document.activeElement, globalThis.document.body);
    dispatchWindowKey('keyup', { code: emptyCode, key: 'AudioVolumeUp', keyCode: 175 });
    dispatchWindowKey('keydown', { code: emptyCode, key: 'Process', keyCode: 229, location: 0, repeat: true });
    globalThis.document.activeElement = globalThis.document.body;
    dispatchWindowKey('keydown', { code: emptyCode, key: 'Alt', keyCode: 18, location: 1, repeat: true });
    assert.equal(globalThis.document.activeElement, globalThis.document.body);
    dispatchWindowKey('keyup', { code: emptyCode, key: 'Alt', keyCode: 18, location: 1 });
    dispatchWindowKey('keyup', { code: emptyCode, key: 'Alt', keyCode: 18, location: 2 });
  }

  assert.deepEqual(keyFrames(sent), [
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: true },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'AltRight', modifiers: 4, repeat: false },
    { action: 'up', code: 'AltRight', modifiers: 0, repeat: false },
    // '' via stage + window
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: true },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: true },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    // 'Unidentified' via stage + window
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: true },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: true },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
  ]);
});

test('ordinary AltRight/AltGr on Windows and HangulMode on non-Windows hosts remain unchanged', () => {
  const winNav = { platform: 'Win32', userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)' };
  const win = createHarness({
    nav: winNav,
    getHost: () => ({ platform: 'windows' }),
  });
  win.dispatchStageKey('keydown', { code: 'AltRight', key: 'Alt', altKey: true });
  win.dispatchStageKey('keyup', { code: 'AltRight', key: 'Alt', altKey: false });
  win.dispatchStageKey('keydown', { code: 'AltRight', key: 'AltGraph', altKey: true, ctrlKey: true });
  win.dispatchStageKey('keyup', { code: 'AltRight', key: 'AltGraph', altKey: false, ctrlKey: false });

  assert.deepEqual(keyFrames(win.sent), [
    { action: 'down', code: 'AltRight', modifiers: 4, repeat: false },
    { action: 'up', code: 'AltRight', modifiers: 0, repeat: false },
    { action: 'down', code: 'AltRight', modifiers: 4, repeat: false },
    { action: 'up', code: 'AltRight', modifiers: 0, repeat: false },
  ]);

  const mac = createHarness({
    nav: winNav,
    getHost: () => ({ platform: 'macos' }),
  });
  mac.dispatchStageKey('keydown', { code: 'AltRight', key: 'HangulMode' });
  mac.dispatchStageKey('keyup', { code: 'AltRight', key: 'HangulMode' });
  mac.dispatchStageKey('keydown', { code: 'Lang1', key: 'HangulMode' });
  mac.dispatchStageKey('keyup', { code: 'Lang1', key: 'HangulMode' });

  assert.deepEqual(keyFrames(mac.sent), [
    { action: 'down', code: 'AltRight', modifiers: 4, repeat: false },
    { action: 'up', code: 'AltRight', modifiers: 0, repeat: false },
    { action: 'down', code: 'Lang1', modifiers: 0, repeat: false },
    { action: 'up', code: 'Lang1', modifiers: 0, repeat: false },
  ]);
});

test('Alt+Tab and Alt+Shift+Tab forward cleanly and releaseAll clears held keys without duplicate ups', () => {
  const winNav = { platform: 'Win32', userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)' };
  const h = createHarness({
    nav: winNav,
    getHost: () => ({ platform: 'windows' }),
  });

  const altDown = h.dispatchStageKey('keydown', { code: 'AltLeft', key: 'Alt', altKey: true });
  const tabDown = h.dispatchStageKey('keydown', { code: 'Tab', key: 'Tab', altKey: true });
  const tabUp = h.dispatchStageKey('keyup', { code: 'Tab', key: 'Tab', altKey: true });
  const shiftDown = h.dispatchStageKey('keydown', { code: 'ShiftLeft', key: 'Shift', altKey: true, shiftKey: true });
  const shiftTabDown = h.dispatchStageKey('keydown', { code: 'Tab', key: 'Tab', altKey: true, shiftKey: true });
  const shiftTabUp = h.dispatchStageKey('keyup', { code: 'Tab', key: 'Tab', altKey: true, shiftKey: true });
  h.dispatchStageKey('keyup', { code: 'ShiftLeft', key: 'Shift', altKey: true, shiftKey: false });
  h.dispatchStageKey('keyup', { code: 'AltLeft', key: 'Alt', altKey: false });

  assert.equal(altDown.prevented, true);
  assert.equal(tabDown.prevented, true);
  assert.equal(tabUp.prevented, true);
  assert.equal(shiftDown.prevented, true);
  assert.equal(shiftTabDown.prevented, true);
  assert.equal(shiftTabUp.prevented, true);

  assert.deepEqual(keyFrames(h.sent), [
    { action: 'down', code: 'AltLeft', modifiers: 4, repeat: false },
    { action: 'down', code: 'Tab', modifiers: 4, repeat: false },
    { action: 'up', code: 'Tab', modifiers: 4, repeat: false },
    { action: 'down', code: 'ShiftLeft', modifiers: 5, repeat: false },
    { action: 'down', code: 'Tab', modifiers: 5, repeat: false },
    { action: 'up', code: 'Tab', modifiers: 5, repeat: false },
    { action: 'up', code: 'ShiftLeft', modifiers: 4, repeat: false },
    { action: 'up', code: 'AltLeft', modifiers: 0, repeat: false },
  ]);

  h.sent.length = 0;
  h.dispatchStageKey('keydown', { code: 'AltLeft', key: 'Alt', altKey: true });
  h.dispatchStageKey('keydown', { code: 'Escape', key: 'Escape', altKey: true });
  h.input.releaseAll();
  // Late keyup after fullscreen exit / releaseAll must not emit duplicate up frames.
  h.dispatchStageKey('keyup', { code: 'Escape', key: 'Escape', altKey: true });
  h.dispatchStageKey('keyup', { code: 'AltLeft', key: 'Alt', altKey: false });

  assert.deepEqual(keyFrames(h.sent), [
    { action: 'down', code: 'AltLeft', modifiers: 4, repeat: false },
    { action: 'down', code: 'Escape', modifiers: 4, repeat: false },
    { action: 'up', code: 'AltLeft', modifiers: 0, repeat: false },
    { action: 'up', code: 'Escape', modifiers: 0, repeat: false },
  ]);
});

test('desktop voiceInput mode keeps focus on softKeyboard, forwards hardware keys, emits voice text, and remaps Mac Cmd+V to Windows Ctrl+V', async () => {
  const skListeners = new Map();
  const softKeyboard = {
    value: '\u200b',
    addEventListener(type, fn) {
      if (!skListeners.has(type)) skListeners.set(type, new Set());
      skListeners.get(type).add(fn);
    },
    setSelectionRange() {},
    focus() {
      globalThis.document.activeElement = softKeyboard;
      for (const fn of skListeners.get('focus') ?? []) fn({});
    },
    blur() {},
  };
  const emitSK = (type, ev = {}) => {
    for (const fn of skListeners.get(type) ?? []) fn(ev);
  };
  let pastedPayload = null;
  const h = createHarness({
    nav: APPLE_NAV,
    softKeyboard,
    getHost: () => ({ platform: 'windows' }),
    getVoiceInput: () => true,
    onBeforePaste: async (ready) => {
      pastedPayload = await ready;
      return true;
    },
  });

  // Clicking remote canvas focuses softKeyboard instead of stage
  h.dispatchStage('mousedown', { button: 0, buttons: 1, clientX: 640, clientY: 360 });
  h.dispatchWindow('mouseup', { button: 0, buttons: 0, clientX: 640, clientY: 360 });
  assert.equal(globalThis.document.activeElement, softKeyboard);
  h.sent.length = 0;

  // Regular hardware keys on softKeyboard forward as scan codes
  let aPrevented = false;
  emitSK('keydown', { type: 'keydown', code: 'KeyA', key: 'a', isComposing: false, preventDefault() { aPrevented = true; } });
  emitSK('keyup', { type: 'keyup', code: 'KeyA', key: 'a', isComposing: false, preventDefault() {} });
  assert.equal(aPrevented, true);
  assert.deepEqual(keyFrames(h.sent), [
    { action: 'down', code: 'KeyA', modifiers: 0, repeat: false },
    { action: 'up', code: 'KeyA', modifiers: 0, repeat: false },
  ]);
  h.sent.length = 0;

  // Direct IME / voice dictation text injection emits type='text'
  emitSK('compositionstart');
  emitSK('keydown', { type: 'keydown', code: 'KeyN', key: 'Process', keyCode: 229, isComposing: true, preventDefault() { throw new Error('must not prevent IME keydown'); } });
  softKeyboard.value = '\u200b你好豆包';
  emitSK('compositionend');
  await new Promise((r) => setTimeout(r, 10));
  assert.deepEqual(h.sent, [{ type: 'text', text: '你好豆包' }]);
  h.sent.length = 0;

  // Mac Doubao simulated Cmd+V triggers native paste on softKeyboard and remaps to Windows Ctrl+V
  emitSK('keydown', { type: 'keydown', code: 'MetaLeft', key: 'Meta', metaKey: true, preventDefault() {} });
  emitSK('keydown', { type: 'keydown', code: 'KeyV', key: 'v', metaKey: true, preventDefault() {} });
  h.dispatchPaste('语音转出的长句子');
  emitSK('keyup', { type: 'keyup', code: 'MetaLeft', key: 'Meta', metaKey: false, preventDefault() {} });
  await new Promise((r) => setTimeout(r, 20));

  assert.deepEqual(pastedPayload, { kind: 'text', text: '语音转出的长句子' });
  assert.deepEqual(keyFrames(h.sent), [
    { action: 'down', code: 'MetaLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'ControlLeft', modifiers: 10, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 2, repeat: false },
    { action: 'down', code: 'KeyV', modifiers: 2, repeat: false },
    { action: 'up', code: 'KeyV', modifiers: 2, repeat: false },
    { action: 'up', code: 'ControlLeft', modifiers: 0, repeat: false },
  ]);
});

test('desktop voiceInput mode on Windows/Linux viewer remaps Ctrl+V to macOS Cmd+V when swapCtrlCmd is off', async () => {
  const skListeners = new Map();
  const softKeyboard = {
    value: '\u200b',
    addEventListener(type, fn) {
      if (!skListeners.has(type)) skListeners.set(type, new Set());
      skListeners.get(type).add(fn);
    },
    setSelectionRange() {},
    focus() {
      globalThis.document.activeElement = softKeyboard;
      for (const fn of skListeners.get('focus') ?? []) fn({});
    },
    blur() {},
  };
  const emitSK = (type, ev = {}) => {
    for (const fn of skListeners.get(type) ?? []) fn(ev);
  };
  let pastedPayload = null;
  const h = createHarness({
    nav: { platform: 'Win32', userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)' },
    softKeyboard,
    getHost: () => ({ platform: 'macos' }),
    getVoiceInput: () => true,
    onBeforePaste: async (ready) => {
      pastedPayload = await ready;
      return true;
    },
  });

  h.dispatchStage('mousedown', { button: 0, buttons: 1, clientX: 640, clientY: 360 });
  h.dispatchWindow('mouseup', { button: 0, buttons: 0, clientX: 640, clientY: 360 });
  h.sent.length = 0;

  emitSK('keydown', { type: 'keydown', code: 'ControlLeft', key: 'Control', ctrlKey: true, preventDefault() {} });
  emitSK('keydown', { type: 'keydown', code: 'KeyV', key: 'v', ctrlKey: true, preventDefault() {} });
  h.dispatchPaste('跨系统粘贴到Mac');
  emitSK('keyup', { type: 'keyup', code: 'ControlLeft', key: 'Control', ctrlKey: false, preventDefault() {} });
  await new Promise((r) => setTimeout(r, 20));

  assert.deepEqual(pastedPayload, { kind: 'text', text: '跨系统粘贴到Mac' });
  assert.deepEqual(keyFrames(h.sent), [
    { action: 'down', code: 'ControlLeft', modifiers: 2, repeat: false },
    { action: 'down', code: 'MetaLeft', modifiers: 10, repeat: false },
    { action: 'up', code: 'ControlLeft', modifiers: 8, repeat: false },
    { action: 'down', code: 'KeyV', modifiers: 8, repeat: false },
    { action: 'up', code: 'KeyV', modifiers: 8, repeat: false },
    { action: 'up', code: 'MetaLeft', modifiers: 0, repeat: false },
  ]);
});
