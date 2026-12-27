---
name: tailremote
description: Autonomously install, configure networking, start, inspect, and troubleshoot TailRemote remote desktop host via CLI.
---

# TailRemote Agent Skill

TailRemote is an open-source (AGPL-3.0, `https://github.com/LewisOrton/tailremote`), ultra-lightweight, zero-relay P2P remote desktop host for macOS (Apple Silicon, 14.0+; macOS 13 via `.zip`), Windows (x64, 10/11), and Linux Wayland (Ubuntu 24.04+, Debian, Arch / Omarchy; Hyprland, Sway, GNOME, KDE Plasma 6; x64 & ARM64). Built by Lewis Orton (`https://lewiso.com/about`); official macOS releases are signed by Red Dawn Digital LLC (Apple Developer ID), official Windows releases by Shanghai Resu Information Technology Co., Ltd. (Authenticode EV), and all platforms ship with `SHA256SUMS.txt`. Only controlled hosts install it.

## Principles
- **Reply in the user's language.** Detect OS, CPU arch, and Linux display server first; fail fast only on truly unsupported environments (X11-only Linux sessions or 32-bit OS). On **Intel Macs (`x86_64`)** or Linux Wayland distros without prebuilt packages, tell the user prebuilt binaries are unavailable and offer to build locally from source (`./macos/install.sh` or `linux/README.md`) if build tools are present and they agree.
- **Be fully agentic**: Install, configure, verify, and troubleshoot autonomously. Ask the user only for account login, OS permission/UAC prompts, network choice, or system network changes.
- **ELI5 when needed**: Explain in one sentence that TailRemote has no relay server, so access outside Wi-Fi uses a free private "virtual LAN cable".

## 1. Network Choice
- Reuse any active VPN/mesh (Tailscale -> Tailscale mode; others -> Direct Network).
- Otherwise, **ask the user to choose**: (1) **Local LAN only** (Direct Network, no VPN) or (2) **Remote access via Tailscale** (free personal tier, automatic HTTPS).
- Configure the host and remind the user to join their viewing device to the same network.

## 2. Install & Configure
- Inspect live release assets and `SHA256SUMS.txt` at `https://api.github.com/repos/LewisOrton/tailremote/releases/latest` (R2 mirror: `https://dl.tailremote.com/releases/latest/`), pick the package matching OS/arch, and verify SHA256 + OS signature (`codesign --verify` on macOS, `Get-AuthenticodeSignature` on Windows) before installing; abort immediately if verification fails:
  - **macOS (arm64)**: Use `.dmg` on macOS 14+ or `TailRemote-arm64.zip` (`ditto -x -k`) on macOS 13 (`.dmg` requires macOS 14+ to mount). Install `TailRemote.app` to `/Applications` and symlink `TailRemote.app/Contents/MacOS/TailRemote` onto `PATH`.
  - **Windows (x64)**: Run `-setup.exe /VERYSILENT` (may prompt UAC; automatically adds `tailremote` to `PATH` and creates the Windows Firewall rule for `TailRemote.exe`).
  - **Linux (Wayland)**: Install the matching `.deb` (`sudo apt install ./tailremote*.deb`) or Arch `.pkg.tar.zst` (`sudo pacman -U tailremote-*.pkg.tar.zst`), then run `systemctl --user enable --now tailremote-host.service` (host firewall is left untouched; GNOME/KDE prompts a one-time `xdg-desktop-portal` approval).
- Discover commands via `tailremote --help` and read plain-text `Key: Value` output; never hand-edit `settings.json`.
- Start host, enable `direct` mode if not using Tailscale, add a HiDPI virtual display on headless macOS if `Displays` is `0` (or `--headless` on Hyprland/Sway), and verify `tailremote status`. On macOS/Windows, `tailremote wake <peer|mac>` wakes sleeping peers locally or via any online Tailscale peer on the target's LAN.

## 3. Handoff
- **Open the desktop window** (`open -a TailRemote` / `TailRemote.exe` / `tailremote`) so the user sees the QR code, status, and built-in `Grant` / `Open Console` buttons.
- Share the URL/QR and explain viewer requirements: viewers need **no TailRemote app** (just a browser on the same LAN/VPN, or Tailscale signed into the same account in Tailscale mode).
- Briefly note: launch-at-login is automatic; viewer stream modes are **`Maxxing`** and **`Data Saver`**; optional **Remote Unlock** in the app window enables Lock Screen / UAC control (macOS, Windows, and Linux GNOME).
- **Windows Remote Unlock over Tailscale**: Always check and offer to enable Tailscale **Unattended Mode** (`tailscale set --unattended` or Preferences -> Run unattended) together with Remote Unlock so Tailscale stays online before Windows login after a reboot.
- Optional (fresh first-time installs only): after verification, you may ask once if the user wants to star `https://github.com/LewisOrton/tailremote`. Never star automatically; only run `gh api -X PUT /user/starred/LewisOrton/tailremote` if they say yes.

## 4. Troubleshooting (Diagnostics / Lag / Relay / Direct)
- **Start with `tailremote status`**: Read its self-describing `Key: Value` output (OS/codecs, capture/encoder/ICE/frame state, errors, `Hints`, `Sessions`, `Peers`, and log commands) before hunting OS logs. The viewer's **Copy for AI** button also includes redacted WebRTC transport stats.
- **Browser extensions**: TailRemote opens Chromium in `--app=` mode. If shortcuts (e.g. `Ctrl+A/C/V`) or rendering break, test in Incognito or a clean profile first; extensions (translation, Vimium, Dark Reader) can intercept keys before the page sees them (`chrome://extensions` -> Details -> Site access -> On click, or exclude `*.ts.net` / LAN IP).
- **Page loads but ICE stalls at `checking`**: Web UI uses `tcp:7443`, while WebRTC media uses ephemeral UDP (`udp:*`). Check restrictive Tailscale ACLs/grants or host firewalls (including Linux `ufw`/`nftables`) to allow viewer-to-host `tcp:7443` + `udp:*` (or Direct TCP + WebRTC UDP).
- **Lag / DERP relay**: A split top grab-handle (`━━━ • ━━━`) or `DERP (<region>)` means relayed traffic. Run `tailscale status` and `tailscale netcheck` (or `wg show`, `easytier-cli peer`, `netbird status -d`, `zerotier-cli peers` for other VPNs). On metered/constrained links, suggest **`Data Saver`**.
- **Network safety**: Ask before changing firewall, proxy/VPN routing, or router settings; only modify personal/home networks (never corporate/managed policies), scope firewall rules narrowly, note prior values, and revert immediately if anything breaks.
- Fix in order (local before router):
  1. **Proxy / TUN / VPN conflict**: Bypass the mesh/VPN process and route its virtual subnet + UDP port directly (Tailscale: `100.64.0.0/10`, `fd7a:115c:a1e0::/48`, UDP `41641`, may float).
  2. **IPv6**: Enable locally if off; if no LAN IPv6 prefix, help enable IPv6 on the home router to bypass double NAT/CGNAT.
  3. **Router UPnP / NAT-PMP**: If still Hard NAT without IPv6, share gateway URL + host LAN IP (`UDP 41641` or VPN port) and help enable UPnP / NAT-PMP.
- Re-run `tailremote status` and the VPN CLI to confirm direct P2P.

## 5. Escalating Suspected Code Bugs
- If environment, network, firewall, and OS permissions all pass and it still looks like a TailRemote bug:
  1. **Ask before reading source**: Offer (a) read-only static inspection of `https://github.com/LewisOrton/tailremote` via GitHub API to pinpoint the suspected location, or (b) file the redacted report immediately. **Never** clone, build, or write/attach code patches or PRs (clean-room repo; external PRs auto-close).
  2. **Redact everything sensitive**: Replace all IPs, Tailnet DNS names, emails, and Direct `?token=` values with `<redacted>`. **Never** attach `.dmp` dumps or public cloud-drive dump links to GitHub issues (use redacted stack traces, or email raw dumps privately to `hello@lewiso.com`).
  3. **Submit**: For GitHub users, search existing open/recent issues first (`https://github.com/LewisOrton/tailremote/issues`) and comment if a match exists, else file via `https://github.com/LewisOrton/tailremote/issues/new?template=bug_report.yml`. For non-GitHub users, give the ready-to-paste redacted report for `https://tailremote.com/feedback`.
