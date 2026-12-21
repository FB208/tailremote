import { installTransfer } from '../web/transfer.js';

export function deferred() {
  let resolve, reject;
  const promise = new Promise((res, rej) => {
    resolve = res;
    reject = rej;
  });
  return { promise, resolve, reject };
}

export async function flushMicrotasks(turns = 8) {
  for (let i = 0; i < turns; i++) {
    await Promise.resolve();
  }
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

function makeElement(id = '', { onFocus, onRemove } = {}) {
  const listeners = new Map();
  const children = [];
  const el = {
    id,
    tagName: id.toUpperCase(),
    hidden: true,
    textContent: '',
    value: '',
    onclick: null,
    offsetWidth: 0,
    offsetHeight: 0,
    style: {},
    dataset: {},
    attributes: {},
    children,
    parentNode: null,
    selected: false,
    selectionRange: null,
    focusCount: 0,
    classList: makeClassList(),
    setAttribute(k, v) { el.attributes[k] = v; },
    getAttribute(k) { return el.attributes[k] ?? null; },
    querySelectorAll: () => [],
    closest: () => null,
    append(...nodes) {
      for (const n of nodes) {
        if (!n) continue;
        n.parentNode = el;
        children.push(n);
      }
    },
    insertBefore(node, ref) {
      if (!node) return node;
      node.parentNode = el;
      const idx = ref ? children.indexOf(ref) : -1;
      if (idx === -1) children.push(node);
      else children.splice(idx, 0, node);
      return node;
    },
    contains(target) {
      if (!target) return false;
      if (target === el) return true;
      return children.some((c) => c === target || c.contains?.(target));
    },
    click() {},
    remove() {
      if (el.parentNode?.children) {
        const idx = el.parentNode.children.indexOf(el);
        if (idx !== -1) el.parentNode.children.splice(idx, 1);
      }
      el.parentNode = null;
      onRemove?.(el);
    },
    replaceChildren() { children.length = 0; },
    focus() {
      el.focusCount++;
      onFocus?.(el);
    },
    select() { el.selected = true; },
    setSelectionRange(start, end) { el.selectionRange = [start, end]; },
    addEventListener(type, fn) {
      if (!listeners.has(type)) listeners.set(type, new Set());
      listeners.get(type).add(fn);
    },
    removeEventListener(type, fn) {
      listeners.get(type)?.delete(fn);
    },
    dispatchEvent(type, ev = {}) {
      const event = { preventDefault() {}, ...ev };
      for (const fn of listeners.get(type) ?? []) fn(event);
      return event;
    },
  };
  return el;
}

export function createFakeClock() {
  let now = 1000;
  let nextId = 1;
  const timers = new Map();
  const origSetTimeout = globalThis.setTimeout;
  const origClearTimeout = globalThis.clearTimeout;
  const origPerf = globalThis.performance;

  globalThis.performance = { now: () => now };
  globalThis.setTimeout = (fn, delay = 0) => {
    const id = nextId++;
    timers.set(id, { fn, runAt: now + Math.max(0, Number(delay) || 0) });
    return id;
  };
  globalThis.clearTimeout = (id) => {
    timers.delete(id);
  };

  async function advance(ms) {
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
      await flushMicrotasks();
    }
    now = target;
    await flushMicrotasks();
  }

  function restore() {
    timers.clear();
    globalThis.setTimeout = origSetTimeout;
    globalThis.clearTimeout = origClearTimeout;
    globalThis.performance = origPerf;
  }

  return { advance, restore };
}

export function createClipboardHarness({ session = { id: 'sess-A' }, clipboard = 'default', execCommand = null } = {}) {
  const windowListeners = new Map();
  const docListeners = new Map();
  const stageListeners = new Map();
  const add = (map, type, fn) => {
    if (!map.has(type)) map.set(type, new Set());
    map.get(type).add(fn);
  };
  const emit = (map, type, ev = {}) => {
    for (const fn of map.get(type) ?? []) fn(ev);
  };

  let activeElement = null;
  let body = null;
  const setActive = (el) => { activeElement = el; };
  const handleRemove = (el) => { if (activeElement === el) activeElement = body; };
  const makeEl = (id) => makeElement(id, { onFocus: setActive, onRemove: handleRemove });

  const els = new Map([
    ['transferToast', makeEl('transferToast')],
    ['transferToastText', makeEl('transferToastText')],
    ['transferToastAction', makeEl('transferToastAction')],
    ['transferToastDismiss', makeEl('transferToastDismiss')],
    ['transferQueue', makeEl('transferQueue')],
    ['transferQueueTitle', makeEl('transferQueueTitle')],
    ['transferQueueList', makeEl('transferQueueList')],
    ['transferQueueToggle', makeEl('transferQueueToggle')],
    ['dropDock', makeEl('dropDock')],
    ['dropCursorBadge', makeEl('dropCursorBadge')],
    ['dropCursorLabel', makeEl('dropCursorLabel')],
  ]);
  els.get('transferToast').append(
    els.get('transferToastText'),
    els.get('transferToastAction'),
    els.get('transferToastDismiss'),
  );

  let focused = true;
  let docHidden = false;
  let currentSession = session;
  body = makeEl('body');
  const execCalls = [];
  let execCommandHandler = execCommand;

  globalThis.window = {
    innerWidth: 1280,
    innerHeight: 720,
    addEventListener: (type, fn) => add(windowListeners, type, fn),
    removeEventListener() {},
  };
  globalThis.document = {
    get hidden() { return docHidden; },
    get activeElement() { return activeElement; },
    set activeElement(v) { activeElement = v; },
    hasFocus: () => focused,
    getElementById: (id) => els.get(id) || null,
    addEventListener: (type, fn) => add(docListeners, type, fn),
    removeEventListener() {},
    createElement: (tag) => makeEl(tag),
    createDocumentFragment: () => makeEl('frag'),
    body,
    execCommand: (cmd) => {
      const copied = activeElement?.value ?? '';
      execCalls.push({ cmd, text: copied });
      if (typeof execCommandHandler === 'function') return execCommandHandler(cmd, copied);
      return false;
    },
  };
  globalThis.requestAnimationFrame = (cb) => setTimeout(cb, 0);

  let localText = '';
  let localItems = null;
  const writeCalls = [];
  const writeItemCalls = [];
  let writeHandler = async (text) => {
    localText = text;
  };
  let writeItemsHandler = async () => {};

  globalThis.ClipboardItem = class MockClipboardItem {
    constructor(items) {
      this.items = items;
      this.types = Object.keys(items || {});
    }
    async getType(type) {
      return this.items[type];
    }
  };

  const defaultClipboard = {
    async read() {
      if (localItems !== null) return localItems;
      return [];
    },
    async readText() {
      return localText;
    },
    async writeText(text) {
      writeCalls.push(text);
      return writeHandler(text);
    },
    async write(items) {
      writeItemCalls.push(items);
      return writeItemsHandler(items);
    },
  };
  const navigatorValue = clipboard === null ? {} : { clipboard: clipboard === 'default' ? defaultClipboard : clipboard };
  Object.defineProperty(globalThis, 'navigator', {
    configurable: true,
    value: navigatorValue,
  });

  const fetchCalls = [];
  let fetchHandler = async (url, init) => {
    const body = init?.body ? JSON.parse(init.body) : undefined;
    return {
      ok: true,
      status: 200,
      async text() {
        return JSON.stringify(init?.method === 'GET' ? { text: '' } : {});
      },
      _parsed: body,
    };
  };

  globalThis.fetch = async (url, init = {}) => {
    const record = {
      url,
      method: init.method || 'GET',
      body: init.body ? JSON.parse(init.body) : undefined,
      signal: init.signal,
    };
    fetchCalls.push(record);
    return fetchHandler(url, init, record);
  };

  const xhrCalls = [];
  let xhrHandler = null;
  globalThis.XMLHttpRequest = class MockXHR {
    constructor() {
      this.headers = {};
      this.upload = {};
      this.status = 200;
      this.responseText = '';
    }
    open(method, url) {
      this.method = method;
      this.url = url;
    }
    setRequestHeader(k, v) {
      this.headers[k] = v;
    }
    send(body) {
      const record = { method: this.method, url: this.url, headers: { ...this.headers }, body };
      xhrCalls.push(record);
      const name = decodeURIComponent(this.headers['X-Filename'] || 'file');
      const tid = this.headers['X-Transfer-Id'] || 'tr-mock';
      const complete = () => {
        this.status = 200;
        this.responseText = JSON.stringify({ name, path: `${tid}/${name}` });
        this.onload?.();
      };
      if (xhrHandler) {
        xhrHandler(record, complete, this);
      } else {
        queueMicrotask(complete);
      }
    }
    abort() {
      queueMicrotask(() => this.onabort?.());
    }
  };

  const stage = makeEl('stage');
  stage.addEventListener = (type, fn) => add(stageListeners, type, fn);
  stage.removeEventListener = () => {};
  const transfer = installTransfer({
    stage,
    zoom: { frame: { left: 0, top: 0, width: 1280, height: 720 } },
    getCurrent: () => currentSession,
    getDisplay: () => ({ id: 'display-1' }),
    getHostName: () => 'TestHost',
    restoreStageFocus: (expectedEl) => {
      if (globalThis.document.getElementById('panel')?.open || globalThis.document.getElementById('connection')?.hidden === false) return;
      const active = globalThis.document.activeElement;
      if (!active || active === body || active === globalThis.document.documentElement ||
        (expectedEl && (active === expectedEl || expectedEl.contains?.(active)))) {
        stage.focus({ preventScroll: true });
      }
    },
  });

  return {
    transfer,
    stage,
    els,
    fetchCalls,
    xhrCalls,
    writeCalls,
    writeItemCalls,
    execCalls,
    setExecCommand(fn) { execCommandHandler = fn; },
    setLocalText(t) { localText = t; localItems = null; },
    setLocalItems(items) { localItems = items; },
    setWriteHandler(fn) { writeHandler = fn; },
    setWriteItemsHandler(fn) { writeItemsHandler = fn; },
    setFetchHandler(fn) { fetchHandler = fn; },
    setXhrHandler(fn) { xhrHandler = fn; },
    setSession(s) { currentSession = s; },
    setFocused(v) { focused = v; },
    emitWindow(type, ev = {}) { emit(windowListeners, type, ev); },
    emitStage(type, ev = {}) { emit(stageListeners, type, ev); },
    blur() {
      focused = false;
      emit(windowListeners, 'blur');
    },
    hide() {
      docHidden = true;
      emit(docListeners, 'visibilitychange');
    },
    show() {
      docHidden = false;
      focused = true;
      emit(docListeners, 'visibilitychange');
    },
  };
}
