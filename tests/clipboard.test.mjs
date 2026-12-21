import test from 'node:test';
import assert from 'node:assert/strict';
import {
  createClipboardHarness,
  createFakeClock,
  deferred,
  flushMicrotasks,
} from './clipboard-harness.mjs';

test('cross-device text, rich HTML, and image/file clipboard sync paths', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();

    // Text sync
    h.setLocalText('hello remote');
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.fetchCalls.length, 1);
    assert.equal(h.fetchCalls[0].method, 'POST');
    assert.deepEqual(h.fetchCalls[0].body, { text: 'hello remote' });

    // Duplicate local text is deduplicated by lastLocalSig
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.fetchCalls.length, 1);

    // Rich HTML with media syncs html + text
    h.setLocalItems([
      {
        types: ['text/html', 'text/plain'],
        async getType(type) {
          if (type === 'text/html') return { text: async () => '<img src="data:image/png;base64,AA=="><b>Hi</b>' };
          return { text: async () => 'Hi' };
        },
      },
    ]);
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.fetchCalls.length, 2);
    assert.deepEqual(h.fetchCalls[1].body, {
      html: '<img src="data:image/png;base64,AA=="><b>Hi</b>',
      text: 'Hi',
    });

    // Image clipboard item uploads via XHR then commits files array to /api/clipboard
    const pngBlob = new Blob([new Uint8Array([0x89, 0x50, 0x4e, 0x47, 1, 2, 3, 4])], { type: 'image/png' });
    h.setLocalItems([
      {
        types: ['image/png'],
        async getType() { return pngBlob; },
      },
    ]);
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.xhrCalls.length, 1);
    assert.equal(h.xhrCalls[0].url, '/api/files/upload');
    assert.equal(h.xhrCalls[0].headers['X-Destination'], 'clipboard');
    assert.equal(h.fetchCalls.length, 3);
    assert.equal(h.fetchCalls[2].method, 'POST');
    assert.equal(Array.isArray(h.fetchCalls[2].body.files), true);
    assert.equal(h.fetchCalls[2].body.files.length, 1);

    // Remote-to-local file notification shows download toast
    await h.transfer.handleRemoteMessage({
      type: 'clipboard-file',
      token: 'tok-123',
      name: 'report.pdf',
      size: 2048,
    });
    assert.equal(h.els.get('transferToast').hidden, false);
    assert.equal(h.els.get('transferToastAction').hidden, false);
  } finally {
    clock.restore();
  }
});

test('remote-internal preservation prevents stale local overwrite within 25ms and after blur', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();
    h.setLocalText('stale local');

    // Remote sends text -> within 25ms window, paste flushes pending write instead of POSTing stale local
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'fresh remote' });
    assert.equal(h.writeCalls.length, 0);
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.deepEqual(h.writeCalls, ['fresh remote']);
    assert.equal(h.fetchCalls.length, 0);

    // Remote rich copy snapshots local clipboard; blur + visibilitychange without local change must NOT overwrite remote
    h.setLocalText('stale local');
    await h.transfer.handleRemoteMessage({ type: 'clipboard-rich' });
    await flushMicrotasks();
    h.blur();
    h.hide();
    h.show();
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.fetchCalls.length, 0);

    // Copying brand-new local text while blurred DOES sync to remote on paste
    h.blur();
    h.setLocalText('newly copied local');
    h.show();
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.fetchCalls.length, 1);
    assert.deepEqual(h.fetchCalls[0].body, { text: 'newly copied local' });

    // noteRemoteClipboardAction also protects remote-internal copy->paste
    h.setLocalText('other local');
    h.transfer.noteRemoteClipboardAction();
    await flushMicrotasks();
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    assert.equal(h.fetchCalls.length, 1);
  } finally {
    clock.restore();
  }
});

test('echo suppression handles normal echo, intervening remote change, and in-flight echo', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();

    // Normal echo after POST is suppressed
    h.setLocalText('alpha');
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'alpha' });
    await clock.advance(50);
    assert.equal(h.writeCalls.length, 0);

    // Intervening remote change clears obsolete echoes so re-copying older text on remote is NOT suppressed
    h.setLocalText('beta');
    assert.equal(await h.transfer.syncClipboardBeforePaste(), true);
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'remote-gamma' });
    await clock.advance(50);
    assert.deepEqual(h.writeCalls, ['remote-gamma']);
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'beta' });
    await clock.advance(50);
    assert.deepEqual(h.writeCalls, ['remote-gamma', 'beta']);

    // Echo arriving during an in-flight POST is consumed once and not suppressed a second time
    const postGate = deferred();
    h.setFetchHandler(async () => {
      await postGate.promise;
      return { ok: true, status: 200, async text() { return '{}'; } };
    });
    h.setLocalText('delta');
    const postPromise = h.transfer.syncClipboardBeforePaste();
    await flushMicrotasks();
    // Echo arrives while POST is still in-flight
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'delta' });
    postGate.resolve();
    assert.equal(await postPromise, true);
    await clock.advance(50);
    assert.deepEqual(h.writeCalls, ['remote-gamma', 'beta']);

    // A second remote clipboard-text with 'delta' after POST finished must NOT be suppressed
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'delta' });
    await clock.advance(50);
    assert.deepEqual(h.writeCalls, ['remote-gamma', 'beta', 'delta']);
  } finally {
    clock.restore();
  }
});

test('serialized clipboard.writeText prevents out-of-order overwrites for auto writes and Copy toast', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();
    const firstWrite = deferred();
    const completedOrder = [];
    let failNext = false;

    h.setWriteHandler(async (text) => {
      if (text === 'first') {
        await firstWrite.promise;
      } else if (failNext) {
        failNext = false;
        throw new Error('NotAllowedError');
      }
      completedOrder.push(text);
    });

    // Trigger 'first', let 25ms timer start writeText('first')
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'first' });
    await clock.advance(30);
    assert.deepEqual(h.writeCalls, ['first']);

    // While 'first' is in flight, 'second' arrives and its 25ms timer fires
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'second' });
    await clock.advance(30);
    // 'second' must wait for 'first' to finish (serialized)
    assert.deepEqual(h.writeCalls, ['first']);

    firstWrite.resolve();
    await flushMicrotasks();
    assert.deepEqual(h.writeCalls, ['first', 'second']);
    assert.deepEqual(completedOrder, ['first', 'second']);

    // Copy toast fallback also routes through serialized write queue
    failNext = true;
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'toast-copy' });
    await clock.advance(30);
    const actionBtn = h.els.get('transferToastAction');
    assert.equal(actionBtn.hidden, false);
    assert.equal(typeof actionBtn.onclick, 'function');

    actionBtn.onclick();
    await flushMicrotasks();
    assert.deepEqual(h.writeCalls, ['first', 'second', 'toast-copy', 'toast-copy']);
    assert.deepEqual(completedOrder, ['first', 'second', 'toast-copy']);
  } finally {
    clock.restore();
  }
});

test('session-switch isolation prevents stale GET, POST, or Copy toast from clobbering session B', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness({ session: { id: 'sess-A' } });

    // 1. Stale GET from session A resolving after switching to session B
    const getGate = deferred();
    h.setFetchHandler(async (url, init) => {
      if ((init?.method || 'GET') === 'GET') {
        await getGate.promise;
        return { ok: true, status: 200, async text() { return JSON.stringify({ text: 'from-A' }); } };
      }
      return { ok: true, status: 200, async text() { return '{}'; } };
    });
    const getPromise = h.transfer.handleRemoteMessage({ type: 'clipboard-text', fetch: true });
    await flushMicrotasks();
    h.setSession({ id: 'sess-B' });
    // Trigger session-B activity so activeSessionKey advances and aborts A's GET
    h.transfer.noteRemoteClipboardAction();
    getGate.resolve();
    await getPromise;
    await clock.advance(50);
    assert.equal(h.writeCalls.length, 0);

    // 2. Stale Copy toast from session B clicked after switching to session C
    h.setWriteHandler(async () => { throw new Error('NotAllowedError'); });
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'secret-B' });
    await clock.advance(30);
    const staleToastAction = h.els.get('transferToastAction').onclick;
    assert.equal(typeof staleToastAction, 'function');

    h.writeCalls.length = 0;
    h.setWriteHandler(async () => {});
    h.setSession({ id: 'sess-C' });
    staleToastAction();
    await flushMicrotasks();
    assert.equal(h.writeCalls.length, 0);

    // 3. Stale POST from session C resolving after switching to session D returns false
    const postGate = deferred();
    h.setFetchHandler(async () => {
      await postGate.promise;
      return { ok: true, status: 200, async text() { return '{}'; } };
    });
    h.setLocalText('post-from-C');
    const postPromise = h.transfer.syncClipboardBeforePaste();
    await flushMicrotasks();
    h.setSession({ id: 'sess-D' });
    postGate.resolve();
    assert.equal(await postPromise, false);
  } finally {
    clock.restore();
  }
});

test('non-secure HTTP host->viewer copy uses synchronous execCommand and falls back to selectable surface', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness({ clipboard: null, execCommand: () => true });

    // 1. Synchronous 1-click Copy via execCommand('copy')
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'http-secret' });
    await clock.advance(30);
    const toast = h.els.get('transferToast');
    const actionBtn = h.els.get('transferToastAction');
    assert.equal(toast.hidden, false);
    assert.equal(actionBtn.hidden, false);

    // Click Copy: must execute synchronously without awaiting
    globalThis.document.activeElement = actionBtn;
    const focusBefore = h.stage.focusCount;
    actionBtn.onclick();
    assert.deepEqual(h.execCalls, [{ cmd: 'copy', text: 'http-secret' }]);
    assert.equal(h.stage.focusCount, focusBefore + 1);
    await clock.advance(250);
    assert.equal(toast.hidden, true);

    // Stale Copy click after session switch is a no-op
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'sess-A-only' });
    await clock.advance(30);
    const staleClick = actionBtn.onclick;
    h.setSession({ id: 'sess-B' });
    h.execCalls.length = 0;
    staleClick();
    assert.equal(h.execCalls.length, 0);

    // 2. When execCommand('copy') returns false, open selectable readonly textarea surface
    h.setExecCommand(() => false);
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: '<img src=x onerror=alert(1)>' });
    await clock.advance(30);
    actionBtn.onclick();
    assert.equal(h.transfer.hasActionToast(), true);
    const field = toast.children.find((c) => c.tagName === 'TEXTAREA');
    assert.ok(field);
    assert.equal(field.value, '<img src=x onerror=alert(1)>');
    assert.equal(field.readOnly, true);
    assert.equal(field.selected, true);

    // Native copy event writes selected text to clipboardData before scrubbing textarea and restoring stage focus
    const focusBeforeCopy = h.stage.focusCount;
    const copiedPayload = [];
    let copyPrevented = false;
    field.dispatchEvent('copy', {
      clipboardData: { setData: (type, data) => copiedPayload.push([type, data]) },
      preventDefault() { copyPrevented = true; },
    });
    assert.deepEqual(copiedPayload, [['text/plain', '<img src=x onerror=alert(1)>']]);
    assert.equal(copyPrevented, true);
    assert.equal(field.value, '');
    assert.equal(h.stage.focusCount, focusBeforeCopy + 1);
    await clock.advance(250);
    assert.equal(toast.hidden, true);

    // Escape closes surface and scrubs textarea
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'escape-me' });
    await clock.advance(30);
    actionBtn.onclick();
    const escField = toast.children.find((c) => c.tagName === 'TEXTAREA');
    assert.ok(escField);
    escField.dispatchEvent('keydown', { key: 'Escape' });
    assert.equal(escField.value, '');
    await clock.advance(250);
    assert.equal(toast.hidden, true);

    // Explicit session reset scrubs open surface immediately without any subsequent clipboard message
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'session-secret' });
    await clock.advance(30);
    actionBtn.onclick();
    const sessField = toast.children.find((c) => c.tagName === 'TEXTAREA');
    assert.ok(sessField);
    h.setSession({ id: 'sess-C' });
    h.transfer.resetSession();
    assert.equal(sessField.value, '');
    assert.equal(toast.children.includes(sessField), false);
  } finally {
    clock.restore();
  }
});

test('secure context writeText rejection inside Copy click escalates to selectable surface instead of looping', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();
    h.setWriteHandler(async () => { throw new Error('NotAllowedError'); });

    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'blocked-write' });
    await clock.advance(30);
    const toast = h.els.get('transferToast');
    const actionBtn = h.els.get('transferToastAction');
    assert.equal(actionBtn.hidden, false);

    actionBtn.onclick();
    await flushMicrotasks();
    assert.equal(actionBtn.hidden, true);
    assert.equal(h.transfer.hasActionToast(), true);
    const field = toast.children.find((c) => c.tagName === 'TEXTAREA');
    assert.ok(field);
    assert.equal(field.value, 'blocked-write');

    // A newer clipboard-text message immediately scrubs the stale copy surface and restores stage focus
    h.setWriteHandler(async () => {});
    const focusBeforeNew = h.stage.focusCount;
    await h.transfer.handleRemoteMessage({ type: 'clipboard-text', text: 'fresh-auto-write' });
    assert.equal(field.value, '');
    assert.equal(toast.children.includes(field), false);
    assert.equal(h.stage.focusCount, focusBeforeNew + 1);
    await clock.advance(30);
    assert.equal(h.writeCalls.at(-1), 'fresh-auto-write');
  } finally {
    clock.restore();
  }
});

test('non-secure HTTP viewer->host paste shows rate-limited Paste toast and uploads native paste payload', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness({ clipboard: null });
    const toast = h.els.get('transferToast');
    const actionBtn = h.els.get('transferToastAction');

    // First Ctrl+V with unreadable local clipboard returns true with zero POSTs and shows Paste toast
    assert.equal(await h.transfer.syncClipboardBeforePaste(undefined), true);
    assert.equal(h.fetchCalls.length, 0);
    assert.equal(toast.hidden, false);
    assert.equal(actionBtn.hidden, false);

    // Rate-limited within same focus cycle
    h.transfer.hideToast();
    await clock.advance(250);
    assert.equal(await h.transfer.syncClipboardBeforePaste(undefined), true);
    assert.equal(toast.hidden, true);

    // Blur resets rate limit; next sync shows Paste toast again
    h.blur();
    h.show();
    assert.equal(await h.transfer.syncClipboardBeforePaste(undefined), true);
    assert.equal(toast.hidden, false);

    // Click Paste -> opens contenteditable paste box -> native paste posts to /api/clipboard
    actionBtn.onclick();
    assert.equal(h.transfer.hasActionToast(), true);
    const pasteBox = toast.children.find((c) => c.contentEditable === 'true');
    assert.ok(pasteBox);
    pasteBox.dispatchEvent('paste', {
      clipboardData: {
        files: [],
        items: [],
        getData: (type) => (type === 'text/plain' ? 'pasted from safari' : ''),
      },
    });
    await flushMicrotasks();
    assert.equal(h.fetchCalls.length, 1);
    assert.equal(h.fetchCalls[0].method, 'POST');
    assert.deepEqual(h.fetchCalls[0].body, { text: 'pasted from safari' });

    // Image paste through manual surface uploads via XHR and commits to /api/clipboard
    h.blur();
    h.show();
    assert.equal(await h.transfer.syncClipboardBeforePaste(undefined), true);
    actionBtn.onclick();
    const imgBox = toast.children.find((c) => c.contentEditable === 'true');
    const pngFile = new File([new Uint8Array([0x89, 0x50, 0x4e, 0x47])], 'shot.png', { type: 'image/png' });
    imgBox.dispatchEvent('paste', {
      clipboardData: {
        files: [pngFile],
        items: [],
        getData: () => '',
      },
    });
    await flushMicrotasks(24);
    assert.equal(h.xhrCalls.length, 1);
    assert.equal(h.fetchCalls.length, 2);
    assert.equal(Array.isArray(h.fetchCalls[1].body.files), true);
  } finally {
    clock.restore();
  }
});

test('hung clipboard POST times out, does not commit stale state, and unblocks next paste', async () => {
  const clock = createFakeClock();
  try {
    let hangFirst = true;
    const h = createClipboardHarness();
    h.setFetchHandler((_url, _init) => {
      if (hangFirst) {
        hangFirst = false;
        return new Promise(() => {});
      }
      return Promise.resolve({
        ok: true,
        status: 200,
        text: async () => JSON.stringify({ ok: true }),
      });
    });
    const toast = h.els.get('transferToast');

    const p1 = h.transfer.syncClipboardBeforePaste({ kind: 'text', text: 'first-hung' });
    await flushMicrotasks(10);
    await clock.advance(5100);
    assert.equal(await p1, false);
    assert.equal(toast.hidden, false);

    // Subsequent paste succeeds via unblocked clipboardPostChain (same text must not be suppressed as already synced)
    const p2 = h.transfer.syncClipboardBeforePaste({ kind: 'text', text: 'first-hung' });
    await flushMicrotasks(10);
    assert.equal(await p2, true);
    assert.equal(h.fetchCalls.length, 2);
  } finally {
    clock.restore();
  }
});

test('multi-file clipboard-file toast triggers all downloads and ignores stale session clicks', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();
    const actionBtn = h.els.get('transferToastAction');
    const clicked = [];
    const origCreate = globalThis.document.createElement;
    globalThis.document.createElement = (tag) => {
      const el = origCreate(tag);
      if (tag === 'a') {
        el.click = () => clicked.push({ href: el.href, download: el.download });
      }
      return el;
    };

    await h.transfer.handleRemoteMessage({
      type: 'clipboard-file',
      name: 'a.pdf',
      size: 1024,
      token: 'tok-1',
      files: [
        { name: 'a.pdf', size: 1024, token: 'tok-1' },
        { name: 'b.txt', size: 2048, token: 'tok-2' },
      ],
    });
    assert.equal(actionBtn.hidden, false);
    actionBtn.onclick();
    assert.deepEqual(clicked, [
      { href: '/api/files/download?token=tok-1', download: 'a.pdf' },
      { href: '/api/files/download?token=tok-2', download: 'b.txt' },
    ]);

    // Stale click after session switch is ignored
    clicked.length = 0;
    await h.transfer.handleRemoteMessage({
      type: 'clipboard-file',
      name: 'c.png',
      size: 512,
      token: 'tok-3',
    });
    const staleClick = actionBtn.onclick;
    h.setSession({ id: 'sess-2' });
    staleClick();
    assert.equal(clicked.length, 0);
  } finally {
    clock.restore();
  }
});

test('host->viewer clipboard-image writes PNG automatically when focused and shows Copy toast when blurred', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();
    const pngBytes = new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 9, 8, 7, 6]);
    const pngBlob = new Blob([pngBytes], { type: 'image/png' });
    h.setFetchHandler(async (url) => {
      if (url === '/api/clipboard/image') {
        return { ok: true, status: 200, blob: async () => pngBlob };
      }
      return { ok: true, status: 200, text: async () => '{}' };
    });

    // Focused tab: automatically writes PNG ClipboardItem without showing toast
    await h.transfer.handleRemoteMessage({ type: 'clipboard-image' });
    await flushMicrotasks();
    assert.equal(h.writeItemCalls.length, 1);
    assert.deepEqual(h.writeItemCalls[0][0].types, ['image/png']);
    assert.equal(h.els.get('transferToast').hidden, true);

    // Blurred tab: shows Copy toast and writes upon user click
    const pngBlob2 = new Blob([new Uint8Array([0x89, 0x50, 0x4e, 0x47, 11, 22, 33, 44])], { type: 'image/png' });
    h.setFetchHandler(async (url) => {
      if (url === '/api/clipboard/image') {
        return { ok: true, status: 200, blob: async () => pngBlob2 };
      }
      return { ok: true, status: 200, text: async () => '{}' };
    });
    h.setFocused(false);
    await h.transfer.handleRemoteMessage({ type: 'clipboard-image' });
    await flushMicrotasks();
    assert.equal(h.writeItemCalls.length, 1);
    assert.equal(h.els.get('transferToast').hidden, false);
    assert.equal(h.els.get('transferToastAction').textContent, 'Copy');

    h.els.get('transferToastAction').onclick();
    await flushMicrotasks();
    assert.equal(h.writeItemCalls.length, 2);
  } finally {
    clock.restore();
  }
});

test('uploadSelectedFiles uploads files and nested folder entries directly to Downloads', async () => {
  const clock = createFakeClock();
  try {
    const h = createClipboardHarness();
    const f1 = new File(['hello'], 'notes.txt', { type: 'text/plain' });
    const f2 = new File(['world'], 'sub.txt', { type: 'text/plain' });
    Object.defineProperty(f2, 'webkitRelativePath', { value: 'docs/sub.txt' });

    await h.transfer.uploadSelectedFiles([f1, f2]);
    await flushMicrotasks();

    assert.equal(h.xhrCalls.length, 2);
    assert.equal(h.xhrCalls[0].headers['X-Destination'], 'downloads');
    assert.equal(h.xhrCalls[1].headers['X-Destination'], 'downloads');
    const relPaths = h.xhrCalls.map((c) => decodeURIComponent(c.headers['X-Relative-Path']));
    assert.deepEqual(relPaths.sort(), ['docs/sub.txt', 'notes.txt']);
  } finally {
    clock.restore();
  }
});
