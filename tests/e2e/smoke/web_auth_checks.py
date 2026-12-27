"""Direct Network access code checks in headless Chrome."""

import base64
import json
import os
import threading
import time
from pathlib import Path

from .cdp import CDPClient
from .web_harness import Diagnostics, SmokeHTTPHandler


class AuthSmokeHTTPHandler(SmokeHTTPHandler):
    auth_active = False
    auth_accepted = False
    auth_requests = []
    auth_gate = threading.Event()
    auth_seen = threading.Event()

    def do_GET(self):
        if self.path == '/api/status' and self.auth_active and not self.auth_accepted:
            self._send_json({'authRequired': True}, 401)
            return
        super().do_GET()

    def do_POST(self):
        if self.path == '/api/auth':
            body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            token = body['token']
            self.auth_requests.append(token)
            self.auth_seen.set()
            self.auth_gate.wait(10)
            type(self).auth_accepted = token in ('ABCDEF', 'abcdef0123456789' * 4)
            self._send_json({} if self.auth_accepted else {'error': 'Invalid access token'},
                            200 if self.auth_accepted else 401)
            return
        super().do_POST()


def run_auth_checks(ws_url, url, handler):
    handler.auth_active = True
    handler.auth_gate.clear()
    handler.auth_seen.clear()
    cdp = CDPClient(ws_url, timeout=15, handshake_timeout=15)
    target = cdp.call('Target.createTarget', {'url': 'about:blank'})['targetId']
    session = cdp.call('Target.attachToTarget', {'targetId': target, 'flatten': True})['sessionId']
    cdp.call('Page.enable', session_id=session)
    diag = Diagnostics()
    cdp.on_event(diag.handle_event)
    cdp.call('Runtime.enable', session_id=session)
    cdp.call('Network.enable', session_id=session)

    def js(expression):
        return cdp.evaluate(expression, session)

    def wait(expression):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if js(expression):
                return
            time.sleep(.03)
        raise AssertionError(f'Access code timeout: {expression}')

    def key(name):
        for kind in ('keyDown', 'keyUp'):
            cdp.call('Input.dispatchKeyEvent', {'type': kind, 'key': name}, session_id=session)

    def type_text(text):
        for char in text:
            cdp.call('Input.insertText', {'text': char}, session_id=session)

    def paste(text):
        js("(() => { const data = new DataTransfer(); data.setData('text/plain', " + json.dumps(text) +
           "); document.activeElement.dispatchEvent(new ClipboardEvent('paste', {clipboardData: data, bubbles: true, cancelable: true})); })()")

    def auth_design():
        assert js("""(() => {
          const title = document.getElementById('connectionTitle');
          const card = document.querySelector('.connectionCard');
          const form = document.getElementById('authForm');
          return title.textContent === 'Access code' &&
            [...card.querySelectorAll('*')].filter(e => e.checkVisibility() && e.textContent.trim() === 'Access code').length === 1 &&
            !document.querySelector('.connectionBadge').checkVisibility() &&
            !document.querySelector('.alertIcon').checkVisibility() &&
            getComputedStyle(card).borderColor === 'rgba(255, 255, 255, 0.16)' &&
            form.querySelector('.authCode').getAttribute('aria-labelledby') === title.id &&
            [...form.querySelectorAll('input')].every(c => c.getAttribute('aria-describedby') === 'connectionTitle authError');
        })()"""), 'Access code title, badge, card, or accessible label'

    def screen(name, width=1280, height=800):
        cdp.call('Emulation.setDeviceMetricsOverride', {
            'width': width, 'height': height, 'deviceScaleFactor': 1, 'mobile': width < 500,
        }, session_id=session)
        cdp.call('Emulation.setEmulatedMedia', {'features': [
            {'name': 'prefers-color-scheme', 'value': 'dark'},
            {'name': 'prefers-reduced-motion', 'value': 'reduce'},
        ]}, session_id=session)
        js('document.fonts.ready.then(() => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r))))')
        assert js("""(() => {
          const card = document.querySelector('.connectionCard').getBoundingClientRect();
          const cells = [...document.querySelectorAll('.authCode input')].map(c => c.getBoundingClientRect());
          return card.x >= 0 && card.right <= innerWidth && card.bottom <= innerHeight &&
            cells.every(c => c.x >= card.x && c.right <= card.right && c.width >= 44 && c.height >= 44) &&
            Math.abs((cells[3].x - cells[2].right) - (cells[1].x - cells[0].right)) < 2;
        })()"""), name
        assert js("getComputedStyle(document.querySelector('.authCode')).animationName === 'none'")
        auth_design()
        folder = os.environ.get('WEB_SMOKE_SCREEN_DIR')
        if folder and name in ('desktop-dark', 'desktop-dark-error', 'mobile-dark'):
            path = Path(folder)
            path.mkdir(parents=True, exist_ok=True)
            data = cdp.call('Page.captureScreenshot', {'format': 'png'}, session_id=session)['data']
            (path / (name + '.png')).write_bytes(base64.b64decode(data))

    def open_auth():
        handler.auth_accepted = False
        cdp.call('Page.navigate', {'url': url}, session_id=session)
        wait("document.getElementById('authForm')?.hidden === false && document.activeElement.id === 'authToken'")

    try:
        open_auth()
        assert js("document.querySelectorAll('.authCode input').length === 6 && !document.getElementById('authSubmit')")
        screen('desktop-dark-empty')
        type_text('ab')
        assert js("document.getElementById('authToken').value === 'A' && document.getElementById('authDigit2').value === 'B' && document.activeElement.id === 'authDigit3'")
        screen('desktop-dark-partial')
        key('Backspace')
        assert js("document.activeElement.id === 'authDigit2' && !document.activeElement.value")
        type_text('b')
        key('ArrowLeft')
        key('Backspace')
        assert js("document.activeElement.id === 'authDigit2' && !document.activeElement.value")
        type_text('b')
        key('ArrowLeft')
        key('ArrowRight')
        type_text('cdef')
        wait("document.getElementById('authForm').classList.contains('pending')")
        screen('desktop-dark-full')
        type_text('g')
        assert js("document.getElementById('authDigit6').value === 'G'")
        key('Backspace')
        type_text('f')
        js("document.getElementById('authForm').requestSubmit(); document.getElementById('authForm').requestSubmit()")
        assert handler.auth_seen.wait(5), 'Missing auth request'
        assert handler.auth_requests == ['ABCDEF'], handler.auth_requests
        handler.auth_gate.set()
        wait("document.getElementById('authForm').hidden")
        for text in ('abc-def', 'abc def', 'abcdef0123456789' * 4):
            open_auth()
            before = len(handler.auth_requests)
            paste(text)
            wait("document.getElementById('authForm').hidden")
            assert handler.auth_requests[before:] == [text if len(text) > 10 else 'ABCDEF']
        open_auth()
        before = len(handler.auth_requests)
        for text in ('a', 'ab'):
            cdp.call('Input.imeSetComposition', {
                'text': text, 'selectionStart': len(text), 'selectionEnd': len(text),
            }, session_id=session)
            assert js("document.activeElement.id === 'authToken' && [...document.querySelectorAll('.authCode input')].slice(1).every(c => !c.value)")
            assert len(handler.auth_requests) == before
        cdp.call('Input.insertText', {'text': 'ab'}, session_id=session)
        assert js("[...document.querySelectorAll('.authCode input')].map(c => c.value).join('') === 'AB' && document.activeElement.id === 'authDigit3'")
        type_text('cdef')
        wait("document.getElementById('authForm').hidden")
        assert handler.auth_requests[before:] == ['ABCDEF'], handler.auth_requests[before:]
        open_auth()
        paste('xxxxxx')
        wait("document.getElementById('authError').hidden && document.getElementById('authForm').classList.contains('invalid')")
        assert js("[...document.querySelectorAll('.authCode input')].every(c => c.getAttribute('aria-invalid') === 'true' && !c.value) && !document.getElementById('authForm').classList.contains('pending') && document.activeElement.id === 'authToken'")
        cdp.call('Emulation.setEmulatedMedia', {'features': [
            {'name': 'prefers-reduced-motion', 'value': 'no-preference'},
        ]}, session_id=session)
        assert js("getComputedStyle(document.querySelector('.authCode')).animationName === 'authShake'")
        screen('desktop-dark-error')
        before = len(handler.auth_requests)
        type_text('a')
        assert js("document.getElementById('authError').hidden && !document.getElementById('authForm').classList.contains('invalid')")
        assert len(handler.auth_requests) == before
        type_text('bcdef')
        wait("document.getElementById('authForm').hidden")
        assert handler.auth_requests[before:] == ['ABCDEF'], handler.auth_requests[before:]
        open_auth()
        paste('f' * 64)
        wait("document.getElementById('authError').hidden && document.getElementById('authForm').classList.contains('invalid')")
        assert js("!document.getElementById('authForm').classList.contains('pending') && [...document.querySelectorAll('.authCode input')].every(c => !c.value)")
        before = len(handler.auth_requests)
        type_text('ABCDEF')
        wait("document.getElementById('authForm').hidden")
        assert handler.auth_requests[before:] == ['ABCDEF'], handler.auth_requests[before:]
        open_auth()
        type_text('abc')
        screen('desktop-dark')
        screen('mobile-dark', 390, 844)
        with diag.lock:
            unexpected = [error for error in diag.http_errors
                          if error not in (f'HTTP 401 {url}api/status', f'HTTP 401 {url}api/auth')]
            assert not (diag.console_errors or diag.page_errors or unexpected), (
                diag.console_errors, diag.page_errors, unexpected)
        print('web_smoke.py: access code typing, navigation, paste, submit, rejection, IME, legacy, design, layout PASS')
    finally:
        handler.auth_active = False
        handler.auth_gate.set()
        cdp.call('Target.closeTarget', {'targetId': target})
        cdp.close()
