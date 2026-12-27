"""Real-host black-box E2E check for Data Saver -> Auto H.264 resolution recovery."""

from __future__ import annotations

import time
import urllib.parse
from typing import Any

from . import CheckResult
from .cdp import CDPClient
from .web_harness import Diagnostics, close_cdp_target, open_cdp_target


def _with_h264_query(url: str) -> str:
    parts = urllib.parse.urlsplit(url)
    query = dict(urllib.parse.parse_qsl(parts.query, keep_blank_values=True))
    query["codec"] = "h264"
    return urllib.parse.urlunsplit((parts.scheme, parts.netloc, parts.path, urllib.parse.urlencode(query), parts.fragment))


def run_stream_mode_upgrade_smoke(cdp: CDPClient, url: str, timeout: float = 20.0) -> CheckResult:
    """Start H.264 in Data Saver after refresh-rate detection, switch live to Auto, assert full width on same peer."""
    target_id, sid = open_cdp_target(cdp)
    diag = Diagnostics()
    cdp.on_event(diag.handle_event)
    try:
        cdp.call("Page.addScriptToEvaluateOnNewDocument", {
            "source": """(() => {
              const OrigPC = window.RTCPeerConnection;
              window.__streamSmoke = { peers: 0, peer: null };
              if (!OrigPC) return;
              window.RTCPeerConnection = function(...args) {
                const pc = new OrigPC(...args);
                window.__streamSmoke.peers += 1;
                window.__streamSmoke.peer = pc;
                return pc;
              };
              window.RTCPeerConnection.prototype = OrigPC.prototype;
            })();""",
        }, session_id=sid)

        h264_url = _with_h264_query(url)
        cdp.call("Page.navigate", {"url": h264_url}, session_id=sid)

        # Wait for /api/status and seed Data Saver for the active display, then reload after refresh-rate detection.
        disp_info = cdp.evaluate(
            r"""(async () => {
              const res = await fetch('/api/status', { cache: 'no-store' });
              if (!res.ok) return null;
              const status = await res.json();
              const displays = Array.isArray(status.displays) ? status.displays : [];
              const m = location.pathname.match(/^\/display\/([^/]+)/);
              const routeId = m ? decodeURIComponent(m[1]) : null;
              const d = (routeId && displays.find((x) => x.id === routeId))
                || displays.find((x) => x.primary || x.isPrimary)
                || displays[0];
              if (!d) return null;
              localStorage.setItem('tailremote.lastDisplay', d.id);
              localStorage.setItem('tailremote.prefs', JSON.stringify({ dataSaver: true }));
              return { id: d.id, pixelWidth: Number(d.pixelWidth || d.width || 0), pixelHeight: Number(d.pixelHeight || d.height || 0) };
            })()""",
            sid,
        )
        if not isinstance(disp_info, dict) or not disp_info.get("id"):
            return CheckResult("4c. Stream Upgrade", False, "no display in /api/status")

        expected_w = int(disp_info.get("pixelWidth") or 0)
        min_expected_w = min(1920, expected_w) if expected_w > 0 else 1920

        # Reload with Data Saver persisted, wait past measureViewerHz() (400ms), then trigger a post-detection reconnect.
        cdp.call("Page.navigate", {"url": h264_url}, session_id=sid)
        time.sleep(0.65)
        cdp.evaluate("document.getElementById('reconnect')?.click()", sid)

        def read_video_stats() -> dict[str, Any]:
            return cdp.evaluate(
                """(async () => {
                  const s = window.__streamSmoke;
                  const pc = s?.peer;
                  if (!pc) return { peers: s?.peers || 0, frames: 0, width: 0, height: 0, state: 'none' };
                  const report = await pc.getStats();
                  let frames = 0, width = 0, height = 0;
                  for (const r of report.values()) {
                    if (r.type === 'inbound-rtp' && r.kind === 'video') {
                      frames = Number(r.framesDecoded || 0);
                      width = Number(r.frameWidth || 0);
                      height = Number(r.frameHeight || 0);
                    }
                  }
                  return { peers: s.peers, frames, width, height, state: pc.connectionState || '' };
                })()""",
                sid,
            ) or {}

        deadline = time.monotonic() + timeout
        ds_stats: dict[str, Any] = {}
        while time.monotonic() < deadline:
            ds_stats = read_video_stats()
            if ds_stats.get("frames", 0) >= 10 and ds_stats.get("width", 0) > 0:
                break
            time.sleep(0.2)
        if ds_stats.get("frames", 0) < 10:
            return CheckResult("4c. Stream Upgrade", False, f"Data Saver H.264 did not decode frames: {ds_stats!r}")

        peers_before = int(ds_stats.get("peers") or 0)
        frames_before = int(ds_stats.get("frames") or 0)

        cdp.evaluate(
            """(() => {
              document.getElementById('qualityButton').click();
              const btn = document.querySelector('#panel .segmented button');
              if (!btn) throw new Error('stream mode button missing');
              btn.click();
            })()""",
            sid,
        )

        upgrade_deadline = time.monotonic() + min(timeout, 12.0)
        after_stats: dict[str, Any] = {}
        while time.monotonic() < upgrade_deadline:
            after_stats = read_video_stats()
            if (
                after_stats.get("frames", 0) >= frames_before + 15
                and after_stats.get("width", 0) >= min_expected_w
            ):
                break
            time.sleep(0.25)

        same_session = int(after_stats.get("peers") or 0) == peers_before
        width_ok = int(after_stats.get("width") or 0) >= min_expected_w
        frames_ok = int(after_stats.get("frames") or 0) > frames_before
        with diag.lock:
            errors = list(diag.console_errors) + list(diag.page_errors) + list(diag.http_errors)

        ok = same_session and width_ok and frames_ok and not errors
        detail = (
            f"before={ds_stats.get('width')}x{ds_stats.get('height')}, "
            f"after={after_stats.get('width')}x{after_stats.get('height')} (min_w={min_expected_w}), "
            f"samePeer={same_session}, errors={len(errors)}"
        )
        return CheckResult("4c. Stream Upgrade", ok, detail)
    finally:
        try:
            cdp.evaluate(
                """(() => {
                  localStorage.setItem('tailremote.prefs', JSON.stringify({ dataSaver: false }));
                })()""",
                sid,
            )
        except Exception:
            pass
        close_cdp_target(cdp, target_id, sid)
