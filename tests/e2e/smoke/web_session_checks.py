"""Session capability checks in headless Chrome."""

import copy
import re
import time

from .cdp import CDPClient
from .web_harness import Diagnostics, open_cdp_target


_NO_WEBRTC_TITLE = "This browser cannot show the remote desktop. Try another browser."


def _run_missing_webrtc_case(ws_url: str, url: str, offer_requests: list, stub_js: str, label: str) -> None:
    cdp = CDPClient(ws_url, timeout=15, handshake_timeout=15)
    target = cdp.call("Target.createTarget", {"url": "about:blank"})["targetId"]
    session = cdp.call("Target.attachToTarget", {"targetId": target, "flatten": True})["sessionId"]
    diag = Diagnostics()
    cdp.on_event(diag.handle_event)
    try:
        cdp.call("Page.enable", session_id=session)
        cdp.call("Runtime.enable", session_id=session)
        cdp.call("Network.enable", session_id=session)
        cdp.call("Page.addScriptToEvaluateOnNewDocument", {
            "source": f"window.__origRTCPeerConnection = window.RTCPeerConnection;\n{stub_js}\n",
        }, session_id=session)

        offers_before = len(offer_requests)
        cdp.call("Page.navigate", {"url": url}, session_id=session)

        def snapshot():
            return cdp.evaluate(
                """(() => {
                  const overlay = document.getElementById('connection');
                  const title = document.getElementById('connectionTitle');
                  const reconnect = document.getElementById('reconnect');
                  const copyBtn = document.getElementById('copyForAI');
                  if (!overlay || !title || !reconnect || !copyBtn) return null;
                  return {
                    overlayHidden: overlay.hidden,
                    title: (title.textContent || '').trim(),
                    reconnectHidden: reconnect.hidden,
                    copyHidden: copyBtn.hidden,
                    observedTitles: window.__observedTitles || [],
                  };
                })()""",
                session,
            )

        deadline = time.monotonic() + 10.0
        state = None
        while time.monotonic() < deadline:
            state = snapshot()
            if state and not state["overlayHidden"] and state["title"] == _NO_WEBRTC_TITLE:
                break
            time.sleep(0.05)

        if not state or state["overlayHidden"] or state["title"] != _NO_WEBRTC_TITLE:
            raise RuntimeError(f"[{label}] Missing WebRTC overlay did not settle: {state!r}")
        if state["reconnectHidden"] or state["copyHidden"]:
            raise RuntimeError(f"[{label}] Expected reconnect and Copy for AI visible: {state!r}")
        if len(offer_requests) != offers_before:
            raise RuntimeError(f"[{label}] Unexpected /api/offer request when WebRTC unavailable")

        # Start observing title mutations once settled: backoff, foreground, online, and manual reconnect
        # must never flash "Connecting" while WebRTC remains unavailable.
        cdp.evaluate(
            """(() => {
              window.__observedTitles = [];
              const el = document.getElementById('connectionTitle');
              const record = () => { const s = (el.textContent || '').trim(); if (s) window.__observedTitles.push(s); };
              new MutationObserver(record).observe(el, { childList: true, characterData: true, subtree: true });
            })()""",
            session,
        )

        # Wait past initial retry delays and trigger visibilitychange + online + manual Reconnect.
        time.sleep(0.75)
        cdp.evaluate(
            """(() => {
              document.dispatchEvent(new Event('visibilitychange'));
              window.dispatchEvent(new Event('online'));
            })()""",
            session,
        )
        time.sleep(0.35)
        cdp.evaluate("document.getElementById('reconnect').click()", session)
        time.sleep(0.35)

        after = snapshot()
        if not after or after["overlayHidden"] or after["title"] != _NO_WEBRTC_TITLE:
            raise RuntimeError(f"[{label}] Missing WebRTC state regressed after recovery events: {after!r}")
        if after["reconnectHidden"] or after["copyHidden"]:
            raise RuntimeError(f"[{label}] Expected reconnect and Copy for AI still visible: {after!r}")
        if any("Connecting" in title for title in after["observedTitles"]):
            raise RuntimeError(f"[{label}] Saw Connecting after recovery/reconnect: {after['observedTitles']!r}")
        if len(offer_requests) != offers_before:
            raise RuntimeError(f"[{label}] Unexpected /api/offer after recovery/reconnect")

        # Restoring RTCPeerConnection and clicking Reconnect must recover normally.
        cdp.evaluate(
            """(() => {
              window.RTCPeerConnection = window.__origRTCPeerConnection;
              document.getElementById('reconnect').click();
            })()""",
            session,
        )
        recover_deadline = time.monotonic() + 10.0
        while time.monotonic() < recover_deadline and len(offer_requests) == offers_before:
            time.sleep(0.05)
        if len(offer_requests) == offers_before:
            raise RuntimeError(f"[{label}] Manual reconnect did not recover after restoring RTCPeerConnection")

        with diag.lock:
            errors = (
                [f"console.error: {e}" for e in diag.console_errors]
                + [f"pageerror: {e}" for e in diag.page_errors]
                + [f"http: {e}" for e in diag.http_errors]
            )
        if errors:
            raise RuntimeError(f"[{label}] Unexpected browser errors: {errors!r}")
    finally:
        try:
            cdp.call("Target.closeTarget", {"targetId": target})
        except Exception:
            pass
        cdp.close()


def run_missing_webrtc_check(ws_url: str, url: str, offer_requests: list) -> None:
    _run_missing_webrtc_case(ws_url, url, offer_requests, "delete window.RTCPeerConnection;", "deleted")
    _run_missing_webrtc_case(ws_url, url, offer_requests, "window.RTCPeerConnection = {};", "non-callable")


def _max_h264_level(sdp: str) -> int:
    levels = [int(m.group(1), 16) for m in re.finditer(r"profile-level-id=(?:42e0|4d00|4d40|640c|6400)([0-9a-f]{2})\b", sdp, re.I)]
    return max(levels, default=0)


def _check_rendered_colors(cdp, session, url):
    script = cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": """
      const host = new RTCPeerConnection();
      const fetchApi = window.fetch;
      window.fetch = async (path, options) => {
        if (path !== '/api/offer') return fetchApi(path, options);
        const bars = document.createElement('canvas');
        bars.width = 640;
        bars.height = 360;
        const ctx = bars.getContext('2d');
        const paint = () => ['#000', '#fff', '#f00', '#0f0', '#00f'].forEach((color, i) => {
          ctx.fillStyle = color;
          ctx.fillRect(i * 128, 0, 128, 360);
        });
        paint();
        const stream = bars.captureStream(15);
        setInterval(paint, 66);
        await host.setRemoteDescription({type: 'offer', sdp: JSON.parse(options.body).sdp});
        host.addTrack(stream.getVideoTracks()[0], stream);
        const gathered = new Promise(resolve => {
          host.onicecandidate = e => { if (!e.candidate) resolve(); };
        });
        await host.setLocalDescription(await host.createAnswer());
        await gathered;
        return Response.json({sessionID: 'color-bars', sdp: host.localDescription.sdp});
      };
    """}, session_id=session)
    cdp.call("Page.navigate", {"url": url + "display/ds-h264"}, session_id=session)
    cdp.call("Page.removeScriptToEvaluateOnNewDocument", script, session_id=session)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        pixels = cdp.evaluate("""(() => {
          const video = document.getElementById('screen');
          if (!video || video.readyState < 2) return null;
          const canvas = document.createElement('canvas');
          canvas.width = 640;
          canvas.height = 360;
          const ctx = canvas.getContext('2d');
          ctx.drawImage(video, 0, 0, 640, 360);
          return Array.from({length: 5}, (_, i) =>
            Array.from(ctx.getImageData(64 + i * 128, 180, 1, 1).data.slice(0, 3)));
        })()""", session)
        if pixels:
            black, white, *primaries = pixels
            if (max(black) > 12 or min(white) < 244 or
                    any(rgb[i] < 240 or max(rgb[:i] + rgb[i+1:]) > 15 for i, rgb in enumerate(primaries))):
                raise RuntimeError(f"WebRTC black, white, red, green, blue outside RGB limits: {pixels}")
            print(f"WebRTC rendered color bars: {pixels}")
            return
        time.sleep(0.05)
    raise RuntimeError("No decoded WebRTC color bars on the viewer video")


def _check_hdr_offers(cdp, session, url, status, offers):
    display = {**status["displays"][0], "id": "hdr-test", "hdr": True}
    status.update(platform="macos", screenRecording=True, codecs=["H264", "H265"], displays=[display])

    def emulate(high):
        cdp.call("Emulation.setEmulatedMedia", {"features": [
            {"name": "dynamic-range", "value": "high" if high else "standard"},
            {"name": "color-gamut", "value": "p3" if high else "srgb"},
        ]}, session_id=session)

    emulate(True)
    if not cdp.evaluate("matchMedia('(dynamic-range: high)').matches", session):
        cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": """
          const queryMedia = window.matchMedia.bind(window);
          window.matchMedia = q => queryMedia(q === '(dynamic-range: high)' ? '(color-gamut: p3)' : q);
        """}, session_id=session)
    cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": """
      localStorage.setItem('tailremote.prefs', JSON.stringify({hdr: false}));
      const capabilities = RTCRtpReceiver.getCapabilities.bind(RTCRtpReceiver);
      const isMain10 = c => c.mimeType === 'video/H265' && c.sdpFmtpLine?.includes('profile-id=2');
      const bare = location.search === '?bare';
      if (bare || !capabilities('video').codecs.some(isMain10)) {
        if (bare) navigator.mediaCapabilities.decodingInfo = async () =>
          ({supported: true, smooth: true, powerEfficient: true});
        RTCRtpReceiver.getCapabilities = kind => {
          const caps = capabilities(kind);
          if (kind === 'video') {
            caps.codecs = caps.codecs.filter(c => c.mimeType !== 'video/H265');
            caps.codecs.push({mimeType:'video/H265', clockRate:90000, sdpFmtpLine: bare ? '' : 'profile-id=2'});
          }
          return caps;
        };
        RTCRtpTransceiver.prototype.setCodecPreferences = () => {};
        RTCPeerConnection.prototype.createOffer = async () => ({
          type: 'offer',
          sdp: ['v=0', 'm=video 9 UDP/TLS/RTP/SAVPF 35 96',
                'a=rtpmap:35 H265/90000', ...(bare ? [] : ['a=fmtp:35 profile-id=2']),
                'a=rtpmap:96 H264/90000', ''].join('\\r\\n'),
        });
        RTCPeerConnection.prototype.setLocalDescription = async function(desc) {
          Object.defineProperty(this, 'localDescription', {value: desc});
        };
      }
    """}, session_id=session)

    count = len(offers)

    def expect_offer(hdr, saver=False):
        nonlocal count
        count += 1
        deadline = time.monotonic() + 5
        while len(offers) < count and time.monotonic() < deadline:
            time.sleep(0.05)
        if len(offers) != count:
            raise RuntimeError(f"Expected {count} offers, received {len(offers)} for HDR={hdr}, saver={saver}")
        req = offers[-1]
        if (req.get("displayID") != display["id"] or req.get("hdr", False) != hdr
                or (hdr and req.get("preferredCodec") != "H265")
                or req.get("maxBitrateMbps") != (3 if saver else None)):
            fields = {k: v for k, v in req.items() if k != "sdp"}
            raise RuntimeError(f"Unexpected HDR offer: {fields}")

    cdp.call("Page.navigate", {"url": url + "display/hdr-test?bare"}, session_id=session)
    expect_offer(False)
    if re.search(r"^a=fmtp:35 .*profile-id=2\b", offers[-1]["sdp"], re.M):
        raise RuntimeError("Bare HEVC offer acquired Main10")
    cdp.call("Page.navigate", {"url": url + "display/hdr-test"}, session_id=session)
    expect_offer(True)
    cdp.evaluate("document.getElementById('qualityButton').click()", session)
    if cdp.evaluate("!!document.querySelector('#panel [aria-label=HDR]')", session):
        raise RuntimeError("Manual HDR control present")
    cdp.evaluate("document.querySelectorAll('#panel .segmented button')[1].click()", session)
    expect_offer(False, saver=True)
    for high in (False, True):
        emulate(high)
        cdp.evaluate("new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))", session)
        if len(offers) != count:
            raise RuntimeError("Data Saver renegotiated on a viewer range change")
    cdp.evaluate("document.querySelector('#panel .segmented button').click()", session)
    expect_offer(True)
    emulate(False)
    expect_offer(False)
    emulate(True)
    expect_offer(True)
    display["hdr"] = False
    cdp.evaluate("document.getElementById('displayButton').click()", session)
    expect_offer(False)


def run_data_saver_offer_check(
    ws_url: str,
    url: str,
    status_state: dict,
    offer_requests: list,
    stream_requests: list,
) -> None:
    saved_status = dict(status_state)
    status_state.clear()
    status_state.update({
        **saved_status,
        "platform": "windows",
        "codecs": ["H264"],
        "displays": [{
            "id": "ds-h264",
            "name": "Win 1080p",
            "width": 1920,
            "height": 1080,
            "pixelWidth": 1920,
            "pixelHeight": 1080,
            "refreshRate": 60,
            "isPrimary": True,
            "isVirtual": False,
        }],
    })
    cdp = CDPClient(ws_url, timeout=15, handshake_timeout=15)
    target, session = open_cdp_target(cdp)
    diag = Diagnostics()
    cdp.on_event(diag.handle_event)

    def wait_next(items: list, before: int, msg: str):
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline and len(items) <= before:
            time.sleep(0.05)
        if len(items) <= before:
            raise RuntimeError(msg)
        return items[-1]

    def assert_offer(offer: dict, label: str) -> None:
        lvl = _max_h264_level(offer.get("sdp", ""))
        if offer.get("displayID") != "ds-h264" or offer.get("fps") != 30 or offer.get("maxBitrateMbps") != 3 or lvl < 0x2A:
            raise RuntimeError(f"{label} Data Saver offer mismatch: display={offer.get('displayID')}, fps={offer.get('fps')}, bitrate={offer.get('maxBitrateMbps')}, h264Level=0x{lvl:02x}")

    try:
        _check_rendered_colors(cdp, session, url)
        cdp.call("Page.addScriptToEvaluateOnNewDocument", {
            "source": """
              localStorage.setItem('tailremote.lastDisplay', 'ds-h264');
              localStorage.setItem('tailremote.prefs', JSON.stringify({ dataSaver: true }));
              RTCPeerConnection.prototype.setRemoteDescription = async () => {};
            """,
        }, session_id=session)

        offers_before = len(offer_requests)
        streams_before = len(stream_requests)
        cdp.call("Page.navigate", {"url": url}, session_id=session)
        assert_offer(wait_next(offer_requests, offers_before, "Data Saver initial /api/offer not received"), "Initial")

        time.sleep(0.6)
        offers_before_reconnect = len(offer_requests)
        cdp.evaluate("document.getElementById('reconnect').click()", session)
        assert_offer(wait_next(offer_requests, offers_before_reconnect, "Post-detection Data Saver reconnect /api/offer not received"), "Post-detection")

        offers_before_toggle = len(offer_requests)
        cdp.evaluate(
            """(() => {
              document.getElementById('qualityButton').click();
              const btn = document.querySelector('#panel .segmented button');
              if (!btn) throw new Error('stream mode button missing');
              btn.click();
            })()""",
            session,
        )
        path, body = wait_next(stream_requests, streams_before, "Switching Data Saver -> Auto did not call /api/sessions/<id>/stream")
        if body.get("fps") != 60 or body.get("maxBitrateMbps") is not None:
            raise RuntimeError(f"Unexpected live stream update on {path}: {body!r}")
        if len(offer_requests) != offers_before_toggle:
            raise RuntimeError("Switching Data Saver -> Auto unexpectedly sent a new /api/offer")

        _check_hdr_offers(cdp, session, url, status_state, offer_requests)

        with diag.lock:
            errors = (
                [f"console.error: {e}" for e in diag.console_errors]
                + [f"pageerror: {e}" for e in diag.page_errors]
                + [f"http: {e}" for e in diag.http_errors]
            )
        if errors:
            raise RuntimeError(f"Data Saver offer check browser errors: {errors!r}")
    finally:
        status_state.clear()
        status_state.update(saved_status)
        try:
            cdp.call("Target.closeTarget", {"targetId": target})
        except Exception:
            pass
        cdp.close()


def run_unavailable_storage_check(
    ws_url: str, url: str, status_state: dict, offer_requests: list
) -> None:
    saved_status = copy.deepcopy(status_state)
    two_displays = [
        {
            "id": "disp-1",
            "name": "Primary Display",
            "width": 1920,
            "height": 1080,
            "pixelWidth": 1920,
            "pixelHeight": 1080,
            "refreshRate": 60,
            "primary": True,
            "isPrimary": True,
            "isVirtual": False,
        },
        {
            "id": "disp-2",
            "name": "Second Display",
            "width": 1920,
            "height": 1080,
            "pixelWidth": 1920,
            "pixelHeight": 1080,
            "refreshRate": 60,
            "primary": False,
            "isPrimary": False,
            "isVirtual": False,
        },
    ]
    modes = [
        (
            "throwing_getters",
            """
              const deny = () => { throw new DOMException('blocked', 'SecurityError'); };
              Object.defineProperty(window, 'localStorage', { configurable: true, get: deny });
              Object.defineProperty(window, 'sessionStorage', { configurable: true, get: deny });
              RTCPeerConnection.prototype.setRemoteDescription = async () => {};
            """,
        ),
        (
            "throwing_methods",
            """
              const failStore = {
                getItem() { throw new DOMException('denied', 'SecurityError'); },
                setItem() { throw new DOMException('quota', 'QuotaExceededError'); },
                removeItem() { throw new DOMException('denied', 'SecurityError'); },
              };
              Object.defineProperty(window, 'localStorage', { configurable: true, value: failStore });
              Object.defineProperty(window, 'sessionStorage', { configurable: true, value: failStore });
              RTCPeerConnection.prototype.setRemoteDescription = async () => {};
            """,
        ),
    ]
    try:
        for mode_name, inject_src in modes:
            status_state.clear()
            status_state.update({
                **copy.deepcopy(saved_status),
                "displays": copy.deepcopy(two_displays),
                "update": {"current": "2.4.0", "state": "idle"},
            })
            cdp = CDPClient(ws_url, timeout=15, handshake_timeout=15)
            target, session = open_cdp_target(cdp)
            diag = Diagnostics()
            cdp.on_event(diag.handle_event)
            try:
                cdp.call("Page.addScriptToEvaluateOnNewDocument", {"source": inject_src}, session_id=session)
                offers_before = len(offer_requests)
                cdp.call("Page.navigate", {"url": url}, session_id=session)
                deadline = time.monotonic() + 10.0
                while time.monotonic() < deadline and len(offer_requests) <= offers_before:
                    time.sleep(0.05)
                if len(offer_requests) <= offers_before:
                    raise RuntimeError(f"{mode_name}: unavailable-storage startup did not reach /api/offer")

                initial_path = cdp.evaluate("location.pathname", session)
                if initial_path != "/display/disp-1":
                    raise RuntimeError(f"{mode_name}: expected /display/disp-1, got {initial_path!r}")

                pin_seq = cdp.evaluate(
                    """(() => {
                      const btn = document.getElementById('pinBarButton');
                      if (!btn) return null;
                      const a = btn.getAttribute('aria-pressed');
                      btn.click();
                      const b = btn.getAttribute('aria-pressed');
                      btn.click();
                      const c = btn.getAttribute('aria-pressed');
                      return [a, b, c];
                    })()""",
                    session,
                )
                if pin_seq != ["false", "true", "false"]:
                    raise RuntimeError(f"{mode_name}: pin toggle failed: {pin_seq!r}")

                offers_before_switch = len(offer_requests)
                cdp.evaluate(
                    """(() => {
                      const second = document.querySelector('.disp-item[data-display-id="disp-2"]');
                      if (!second) throw new Error('second display button missing');
                      second.click();
                    })()""",
                    session,
                )
                deadline = time.monotonic() + 10.0
                while time.monotonic() < deadline and len(offer_requests) <= offers_before_switch:
                    time.sleep(0.05)
                switched_path = cdp.evaluate("location.pathname", session)
                if switched_path != "/display/disp-2":
                    raise RuntimeError(f"{mode_name}: display switch failed: {switched_path!r}")

                status_state["update"] = {"current": "2.4.0", "available": "2.5.0", "state": "installing"}
                cdp.evaluate("document.getElementById('reconnect').click()", session)
                installing_ok = False
                deadline = time.monotonic() + 5.0
                while time.monotonic() < deadline:
                    snap = cdp.evaluate(
                        """(() => {
                          const conn = document.getElementById('connection');
                          const sub = document.getElementById('connectionSub');
                          return {
                            visible: Boolean(conn && !conn.hidden),
                            text: conn?.textContent || '',
                            subVisible: Boolean(sub && !sub.hidden && sub.textContent.trim()),
                          };
                        })()""",
                        session,
                    )
                    if snap and snap["visible"] and snap["subVisible"] and "2.5.0" in snap["text"]:
                        installing_ok = True
                        break
                    time.sleep(0.05)
                if not installing_ok:
                    raise RuntimeError(f"{mode_name}: host update installing overlay did not appear")

                status_state["update"] = {"current": "2.4.0", "state": "error", "error": "simulated"}
                error_toast_ok = False
                deadline = time.monotonic() + 6.0
                while time.monotonic() < deadline:
                    toast_snap = cdp.evaluate(
                        """(() => {
                          const toast = document.getElementById('transferToast');
                          const text = document.getElementById('transferToastText')?.textContent || '';
                          return { visible: Boolean(toast && !toast.hidden), text };
                        })()""",
                        session,
                    )
                    if toast_snap and toast_snap["visible"] and "simulated" in toast_snap["text"]:
                        error_toast_ok = True
                        break
                    time.sleep(0.05)
                if not error_toast_ok:
                    raise RuntimeError(f"{mode_name}: host update error toast did not appear")

                with diag.lock:
                    errors = (
                        [f"console.error: {e}" for e in diag.console_errors]
                        + [f"pageerror: {e}" for e in diag.page_errors]
                        + [f"http: {e}" for e in diag.http_errors]
                    )
                if errors:
                    raise RuntimeError(f"{mode_name}: unavailable-storage browser errors: {errors!r}")
            finally:
                try:
                    cdp.call("Target.closeTarget", {"targetId": target})
                except Exception:
                    pass
                cdp.close()
    finally:
        status_state.clear()
        status_state.update(saved_status)
