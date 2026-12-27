import test from 'node:test';
import assert from 'node:assert/strict';

import { readStorage, removeStorage, writeStorage } from '../web/api.js';

function withGlobals(descriptors, fn) {
  const saved = new Map();
  for (const [key, desc] of Object.entries(descriptors)) {
    saved.set(key, Object.getOwnPropertyDescriptor(globalThis, key));
    Object.defineProperty(globalThis, key, { configurable: true, ...desc });
  }
  try {
    fn();
  } finally {
    for (const [key, desc] of saved.entries()) {
      if (desc) Object.defineProperty(globalThis, key, desc);
      else delete globalThis[key];
    }
  }
}

function createMemoryStorage() {
  const data = new Map();
  return {
    getItem(k) { return data.has(k) ? data.get(k) : null; },
    setItem(k, v) { data.set(k, String(v)); },
    removeItem(k) { data.delete(k); },
  };
}

test('storage helpers round-trip normal values and preserve empty strings', () => {
  const local = createMemoryStorage();
  const session = createMemoryStorage();
  withGlobals(
    {
      localStorage: { value: local, writable: true },
      sessionStorage: { value: session, writable: true },
    },
    () => {
      assert.equal(readStorage('localStorage', 'missing'), null);
      writeStorage('localStorage', 'pin', '1');
      assert.equal(readStorage('localStorage', 'pin'), '1');
      removeStorage('localStorage', 'pin');
      assert.equal(readStorage('localStorage', 'pin'), null);

      writeStorage('sessionStorage', 'ver', '');
      assert.equal(readStorage('sessionStorage', 'ver'), '');
      removeStorage('sessionStorage', 'ver');
      assert.equal(readStorage('sessionStorage', 'ver'), null);
    },
  );
});

test('storage helpers tolerate throwing getters, throwing methods, and missing/unknown storage', () => {
  const deny = () => { throw new DOMException('blocked', 'SecurityError'); };
  withGlobals(
    {
      localStorage: { get: deny },
      sessionStorage: { get: deny },
    },
    () => {
      assert.equal(readStorage('localStorage', 'k'), null);
      assert.equal(readStorage('sessionStorage', 'k'), null);
      assert.doesNotThrow(() => writeStorage('localStorage', 'k', 'v'));
      assert.doesNotThrow(() => writeStorage('sessionStorage', 'k', 'v'));
      assert.doesNotThrow(() => removeStorage('localStorage', 'k'));
      assert.doesNotThrow(() => removeStorage('sessionStorage', 'k'));
    },
  );

  const throwingStore = {
    getItem() { throw new DOMException('denied', 'SecurityError'); },
    setItem() { throw new DOMException('quota', 'QuotaExceededError'); },
    removeItem() { throw new DOMException('denied', 'SecurityError'); },
  };
  withGlobals(
    {
      localStorage: { value: throwingStore, writable: true },
      sessionStorage: { value: throwingStore, writable: true },
    },
    () => {
      assert.equal(readStorage('localStorage', 'k'), null);
      assert.equal(readStorage('sessionStorage', 'k'), null);
      assert.doesNotThrow(() => writeStorage('localStorage', 'k', 'v'));
      assert.doesNotThrow(() => writeStorage('sessionStorage', 'k', 'v'));
      assert.doesNotThrow(() => removeStorage('localStorage', 'k'));
      assert.doesNotThrow(() => removeStorage('sessionStorage', 'k'));
    },
  );

  withGlobals(
    {
      localStorage: { value: null, writable: true },
      sessionStorage: { value: undefined, writable: true },
    },
    () => {
      assert.equal(readStorage('localStorage', 'k'), null);
      assert.equal(readStorage('sessionStorage', 'k'), null);
      assert.equal(readStorage('otherStorage', 'k'), null);
      assert.doesNotThrow(() => writeStorage('otherStorage', 'k', 'v'));
      assert.doesNotThrow(() => removeStorage('otherStorage', 'k'));
    },
  );
});
