import { installInput } from '../web/input.js';

export const APPLE_NAV = {
  platform: 'MacIntel',
  userAgent: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15',
};

export function createInputHarness(extraOpts = {}) {
  const { nav, ...inputOpts } = extraOpts;
  if (nav !== undefined) {
    Object.defineProperty(globalThis, 'navigator', { value: nav, configurable: true });
  }
  const stageListeners = new Map();
  const windowListeners = new Map();
  const add = (map, type, fn) => {
    if (!map.has(type)) map.set(type, new Set());
    map.get(type).add(fn);
  };
  const emit = (map, type, event) => {
    for (const fn of map.get(type) ?? []) fn(event);
  };

  const body = { tagName: 'BODY' };
  const documentElement = { tagName: 'HTML' };
  const connection = { id: 'connection', hidden: true };
  const panel = { id: 'panel', open: false };
  const elements = new Map([
    ['connection', connection],
    ['panel', panel],
  ]);

  const children = [];
  let stage;
  let stageFocusCount = 0;

  globalThis.window = {
    innerWidth: 1280,
    innerHeight: 720,
    addEventListener: (type, fn) => add(windowListeners, type, fn),
    removeEventListener() {},
  };
  globalThis.document = {
    hidden: false,
    body,
    documentElement,
    activeElement: null,
    getElementById: (id) => elements.get(id) ?? null,
    addEventListener() {},
    removeEventListener() {},
    createElement() {
      const elListeners = new Map();
      const el = {
        style: {},
        textContent: '',
        setAttribute() {},
        addEventListener: (type, fn) => add(elListeners, type, fn),
        dispatchEvent: (type, ev = {}) => emit(elListeners, type, ev),
        focus() {
          const prev = globalThis.document.activeElement;
          globalThis.document.activeElement = el;
          if (prev === stage) emit(stageListeners, 'blur');
        },
      };
      return el;
    },
  };
  globalThis.requestAnimationFrame = (cb) => setTimeout(cb, 0);
  globalThis.cancelAnimationFrame = (id) => clearTimeout(id);

  stage = {
    id: 'stage',
    style: {},
    children,
    classList: { toggle() {}, add() {}, remove() {} },
    addEventListener: (type, fn) => add(stageListeners, type, fn),
    removeEventListener() {},
    setPointerCapture() {},
    releasePointerCapture() {},
    hasPointerCapture: () => false,
    focus() {
      stageFocusCount++;
      globalThis.document.activeElement = stage;
    },
    append(...nodes) { children.push(...nodes); },
    contains: (node) => node === stage || children.includes(node),
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 1280, height: 720 }),
  };
  elements.set('stage', stage);
  globalThis.document.activeElement = stage;

  const sent = [];
  const input = installInput({
    stage,
    zoom: {
      frame: { left: 0, top: 0, width: 1280, height: 720 },
      viewport: { left: 0, top: 0, right: 1280, bottom: 720, width: 1280, height: 720 },
      scale: 1,
      isZoomed: false,
      view: { scale: 1, frame: { left: 0, top: 0, width: 1280, height: 720 } },
      clientToRemote: () => ({ x: 0.5, y: 0.5 }),
      clientToFrame: () => ({ x: 0.5, y: 0.5 }),
    },
    touchViewer: false,
    touchCursor: null,
    softKeyboard: { addEventListener() {}, focus() {}, blur() {}, value: '' },
    send: (msg) => sent.push(msg),
    mode: () => 'direct',
    ...inputOpts,
  });

  function makeKeyEvent(type, props) {
    let prevented = false;
    const event = {
      type,
      target: stage,
      code: '',
      key: '',
      keyCode: 0,
      isComposing: false,
      repeat: false,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      defaultPrevented: false,
      preventDefault() {
        prevented = true;
        event.defaultPrevented = true;
      },
      ...props,
    };
    return { event, get prevented() { return prevented; } };
  }

  function makePointerEvent(type, props = {}) {
    let prevented = false;
    const event = {
      type,
      target: stage,
      clientX: 640,
      clientY: 360,
      button: 0,
      detail: 1,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      preventDefault() { prevented = true; },
      ...props,
    };
    return { event, get prevented() { return prevented; } };
  }

  function dispatchStageKey(type, props) {
    const ev = makeKeyEvent(type, props);
    emit(stageListeners, type, ev.event);
    return ev;
  }

  function dispatchWindowKey(type, props = {}) {
    const ev = makeKeyEvent(type, { target: body, ...props });
    emit(windowListeners, type, ev.event);
    return ev;
  }

  function dispatchPaste(text = '') {
    if (globalThis.document.activeElement !== inputOpts.softKeyboard) {
      globalThis.document.activeElement = stage;
    }
    emit(windowListeners, 'paste', {
      preventDefault() {},
      clipboardData: {
        files: [],
        items: text ? [{ kind: 'string', type: 'text/plain' }] : [],
        types: text ? ['text/plain'] : [],
        getData: (type) => (type === 'text/plain' ? text : ''),
      },
    });
  }

  function dispatchStage(type, props = {}) {
    const ev = makePointerEvent(type, props);
    emit(stageListeners, type, ev.event);
    return { prevented: ev.prevented };
  }

  function dispatchWindow(type, props = {}) {
    const ev = makePointerEvent(type, props);
    emit(windowListeners, type, ev.event);
    return { prevented: ev.prevented };
  }

  return {
    input,
    sent,
    stage,
    body,
    connection,
    panel,
    elements,
    get stageFocusCount() { return stageFocusCount; },
    dispatchKey: dispatchStageKey,
    dispatchStageKey,
    dispatchWindowKey,
    dispatchPaste,
    dispatchStage,
    dispatchWindow,
  };
}
