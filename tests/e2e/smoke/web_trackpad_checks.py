"""Mobile trackpad bottom clearance checks in Chrome."""

from __future__ import annotations

import base64
import os
from pathlib import Path
from typing import Any

from .web_checks import _desktop_status
from .web_desktop_checks import DIRECT_TOUCH_INIT_SCRIPT
from .web_harness import close_cdp_target, open_cdp_target


def run_trackpad_bottom_check(cdp: Any, base_url: str, status_state: dict[str, Any], wait_until: Any) -> None:
    previous = dict(status_state)
    status_state.clear()
    status_state.update(_desktop_status('trackpad-bottom'))
    target, sid = open_cdp_target(cdp)
    try:
        cdp.call('Emulation.setTouchEmulationEnabled', {'enabled': True, 'maxTouchPoints': 5}, session_id=sid)
        cdp.call('Emulation.setEmulatedMedia', {'features': [{'name': 'prefers-reduced-motion', 'value': 'reduce'}]}, session_id=sid)
        cdp.call('Page.addScriptToEvaluateOnNewDocument', {'source': DIRECT_TOUCH_INIT_SCRIPT}, session_id=sid)

        def touch(kind: str, points: list[dict[str, float]]) -> None:
            cdp.call('Input.dispatchTouchEvent', {'type': kind, 'touchPoints': points}, session_id=sid)

        def read() -> dict[str, float]:
            return cdp.evaluate("""(async () => {
              await new Promise(requestAnimationFrame);
              const v = document.getElementById('screen').getBoundingClientRect();
              const s = document.getElementById('stage').getBoundingClientRect();
              const d = document.getElementById('mouseDock').getBoundingClientRect();
              const keyboard = document.getElementById('dockKeyboard');
              const keyboardInset = keyboard.hidden || keyboard.classList.contains('dock-hidden')
                ? 0 : s.bottom - keyboard.getBoundingClientRect().top;
              const c = new DOMMatrixReadOnly(getComputedStyle(document.getElementById('touchCursor')).transform);
              return {top: v.top, bottom: v.bottom, width: v.width, viewTop: s.top,
                viewBottom: s.bottom, viewHeight: s.height, dockTop: d.top, keyboardInset, cursorY: s.top + c.m42};
            })()""", sid)

        for width, height in [(390, 844), (844, 390), (844, 240)]:
            cdp.call('Emulation.setDeviceMetricsOverride', {
                'width': width, 'height': height, 'deviceScaleFactor': 2, 'mobile': True,
            }, session_id=sid)
            cdp.call('Page.navigate', {'url': f'{base_url}/display/trackpad-bottom'}, session_id=sid)
            wait_until(lambda: cdp.evaluate("window.__directInputOpen === true", sid), 'Trackpad input did not open')
            cdp.evaluate("""(async () => {
              const canvas = document.createElement('canvas');
              canvas.width = 1920; canvas.height = 1080;
              const ctx = canvas.getContext('2d');
              ctx.fillStyle = '#39566b'; ctx.fillRect(0, 0, 1920, 1080);
              ctx.fillStyle = '#e6b750'; ctx.fillRect(0, 1020, 1920, 60);
              const video = document.getElementById('screen');
              video.srcObject = canvas.captureStream(5); await video.play();
              video.dispatchEvent(new Event('resize'));
            })()""", sid)
            wait_until(lambda: cdp.evaluate("document.body.classList.contains('touch-mode') && !document.getElementById('touchCursor').hidden && !document.getElementById('mouseDock').hidden", sid), 'Mobile trackpad did not render')
            base = read()
            cy = height * 0.45
            cx = width / 2
            touch('touchStart', [{'x': cx - 30, 'y': cy, 'id': 1}, {'x': cx + 30, 'y': cy, 'id': 2}])
            for spread in range(40, 176, 15):
                touch('touchMove', [{'x': cx - spread, 'y': cy, 'id': 1}, {'x': cx + spread, 'y': cy, 'id': 2}])
            touch('touchEnd', [])
            if read()['width'] < base['width'] * 2:
                raise RuntimeError(f'Trackpad pinch did not zoom: {read()}')

            def swipe(dy: float) -> list[dict[str, float]]:
                start_y = 110 if dy > 0 else height - 110
                touch('touchStart', [{'x': 50, 'y': start_y, 'id': 1}])
                samples = []
                for step in range(1, 11):
                    touch('touchMove', [{'x': 50, 'y': start_y + step * dy, 'id': 1}])
                    samples.append(read())
                touch('touchEnd', [])
                return samples

            for visibility in ['visible', 'class-hidden', 'attribute-hidden', 'visible-again']:
                cdp.evaluate(f"""(() => {{
                  const dock = document.getElementById('mouseDock');
                  dock.hidden = {str(visibility == 'attribute-hidden').lower()};
                  dock.classList.toggle('dock-hidden', {str(visibility == 'class-hidden').lower()});
                }})()""", sid)
                cdp.evaluate('new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))', sid)
                distance = min(40, (height - 120) / 10)
                for _ in range(16):
                    top = swipe(-distance)[-1]
                    if abs(top['cursorY'] - top['top']) < 1:
                        break
                samples = []
                for _ in range(16):
                    samples.extend(swipe(distance))
                    if abs(samples[-1]['cursorY'] - samples[-1]['bottom']) < 1:
                        break
                end = samples[-1]
                visible = visibility in ['visible', 'visible-again']
                margin = min(32, width * .12, end['viewHeight'] * .12)
                line = end['viewBottom'] - margin
                if visible:
                    line = max(end['viewTop'] + margin, min(line, end['dockTop'] - 28))
                inset = max(end['keyboardInset'], end['viewBottom'] - end['dockTop'] if visible else 0)
                expected = max(end['viewHeight'] / 3, inset + 12 if inset > 0 else 72)
                limit = end['viewBottom'] - expected
                moving = [b for a, b in zip(samples, samples[1:]) if b['top'] < a['top'] - .5]
                at_line = [s for s in moving if abs(s['cursorY'] - line) <= 1]
                if len(at_line) < 2 or any(s['cursorY'] > line + 1 for s in moving if s['bottom'] > limit + 1):
                    raise RuntimeError(f'Bottom auto-pan line failed ({width}x{height}, {visibility}): line={line}, moving={moving[:3]}, first={samples[0]}, end={end}')
                if abs(end['cursorY'] - max(line, limit)) > 1 or (visible and end['cursorY'] >= end['dockTop']):
                    raise RuntimeError(f'Cursor did not stop above the bottom controls: {end}')
                def pan_points(y: float) -> list[dict[str, float]]:
                    return [{'x': x, 'y': y, 'id': i} for i, x in enumerate([30, 60, 90], 1)]
                touch('touchStart', pan_points(height * .7))
                for step in range(1, 6):
                    touch('touchMove', pan_points(height * (.7 - step * .1)))
                    read()
                touch('touchEnd', [])
                wait_until(lambda: abs(read()['viewBottom'] - read()['bottom'] - expected) < 1,
                           f'Canvas did not settle at bottom slack {expected}')
                end = read()
                slack = end['viewBottom'] - end['bottom']
                if abs(slack - expected) > 1:
                    raise RuntimeError(f'Bottom slack failed ({width}x{height}, {visibility}): {slack} != {expected}')
                print(f'trackpad {width}x{height} {visibility}: slack={slack:.2f}px, line={line:.2f}px, dockTop={end["dockTop"]:.2f}px, movingSamples={len(moving)}')
                if os.environ.get('TAILREMOTE_WEB_SCREENSHOTS'):
                    path = Path(os.environ['TAILREMOTE_WEB_SCREENSHOTS'])
                    path.mkdir(parents=True, exist_ok=True)
                    shot = cdp.call('Page.captureScreenshot', {'format': 'png'}, session_id=sid)
                    (path / f'trackpad-{width}x{height}-{visibility}.png').write_bytes(base64.b64decode(shot['data']))
        cdp.call('Emulation.setDeviceMetricsOverride', {
            'width': 390, 'height': 844, 'deviceScaleFactor': 2, 'mobile': True,
        }, session_id=sid)
        wait_until(lambda: read()['viewHeight'] == 844, 'Viewport did not rotate back to portrait')
        touch('touchStart', pan_points(650))
        for y in [550, 450, 350, 250, 150]:
            touch('touchMove', pan_points(y))
            read()
        touch('touchEnd', [])
        wait_until(lambda: abs(read()['bottom'] - 844 * 2 / 3) < 1, 'Bottom slack cache did not refresh after rotation')
        print(f'trackpad rotation: bottom={read()["bottom"]:.2f}px, slack={844 / 3:.2f}px')
    finally:
        close_cdp_target(cdp, target, sid, clear_touch=True)
        status_state.clear()
        status_state.update(previous)
