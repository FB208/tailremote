import AppKit
import IOKit
import ServiceManagement

@MainActor
final class HostController {
    static let localDeviceType: String = {
        let battery = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"))
        if battery != IO_OBJECT_NULL {
            IOObjectRelease(battery)
            return "laptop"
        }
        return "desktop"
    }()
    let displays: PlatformDisplays
    let transfer = PlatformTransfer()
    let dropProbe = DropTargetProbe()
    var nativeFileDrag = NativeFileDrag()

    init(displays: PlatformDisplays? = nil) {
        self.displays = displays ?? PlatformDisplays()
    }
    lazy var pasteAtAction: @MainActor (_ normX: Double, _ normY: Double, _ displayID: CGDirectDisplayID) async -> Bool = { [weak self] normX, normY, displayID in
        guard let self else { return false }
        return await self.dropProbe.pasteAt(normX: normX, normY: normY, displayID: displayID)
    }
    private var deviceName: String { Host.current().localizedName ?? "Mac" }
    var access: TSAccess?
    var networkError: String?
    var displayError: String?
    var directConfig: DirectNetworkConfig = SettingsStore.loadDirectNetwork()
    private var directListening = false
    var directError: String?
    var onDirectConfigChanged: ((DirectNetworkConfig, @escaping @MainActor (Error?) -> Void) -> Void)?
    private var directUpdating = false
    private var directWaiters: [@MainActor () -> Void] = []
    private var restoreTask: Task<Void, Never>?
    private var restoreTaskID: UInt64 = 0
    var displayRestoreDelay: Duration = .seconds(3)
    lazy var media: MediaEngine = {
        let engine = MediaEngine()
        engine.onAllSessionsClosed = { [weak self] in
            self?.scheduleDisplayRestore()
        }
        engine.onSessionCountChanged = { [weak self] count in
            if count > 0 { self?.cancelDisplayRestore() }
            self?.transfer.setWatching(count > 0)
        }
        transfer.onClipboardEvent = { [weak engine] json in
            engine?.broadcast(json)
        }
        AppUpdater.shared.onStateChanged = { [weak engine] update in
            if let data = try? JSONSerialization.data(withJSONObject: ["type": "host-update-state", "update": update]),
               let json = String(data: data, encoding: .utf8) {
                engine?.broadcast(json)
            }
        }
        return engine
    }()

    private func cancelDisplayRestore() {
        restoreTask?.cancel()
    }

    private func waitForCancelledDisplayRestore() async {
        while let task = restoreTask {
            task.cancel()
            await task.value
        }
    }

    func scheduleDisplayRestore() {
        let previous = restoreTask
        previous?.cancel()
        restoreTaskID &+= 1
        let id = restoreTaskID
        let delay = displayRestoreDelay
        restoreTask = Task { @MainActor [weak self] in
            defer {
                if self?.restoreTaskID == id { self?.restoreTask = nil }
            }
            if let previous { await previous.value }
            try? await Task.sleep(for: delay)
            guard let self, !Task.isCancelled, self.restoreTaskID == id, self.media.sessionCount == 0 else { return }
            await self.displays.restoreMatchedModes()
        }
    }

    @inline(never)
    private func buildNextDirectConfig(enabled: Bool?, port: UInt16?, rotateToken: Bool) throws -> DirectNetworkConfig {
        var next = directConfig
        if let enabled { next.enabled = enabled }
        if let port {
            guard port >= 1024, port != TSAccess.localPort, port != UInt16(TSAccess.remotePort) else {
                throw PlatformError("Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", status: 400)
            }
            next.port = port
        }
        if rotateToken || (next.enabled && next.token.isEmpty) {
            next.token = DirectNetworkConfig.generateToken()
        }
        return next
    }

    func updateDirect(
        enabled: Bool? = nil,
        port: UInt16? = nil,
        rotateToken: Bool = false,
        completion: @escaping @MainActor (Result<DirectNetworkConfig, Error>) -> Void
    ) {
        if directUpdating {
            directWaiters.append { [weak self] in
                guard let self else {
                    completion(.failure(PlatformError("Host unavailable.", status: 500)))
                    return
                }
                self.runUpdateDirect(enabled: enabled, port: port, rotateToken: rotateToken, completion: completion)
            }
            return
        }
        directUpdating = true
        runUpdateDirect(enabled: enabled, port: port, rotateToken: rotateToken, completion: completion)
    }

    private func finishDirectUpdate() {
        if directWaiters.isEmpty {
            directUpdating = false
        } else {
            let next = directWaiters.removeFirst()
            next()
        }
    }

    private func runUpdateDirect(
        enabled: Bool?,
        port: UInt16?,
        rotateToken: Bool,
        completion: @escaping @MainActor (Result<DirectNetworkConfig, Error>) -> Void
    ) {
        let next: DirectNetworkConfig
        do {
            next = try buildNextDirectConfig(enabled: enabled, port: port, rotateToken: rotateToken)
        } catch {
            directError = error.localizedDescription
            finishDirectUpdate()
            completion(.failure(error))
            return
        }
        let applySave: @MainActor (Error?) -> Void = { [weak self] changeError in
            guard let self else {
                completion(.failure(changeError ?? PlatformError("Host unavailable.", status: 500)))
                return
            }
            if let changeError {
                self.directError = changeError.localizedDescription
                self.finishDirectUpdate()
                completion(.failure(changeError))
                return
            }
            do {
                try SettingsStore.saveDirectNetwork(next)
                if !next.enabled || next.token != self.directConfig.token {
                    self.media.endDirectViewers()
                }
                self.directListening = next.enabled
                self.directConfig = next
                self.directError = nil
                self.finishDirectUpdate()
                completion(.success(next))
            } catch {
                let saveError = error
                let rollbackDone: @MainActor (Error?) -> Void = { [weak self] _ in
                    self?.directError = saveError.localizedDescription
                    self?.finishDirectUpdate()
                    completion(.failure(saveError))
                }
                if let onChanged = self.onDirectConfigChanged {
                    onChanged(self.directConfig, rollbackDone)
                } else {
                    rollbackDone(nil)
                }
            }
        }
        if let onChanged = onDirectConfigChanged {
            onChanged(next, applySave)
        } else {
            applySave(nil)
        }
    }

    func directStatusPayload(includeToken: Bool) -> [String: Any] {
        let ifaces = DirectNetwork.interfaces()
        let addresses = ifaces.map { iface -> [String: Any] in
            var row: [String: Any] = [
                "interface": iface.name,
                "address": iface.address,
                "label": iface.label,
                "url": DirectNetwork.baseURL(ip: iface.address, port: directConfig.port)
            ]
            if includeToken && !directConfig.token.isEmpty {
                row["shareUrl"] = DirectNetwork.shareURL(ip: iface.address, port: directConfig.port, token: directConfig.token)
                row["qrUrl"] = DirectNetwork.qrURL(ip: iface.address, port: directConfig.port, token: directConfig.token)
            }
            return row
        }
        var payload: [String: Any] = [
            "enabled": directConfig.enabled,
            "listening": directListening,
            "port": Int(directConfig.port),
            "addresses": addresses
        ]
        if let directError { payload["error"] = directError }
        if includeToken && !directConfig.token.isEmpty {
            payload["token"] = directConfig.token
            payload["urls"] = ifaces.map { DirectNetwork.shareURL(ip: $0.address, port: directConfig.port, token: directConfig.token) }
        }
        return payload
    }

    private static let supportedFrameRates = [30, 60, 90, 120]

    func isSameDeviceRequest(_ req: HostRequest) -> Bool {
        if req.local { return true }
        if req.direct { return false }
        return req.clientIP.map { access?.addresses.contains($0) == true } == true
    }

    private static func normalizeClientIP(_ raw: String?) -> String? {
        guard let raw else { return nil }
        var value = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if value.hasPrefix("["), value.hasSuffix("]") {
            value = String(value.dropFirst().dropLast())
        }
        guard !value.isEmpty else { return nil }
        let lowered = value.lowercased()
        if lowered.hasPrefix("::ffff:") {
            let tail = String(lowered.dropFirst(7))
            let parts = tail.split(separator: ".")
            if parts.count == 4, parts.allSatisfy({ Int($0).map({ (0...255).contains($0) }) ?? false }) {
                return tail
            }
        }
        return lowered
    }

    private func authorizeSessionAccess(_ req: HostRequest, sessionID: String) throws {
        if req.local { return }
        let callerIP = Self.normalizeClientIP(req.clientIP)
        if media.sessionAccess(sessionID: sessionID, callerIP: callerIP, direct: req.direct) == .forbidden {
            throw PlatformError("Session access denied.", status: 403)
        }
    }

    @inline(never)
    private func handleSyncRoute(_ req: HostRequest) throws -> Any? {
        switch (req.method, req.path) {
        case ("GET", "/api/device"):
            var devicePayload: [String: Any] = [
                "service": "tailremote",
                "name": deviceName,
                "deviceType": Self.localDeviceType,
                "viewing": media.hasViewer(address: req.clientIP),
            ]
            if !req.direct {
                devicePayload["lan"] = WakeOnLAN.activeLANInterfaces().map(\.dictionary)
            }
            return devicePayload
        case ("GET", "/api/control-state"):
            return ["viewing": media.hasViewer(address: req.clientIP)]
        case ("POST", "/api/control-state"):
            media.endViewers(address: req.clientIP)
            return ["viewing": false]
        case ("POST", "/api/update/install"):
            guard AppUpdater.shared.installAvailableForRemote() else {
                throw PlatformError("No update available.", status: 409)
            }
            return ["update": AppUpdater.shared.remoteStatusPayload()]
        case ("DELETE", let p) where p.hasPrefix("/api/sessions/"):
            let sessionID = String(p.dropFirst("/api/sessions/".count))
            try authorizeSessionAccess(req, sessionID: sessionID)
            media.close(sessionID: sessionID)
            return [:] as [String: String]
        case ("GET", "/api/clipboard"):
            return ["text": transfer.clipboardText()]
        default:
            return nil
        }
    }

    @inline(never)
    private func buildStatusPayload(_ req: HostRequest, sessions: [[String: Any]]) -> [String: Any] {
        let permissions = PlatformPermissions.status()
        let localLANs = WakeOnLAN.activeLANInterfaces()
        var status: [String: Any] = [
            "name": deviceName,
            "platform": "macos",
            "url": access?.url.absoluteString as Any,
            "sameDevice": isSameDeviceRequest(req),
            "networkError": networkError as Any, "displayError": displayError as Any,
            "screenRecording": permissions["screen"] ?? false,
            "accessibility": permissions["control"] ?? false,
            "launchAtLogin": SMAppService.mainApp.status == .enabled,
            "connections": media.sessionCount, "sessions": sessions,
            "displays": displays.list(),
            "codecs": media.supportedCodecs, "localSettings": req.local,
            "update": AppUpdater.shared.remoteStatusPayload(),
            "direct": directStatusPayload(includeToken: req.local),
            "lan": localLANs.map(\.dictionary)
        ]
        if !req.direct {
            let wakeable = wakeablePeersPayload(localLANs: localLANs)
            if !wakeable.isEmpty { status["wakeablePeers"] = wakeable }
        }
        if let error = media.lastSessionError { status["lastSessionError"] = error }
        return status
    }

    @inline(never)
    private func handleWake(_ req: HostRequest) async throws -> Any {
        guard !req.direct else { throw PlatformError("Tailnet access required.", status: 403) }
        let body = try JSONObject.decode(req.body)
        let localName = deviceName
        if req.local, let peerQuery = try JSONObject.optString(body, "peer"), !peerQuery.isEmpty {
            let cached = WakeOnLAN.findCachedPeer(matching: peerQuery)
            let targetInterfaces = WakeOnLAN.resolveInterfaces(for: peerQuery, cached: cached)
            if !targetInterfaces.isEmpty {
                let localLANs = WakeOnLAN.activeLANInterfaces()
                let hasLocalMatch = targetInterfaces.contains {
                    WakeOnLAN.matchesSubnet(interfaces: localLANs, subnet: $0.subnet, ip: $0.ip)
                }
                let accessPeers = access?.peers
                let result: WakeResult = try await withCheckedThrowingContinuation { cont in
                    DispatchQueue.global(qos: .userInitiated).async {
                        let discovered = hasLocalMatch ? [] : ((try? PeerDiscovery.discoverSync(recent: [:], nodes: accessPeers)) ?? [])
                        cont.resume(with: Result {
                            try WakeOnLAN.wakeInterfaces(
                                targetInterfaces, onlinePeers: discovered, localDeviceName: localName, localLANs: localLANs
                            )
                        })
                    }
                }
                return ["ok": true, "mac": result.mac, "via": result.via, "relayed": result.relayed]
            } else if let mac = WakeOnLAN.normalizeMAC(peerQuery) {
                try WakeOnLAN.sendMagicPacket(mac: mac, broadcast: nil)
                return ["ok": true, "mac": mac, "via": localName, "relayed": false]
            } else {
                throw PlatformError("No cached MAC address found for '\(peerQuery)'.", status: 404)
            }
        }
        guard let rawMAC = body["mac"] as? String, let mac = WakeOnLAN.normalizeMAC(rawMAC) else {
            throw PlatformError("Invalid MAC address. Expected XX:XX:XX:XX:XX:XX.", status: 400)
        }
        try WakeOnLAN.sendMagicPacket(mac: mac, broadcast: try JSONObject.optString(body, "broadcast"))
        return ["ok": true, "mac": mac, "via": localName, "relayed": false]
    }

    @inline(never)
    private func parseDirectPost(_ req: HostRequest) throws -> (enabled: Bool?, port: UInt16?, rotateToken: Bool) {
        guard req.local else { throw PlatformError("Local access required.", status: 403) }
        let body = try JSONObject.decode(req.body)
        let enabled = try JSONObject.optBool(body, "enabled")
        let rotateToken = try JSONObject.optBool(body, "rotateToken") == true
        var portValue: UInt16?
        if let p = try JSONObject.optInt(body, "port") {
            guard (1024...65535).contains(p) else {
                throw PlatformError("Direct port must be between 1024 and 65535.", status: 400)
            }
            portValue = UInt16(p)
        }
        return (enabled, portValue, rotateToken)
    }

    private struct ParsedOffer {
        let sdp: String
        let display: CGDirectDisplayID
        let fallbackDisplay: [String: Any]?
        let fps: Int
        let audio: Bool
        let maxBitrateMbps: Int?
        let showCursor: Bool
        let codec: String?
        let preferredCodec: String?
        let hevcLevel: Int?
        let maxCaptureSize: (width: Int, height: Int)?
        let trace: Bool
        let switchDirection: Bool
        let clientID: String?
    }

    // 解析 WebRTC Offer 请求，当目标显示器不存在时自动回退至可用主显示器
    @inline(never)
    private func parseOffer(_ req: HostRequest) throws -> ParsedOffer {
        PlatformPower.wakeDisplay()
        let o = try JSONObject.decode(req.body)
        guard let sdp = o["sdp"] as? String,
              let displayID = o["displayID"] as? String,
              let fps = JSONObject.int(o, "fps"),
              let audio = JSONObject.bool(o, "audio") else {
            throw PlatformError("Invalid offer payload.", status: 400)
        }
        let display: CGDirectDisplayID
        let fallbackDisplay: [String: Any]?
        if let resolved = displays.resolve(displayID) {
            display = resolved
            fallbackDisplay = nil
        } else {
            let available = displays.list()
            guard let chosenRow = available.first(where: { ($0["primary"] as? Bool) == true }) ?? available.first,
                  let chosenIDStr = chosenRow["id"] as? String,
                  let resolved = displays.resolve(chosenIDStr) else {
                throw PlatformError("This display is unavailable.", status: 404)
            }
            display = resolved
            fallbackDisplay = chosenRow
        }
        guard Self.supportedFrameRates.contains(fps) else {
            throw PlatformError("Unsupported frame rate.", status: 400)
        }
        let maxBitrateMbps = try JSONObject.optInt(o, "maxBitrateMbps")
        let showCursor = try JSONObject.optBool(o, "showCursor") == true
        let codec = try JSONObject.optString(o, "codec")
        let preferredCodec = try JSONObject.optString(o, "preferredCodec")
        let hevcLevel = try JSONObject.optInt(o, "hevcLevel")
            .flatMap { CaptureLimits.hevcLevels.keys.contains($0) ? $0 : nil }
        let rawMaxWidth = try JSONObject.optInt(o, "maxWidth")
        let rawMaxHeight = try JSONObject.optInt(o, "maxHeight")
        let maxCaptureSize: (width: Int, height: Int)? =
            if let mw = rawMaxWidth, let mh = rawMaxHeight, mw > 0, mh > 0 {
                (width: max(320, mw), height: max(320, mh))
            } else {
                nil
            }
        let trace = try JSONObject.optBool(o, "trace") == true
        let switchDirection = (try JSONObject.optBool(o, "switchDirection") == true) && !req.direct
        let rawClientID = try JSONObject.optString(o, "clientId")?.trimmingCharacters(in: .whitespacesAndNewlines)
        let clientID: String? = rawClientID.flatMap { $0.isEmpty ? nil : String($0.prefix(64)) }
        return ParsedOffer(
            sdp: sdp, display: display, fallbackDisplay: fallbackDisplay, fps: fps, audio: audio,
            maxBitrateMbps: maxBitrateMbps, showCursor: showCursor,
            codec: codec, preferredCodec: preferredCodec, hevcLevel: hevcLevel,
            maxCaptureSize: maxCaptureSize, trace: trace, switchDirection: switchDirection,
            clientID: clientID
        )
    }

    @inline(never)
    private func handleOffer(_ req: HostRequest) async throws -> Any {
        if req.direct {
            guard directConfig.enabled, req.directToken == directConfig.token else {
                throw PlatformError("Direct access has expired.", status: 401)
            }
        }
        guard !isSameDeviceRequest(req) else {
            throw PlatformError("This is your own Mac. Choose another desktop from the TailRemote menu.", status: 409)
        }
        do {
            let parsed = try parseOffer(req)
            let hostIPs: [String]
            let viewer: TSAccess.Node?
            if req.direct {
                guard let hostIP = DirectNetwork.resolveHostIP(hostHeader: req.hostHeader, clientIP: req.clientIP) else {
                    throw PlatformError("No active IPv4 interface available for Direct Network.", status: 500)
                }
                hostIPs = [hostIP]
                viewer = nil
            } else {
                let link: TSAccess.Link
                if let cached = try access?.cachedLink(from: req.clientIP) {
                    link = cached
                } else {
                    link = try await withCheckedThrowingContinuation { cont in
                        TSAccess.link(from: req.clientIP) { cont.resume(with: $0) }
                    }
                }
                hostIPs = link.hostIPs
                viewer = link.viewer
            }
            let result = try await media.answer(
                sdp: parsed.sdp, displayID: parsed.display, fps: parsed.fps,
                maxBitrateMbps: parsed.maxBitrateMbps, showCursor: parsed.showCursor,
                codec: parsed.codec, preferredCodec: parsed.preferredCodec, hevcLevel: parsed.hevcLevel,
                maxCaptureSize: parsed.maxCaptureSize, audio: parsed.audio,
                hostIPs: hostIPs, viewer: viewer, direct: req.direct,
                ownerClientIP: Self.normalizeClientIP(req.clientIP),
                switchDirection: parsed.switchDirection, clientID: parsed.clientID, trace: parsed.trace
            )
            var answerPayload: [String: Any] = ["sessionID": result.sessionID, "sdp": result.sdp]
            if let fallback = parsed.fallbackDisplay {
                answerPayload["display"] = fallback
            }
            return answerPayload
        } catch {
            media.lastSessionError = error.localizedDescription
            throw error
        }
    }

    @inline(never)
    private func handleSessionPost(_ req: HostRequest) async throws -> Any {
        let parts = req.path.split(separator: "/")
        guard parts.count == 4 else { throw PlatformError("Unknown endpoint.", status: 404) }
        let sessionID = String(parts[2])
        let action = parts[3]
        guard action == "audio" || action == "stream" || action == "display" else {
            throw PlatformError("Unknown endpoint.", status: 404)
        }
        try authorizeSessionAccess(req, sessionID: sessionID)
        let body = try JSONObject.decode(req.body)
        if action == "audio" {
            guard let sdp = body["sdp"] as? String else {
                throw PlatformError("Invalid audio offer.", status: 400)
            }
            guard let answer = try await media.enableAudio(sessionID: sessionID, sdp: sdp) else {
                throw PlatformError("Session closed.", status: 404)
            }
            return ["sdp": answer]
        } else if action == "stream" || action == "display" {
            let targetDisplay: CGDirectDisplayID?
            if action == "display" {
                guard let requested = try JSONObject.optString(body, "displayId"),
                      let resolved = displays.resolve(requested) else {
                    throw PlatformError("Display not found.", status: 404)
                }
                targetDisplay = resolved
            } else {
                targetDisplay = nil
            }
            let maxBitrateMbps = try JSONObject.optInt(body, "maxBitrateMbps")
            let updateBitrate = try JSONObject.optBool(body, "updateBitrate") == true
            let fps = try JSONObject.optInt(body, "fps")
            let showCursor = try JSONObject.optBool(body, "showCursor")
            if let fps, !Self.supportedFrameRates.contains(fps) {
                throw PlatformError("Unsupported frame rate.", status: 400)
            }
            let ok: Bool
            if let targetDisplay {
                ok = try await media.switchDisplay(
                    sessionID: sessionID, displayID: targetDisplay,
                    maxBitrateMbps: maxBitrateMbps, updateBitrate: updateBitrate,
                    fps: fps, showCursor: showCursor
                )
            } else {
                ok = try await media.updateStream(
                    sessionID: sessionID, maxBitrateMbps: maxBitrateMbps,
                    updateBitrate: updateBitrate, fps: fps, showCursor: showCursor
                )
            }
            guard ok else { throw PlatformError("Session closed.", status: 404) }
            return [:] as [String: String]
        }
        throw PlatformError("Unknown endpoint.", status: 404)
    }

    @inline(never)
    private func handleDropTarget(_ req: HostRequest) async throws -> Any {
        let x: Double?, y: Double?, displayParam: String?
        if req.method == "POST" {
            let payload = try JSONObject.decode(req.body)
            x = JSONObject.double(payload, "x")
            y = JSONObject.double(payload, "y")
            displayParam = payload["display"] as? String
        } else {
            x = req.query["x"].flatMap(Double.init)
            y = req.query["y"].flatMap(Double.init)
            displayParam = req.query["display"]
        }
        guard let normX = x, let normY = y, normX.isFinite, normY.isFinite else {
            throw PlatformError("Supply finite x and y coordinates.", status: 400)
        }
        let displayID = displayParam.flatMap { displays.resolve($0) } ?? CGMainDisplayID()
        let probed = await dropProbe.probe(normX: normX, normY: normY, displayID: displayID)
        if probed.kind == "folder", let folderPath = probed.path {
            transfer.registerProbedFolder(folderPath)
        }
        return probed.jsonObject
    }

    @inline(never)
    private func handleClipboardPost(_ req: HostRequest) async throws -> Any {
        let payload = try JSONObject.decode(req.body)
        let html = payload["html"] as? String
        let text = payload["text"] as? String
        if html != nil || text != nil {
            try transfer.setClipboardContent(text: text, html: html)
            return [:] as [String: String]
        }
        guard let files = payload["files"] as? [String] else {
            throw PlatformError("Expected clipboard text, html, or files.", status: 400)
        }
        if payload["paste"] as? Bool == true,
           let normX = JSONObject.double(payload, "x"),
           let normY = JSONObject.double(payload, "y"),
           normX.isFinite, normY.isFinite {
            let resolved = try transfer.resolveClipboardFiles(files)
            let displayID = (payload["display"] as? String).flatMap { displays.resolve($0) } ?? CGMainDisplayID()
            let result = await nativeFileDrag.performDropWithFallback(
                urls: resolved.map(\.url),
                at: normX,
                normY: normY,
                displayID: displayID
            ) { [weak self] in
                guard let self else { return false }
                self.transfer.writeClipboardFiles(resolved)
                return await self.pasteAtAction(normX, normY, displayID)
            }
            if result.pending {
                return ["pasted": false, "dropped": false, "pending": true]
            }
            return ["pasted": result.pasted, "dropped": result.dropped]
        }
        try transfer.setClipboardFiles(files)
        return [:] as [String: String]
    }

    private func runDisplayMutation(_ body: () async throws -> Void) async throws {
        let hadPendingRestore = restoreTask != nil
        await waitForCancelledDisplayRestore()
        do {
            try await body()
        } catch {
            if hadPendingRestore && media.sessionCount == 0 && restoreTask == nil { scheduleDisplayRestore() }
            throw error
        }
    }

    @inline(never)
    private func handleDisplaysPost(_ req: HostRequest) async throws -> Any {
        let v = try JSONObject.decode(req.body)
        guard let width = JSONObject.int(v, "width"),
              let height = JSONObject.int(v, "height"),
              let hiDPI = JSONObject.bool(v, "hiDPI") else {
            throw PlatformError("Supply width, height and hiDPI.", status: 400)
        }
        _ = try PlatformDisplays.validatedVirtualLogicalSize(width: width, height: height, hiDPI: hiDPI)
        try await runDisplayMutation {
            try await displays.setVirtual(width: width, height: height, hiDPI: hiDPI)
        }
        displayError = nil
        guard let id = displays.resolve("virtual"), let row = displays.row(id) else {
            throw PlatformError("The virtual display is unavailable.", status: 500)
        }
        return row
    }

    @inline(never)
    private func handleDisplayDelete(_ req: HostRequest) async throws -> Any {
        let id = String(req.path.dropFirst("/api/displays/".count))
        guard displays.list().contains(where: { $0["isVirtual"] as? Bool == true && $0["id"] as? String == id }) else {
            throw PlatformError("Virtual display not found.", status: 404)
        }
        try await runDisplayMutation {
            try displays.removeVirtual()
        }
        return [:] as [String: String]
    }

    @inline(never)
    private func handleDisplayModePost(_ req: HostRequest) async throws -> Any {
        let path = req.path.split(separator: "/")
        guard path.count == 4, let id = displays.resolve(String(path[2])) else {
            throw PlatformError("This display is unavailable.", status: 404)
        }
        let mode = try JSONObject.decode(req.body)
        let isRestore = try JSONObject.optBool(mode, "restore") == true
        let target: (width: Int, height: Int, hiDPI: Bool)?
        if isRestore {
            target = nil
        } else if let width = try JSONObject.optInt(mode, "width"),
                  let height = try JSONObject.optInt(mode, "height"),
                  let hiDPI = try JSONObject.optBool(mode, "hiDPI") {
            guard width > 0, height > 0 else {
                throw PlatformError("The display size must be positive.", status: 400)
            }
            if id == displays.resolve("virtual") {
                _ = try PlatformDisplays.validatedVirtualLogicalSize(width: width, height: height, hiDPI: hiDPI)
            }
            target = (width, height, hiDPI)
        } else {
            throw PlatformError("Supply width, height and hiDPI, or request restore.", status: 400)
        }
        try await runDisplayMutation {
            if let target {
                try await displays.match(id, width: target.width, height: target.height, hiDPI: target.hiDPI)
            } else {
                try await displays.restoreMode(id)
            }
        }
        await media.refreshDisplayGeometry(displayID: id)
        guard let row = displays.row(id) else { throw PlatformError("This display is unavailable.", status: 404) }
        return row
    }

    func handle(_ req: HostRequest) async -> HostResponse {
        do {
            if req.method == "GET" && req.path == "/api/clipboard/image" {
                guard let png = transfer.clipboardImage(), !png.isEmpty else {
                    return .error("Clipboard image unavailable.", status: 404)
                }
                return HostResponse(status: 200, type: "image/png", body: png)
            }
            if let syncPayload = try handleSyncRoute(req) {
                return try .json(syncPayload)
            }
            let response: Any
            switch (req.method, req.path) {
            case ("GET", "/api/status"):
                let sessions = await media.sessionSummaries()
                response = buildStatusPayload(req, sessions: sessions)
            case ("POST", "/api/wake"):
                response = try await handleWake(req)
            case ("POST", "/api/update/check"):
                guard req.local else { throw PlatformError("Local access required.", status: 403) }
                let checkError: String? = await withCheckedContinuation { cont in
                    AppUpdater.shared.checkForUpdates(manual: true, showAlerts: false) { cont.resume(returning: $0) }
                }
                var payload: [String: Any] = ["ok": checkError == nil, "update": AppUpdater.shared.remoteStatusPayload()]
                if let checkError { payload["error"] = checkError }
                response = payload
            case ("POST", "/api/direct"):
                let parsed = try parseDirectPost(req)
                _ = try await withCheckedThrowingContinuation { (cont: CheckedContinuation<DirectNetworkConfig, Error>) in
                    updateDirect(enabled: parsed.enabled, port: parsed.port, rotateToken: parsed.rotateToken) { cont.resume(with: $0) }
                }
                response = directStatusPayload(includeToken: true)
            case ("POST", "/api/offer"):
                response = try await handleOffer(req)
            case ("POST", let p) where p.hasPrefix("/api/sessions/"):
                response = try await handleSessionPost(req)
            case ("GET", let p) where p.hasPrefix("/api/sessions/") && p.hasSuffix("/stats"):
                let path = p.split(separator: "/")
                guard path.count == 4 else {
                    throw PlatformError("Session closed.", status: 404)
                }
                let sessionID = String(path[2])
                try authorizeSessionAccess(req, sessionID: sessionID)
                guard let stats = await media.stats(sessionID: sessionID) else {
                    throw PlatformError("Session closed.", status: 404)
                }
                response = stats
            case ("GET", "/api/drop-target"), ("POST", "/api/drop-target"):
                response = try await handleDropTarget(req)
            case ("POST", "/api/clipboard"):
                response = try await handleClipboardPost(req)
            case ("POST", "/api/displays"):
                response = try await handleDisplaysPost(req)
            case ("DELETE", let p) where p.hasPrefix("/api/displays/"):
                response = try await handleDisplayDelete(req)
            case ("POST", let p) where p.hasPrefix("/api/displays/") && p.hasSuffix("/mode"):
                response = try await handleDisplayModePost(req)
            default:
                throw PlatformError("Unknown endpoint.", status: 404)
            }
            return try .json(response)
        } catch is ReverseControlActive {
            return .error("Another device is already controlling this host.", status: 409, code: "reverse-control")
        } catch let error as PlatformError {
            return .error(error.localizedDescription, status: error.status)
        } catch {
            return .error(error.localizedDescription, status: 500)
        }
    }

    private func wakeablePeersPayload(localLANs: [LANInterface]) -> [[String: Any]] {
        guard !localLANs.isEmpty else { return [] }
        let cached = WakeOnLAN.loadCachedPeers()
        guard !cached.isEmpty else { return [] }
        let peersByID = Dictionary(uniqueKeysWithValues: (access?.peers ?? []).map { ($0.ID, $0) })
        return cached.values
            .compactMap { entry -> [String: Any]? in
                let node = peersByID[entry.id]
                guard node?.Online != true else { return nil }
                guard let matched = entry.lan.first(where: {
                    WakeOnLAN.matchesSubnet(interfaces: localLANs, subnet: $0.subnet, ip: $0.ip)
                }) else { return nil }
                var item: [String: Any] = [
                    "id": entry.id,
                    "name": entry.name,
                    "mac": matched.mac,
                    "broadcast": matched.broadcast,
                    "subnet": matched.subnet
                ]
                if let dt = entry.deviceType, !dt.isEmpty { item["deviceType"] = dt }
                if let rawLastSeen = node?.LastSeen, PeerDiscovery.parseRFC3339(rawLastSeen) != nil {
                    item["lastSeen"] = rawLastSeen
                }
                return item
            }
            .insertionSorted {
                let lhs = ($0["name"] as? String) ?? ""
                let rhs = ($1["name"] as? String) ?? ""
                return lhs.localizedStandardCompare(rhs) == .orderedAscending
            }
    }
}
