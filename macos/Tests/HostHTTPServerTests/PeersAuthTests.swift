import Darwin
import Foundation
import XCTest
@testable import TailRemote

final class PeersAuthTests: XCTestCase {
    private var root: URL!
    private var server: HostHTTPServer?
    private var runTask: Task<Void, Error>?

    override func tearDown() async throws {
        if let server { await server.stop() }
        runTask?.cancel()
        server = nil
        runTask = nil
        if let root { try? FileManager.default.removeItem(at: root) }
        root = nil
        try await super.tearDown()
    }

    private func unusedPort() throws -> UInt16 {
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        XCTAssertGreaterThanOrEqual(fd, 0)
        defer { Darwin.close(fd) }
        var addr = sockaddr_in()
        addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_addr.s_addr = inet_addr("127.0.0.1")
        addr.sin_port = 0
        let bound = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                Darwin.bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        XCTAssertEqual(bound, 0)
        var len = socklen_t(MemoryLayout<sockaddr_in>.size)
        let got = withUnsafeMutablePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                getsockname(fd, $0, &len)
            }
        }
        XCTAssertEqual(got, 0)
        return UInt16(bigEndian: addr.sin_port)
    }

    private func request(
        _ path: String,
        method: String = "GET",
        hostHeader: String,
        headers: [String: String] = [:],
        body: Data = Data(),
        on port: UInt16
    ) throws -> WireResponse {
        let client = try TCPClient(host: "127.0.0.1", port: port)
        var lines = ["\(method) \(path) HTTP/1.1", "Host: \(hostHeader)", "Connection: close"]
        for (k, v) in headers { lines.append("\(k): \(v)") }
        if !body.isEmpty { lines.append("Content-Length: \(body.count)") }
        try client.write(lines.joined(separator: "\r\n") + "\r\n\r\n")
        if !body.isEmpty { try client.write(body) }
        return try client.response()
    }

    private func assertPeerPayload(_ data: Data) throws {
        let obj = try JSONSerialization.jsonObject(with: data)
        let arr = try XCTUnwrap(obj as? [[String: Any]])
        XCTAssertEqual(arr.count, 2)
        let row = try XCTUnwrap(arr.first { $0["id"] as? String == "peer-1" })
        XCTAssertEqual(row["deviceId"] as? String, "01234567-89ab-cdef-0123-456789abcdef")
        XCTAssertEqual(row["name"] as? String, "Studio")
        XCTAssertEqual(row["dns"] as? String, "studio.ts.net")
        XCTAssertEqual(row["os"] as? String, "macOS")
        XCTAssertEqual(row["url"] as? String, "https://studio.ts.net:7443")
        XCTAssertEqual(row["deviceType"] as? String, "desktop")
        XCTAssertEqual(row["available"] as? Bool, true)
        XCTAssertEqual(row["canWake"] as? Bool, true)
        XCTAssertEqual(row["viewing"] as? Bool, false)

        let legacyRow = try XCTUnwrap(arr.first { $0["id"] as? String == "peer-legacy" })
        XCTAssertNil(legacyRow["deviceId"])
    }

    func testPeersEndpointAuthBoundaries() async throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("TailRemote-peers-auth-\(UUID())")
        let webRoot = root.appendingPathComponent("web")
        try FileManager.default.createDirectory(at: webRoot, withIntermediateDirectories: true)
        try Data("<html></html>".utf8).write(to: webRoot.appendingPathComponent("index.html"))

        let sampleNode = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "peer-1",
            "HostName": "Studio",
            "DNSName": "studio.ts.net.",
            "OS": "macOS",
            "Online": true,
            "TailscaleIPs": ["100.64.0.20"],
        ]))
        let legacyNode = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "peer-legacy",
            "HostName": "Legacy",
            "DNSName": "legacy.ts.net.",
            "OS": "linux",
            "Online": true,
            "TailscaleIPs": ["100.64.0.21"],
        ]))
        let samplePeer = DesktopPeer(
            id: "peer-1",
            deviceId: "01234567-89ab-cdef-0123-456789abcdef",
            name: "Studio",
            hostName: "Studio",
            available: true,
            latencyMs: 8,
            networkPath: "direct",
            viewing: false,
            deviceType: "desktop",
            url: URL(string: "https://studio.ts.net:7443"),
            lan: [LANInterface(mac: "aa:bb:cc:dd:ee:ff", ip: "192.168.1.20", broadcast: "192.168.1.255", subnet: "192.168.1.0/24")]
        )
        let legacyPeer = DesktopPeer(
            id: "peer-legacy",
            name: "Legacy",
            hostName: "Legacy",
            available: true,
            latencyMs: 12,
            networkPath: "direct",
            viewing: false,
            deviceType: "desktop",
            url: URL(string: "https://legacy.ts.net:7443")
        )

        let directPort = try unusedPort()
        let directToken = "A3K9M7"
        let host = await MainActor.run { () -> HostController in
            let controller = HostController()
            controller.access = TSAccess(
                url: URL(string: "https://mac.ts.net:7443")!,
                addresses: ["100.64.0.10"],
                peers: [sampleNode, legacyNode]
            )
            controller.directConfig = DirectNetworkConfig(enabled: true, port: directPort, token: directToken)
            controller.peersDiscoverer = { nodes, _ in
                PeerDiscovery.peersJSONPayload(peers: [samplePeer, legacyPeer], nodes: nodes)
            }
            return controller
        }

        final class ProxyGate: @unchecked Sendable {
            let lock = NSLock()
            var trusted = true
        }
        let proxyGate = ProxyGate()

        let srv = HostHTTPServer(
            webRoot: webRoot,
            port: 0,
            handler: { req in await host.handle(req) },
            createUpload: { _, _, _, _, _, _ in throw PlatformError("unused", status: 500) },
            downloadLookup: { _ in nil },
            tailscaleProxyVerifier: { _, _, _ in
                proxyGate.lock.withLock { proxyGate.trusted }
            }
        )
        server = srv
        await srv.setRemoteURL(URL(string: "https://mac.ts.net:7443")!)
        runTask = Task { try await srv.run() }
        try await srv.waitUntilListening()
        let listeningPort = await srv.listeningPort
        let mainPort = try XCTUnwrap(listeningPort)
        try await srv.configureDirect(DirectNetworkConfig(enabled: true, port: directPort, token: directToken))

        // 1. Local panel request -> 200
        let localResp = try request(
            "/api/peers",
            hostHeader: "127.0.0.1:\(mainPort)",
            headers: ["X-TailRemote-Local": srv.localKey],
            on: mainPort
        )
        XCTAssertEqual(localResp.status, 200)
        try assertPeerPayload(localResp.body)

        let deviceResp = try request(
            "/api/device",
            hostHeader: "127.0.0.1:\(mainPort)",
            headers: ["X-TailRemote-Local": srv.localKey],
            on: mainPort
        )
        XCTAssertEqual(deviceResp.status, 200)
        let deviceDict = try XCTUnwrap(try JSONSerialization.jsonObject(with: deviceResp.body) as? [String: Any])
        let deviceId = try XCTUnwrap(deviceDict["deviceId"] as? String)
        XCTAssertTrue(SettingsStore.isValidDeviceID(deviceId))

        let statusResp = try request(
            "/api/status",
            hostHeader: "127.0.0.1:\(mainPort)",
            headers: ["X-TailRemote-Local": srv.localKey],
            on: mainPort
        )
        XCTAssertEqual(statusResp.status, 200)
        let statusDict = try XCTUnwrap(try JSONSerialization.jsonObject(with: statusResp.body) as? [String: Any])
        XCTAssertEqual(statusDict["deviceId"] as? String, deviceId)

        // 2. Tailscale-authenticated remote request -> 200
        let tsResp = try request(
            "/api/peers",
            hostHeader: "mac.ts.net:7443",
            headers: ["X-Forwarded-For": "100.64.0.99"],
            on: mainPort
        )
        XCTAssertEqual(tsResp.status, 200)
        try assertPeerPayload(tsResp.body)

        // 3. Direct Network authenticated remote request -> 403
        let directAuthResp = try request(
            "/api/peers",
            hostHeader: "127.0.0.1:\(directPort)",
            headers: ["Cookie": "tr_direct=\(directToken)"],
            on: directPort
        )
        XCTAssertEqual(directAuthResp.status, 403)

        // 4. Direct Network unauthenticated remote request -> 401
        let directUnauthResp = try request(
            "/api/peers",
            hostHeader: "127.0.0.1:\(directPort)",
            on: directPort
        )
        XCTAssertEqual(directUnauthResp.status, 401)

        // 5. Unauthenticated / untrusted remote requests on main listener -> 403
        let noXFF = try request("/api/peers", hostHeader: "mac.ts.net:7443", on: mainPort)
        XCTAssertEqual(noXFF.status, 403)

        let wrongHost = try request(
            "/api/peers",
            hostHeader: "other.ts.net:7443",
            headers: ["X-Forwarded-For": "100.64.0.99"],
            on: mainPort
        )
        XCTAssertEqual(wrongHost.status, 403)

        let funnel = try request(
            "/api/peers",
            hostHeader: "mac.ts.net:7443",
            headers: ["X-Forwarded-For": "100.64.0.99", "Tailscale-Funnel-Request": "?1"],
            on: mainPort
        )
        XCTAssertEqual(funnel.status, 403)

        proxyGate.lock.withLock { proxyGate.trusted = false }
        let untrustedProxy = try request(
            "/api/peers",
            hostHeader: "mac.ts.net:7443",
            headers: ["X-Forwarded-For": "100.64.0.99"],
            on: mainPort
        )
        XCTAssertEqual(untrustedProxy.status, 403)
        proxyGate.lock.withLock { proxyGate.trusted = true }

        // 6. Local-only admin route remains rejected (403) for Tailscale remote viewers
        let remoteDirectPost = try request(
            "/api/direct",
            method: "POST",
            hostHeader: "mac.ts.net:7443",
            headers: [
                "X-Forwarded-For": "100.64.0.99",
                "Origin": "https://mac.ts.net:7443",
                "Content-Type": "application/json",
            ],
            body: Data("{\"enabled\":false}".utf8),
            on: mainPort
        )
        XCTAssertEqual(remoteDirectPost.status, 403)
    }

    func testConcurrentDiscoveryPreservesEachCallersRecentPeersAndNodes() async throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("TailRemote-peer-discovery-\(UUID())")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let cache = root.appendingPathComponent("settings.json")
        let probing = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "probing", "DNSName": "192.0.2.1", "OS": "macOS", "Online": true,
        ]))
        let offline = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "recent", "DNSName": "studio.ts.net.", "OS": "macOS", "Online": false,
            "LastSeen": "2026-12-20T12:00:00Z",
        ]))
        let other = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "other", "DNSName": "office.ts.net.", "OS": "windows", "Online": false,
        ]))
        XCTAssertTrue(WakeOnLAN.loadCachedPeers(from: cache).isEmpty)
        let endpoint = expectation(description: "Peer endpoint discovery")
        let hub = expectation(description: "Hub discovery")
        let menu = expectation(description: "Menu discovery")
        PeerDiscovery.discover(recent: [:], nodes: [probing, offline], wolCacheURL: cache) { result in
            XCTAssertEqual(try? result.get(), [])
            endpoint.fulfill()
        }
        PeerDiscovery.discover(recent: [offline.ID: "Studio"], nodes: [offline], wolCacheURL: cache) { result in
            let peers = try? result.get()
            XCTAssertEqual(peers?.map(\.id), [offline.ID])
            XCTAssertEqual(peers?.first?.hostName, "Studio")
            XCTAssertEqual(peers?.first?.available, false)
            XCTAssertEqual(peers?.first?.canWake, false)
            XCTAssertEqual(peers?.first?.lastSeen, PeerDiscovery.parseRFC3339(offline.LastSeen))
            hub.fulfill()
        }
        PeerDiscovery.discover(recent: [other.ID: "Office"], nodes: [other], wolCacheURL: cache) { result in
            let peers = try? result.get()
            XCTAssertEqual(peers?.map(\.id), [other.ID])
            XCTAssertEqual(peers?.first?.hostName, "Office")
            menu.fulfill()
        }
        await fulfillment(of: [endpoint, hub, menu], timeout: 4)
        let payload = try await PeerDiscovery.discoverJSONPayload(nodes: [probing, offline], wolCacheURL: cache)
        XCTAssertTrue(payload.isEmpty)
    }

    func testPeersRefreshQueryBypassesFiveSecondCache() async throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("TailRemote-peers-refresh-\(UUID())")
        let webRoot = root.appendingPathComponent("web")
        try FileManager.default.createDirectory(at: webRoot, withIntermediateDirectories: true)
        try Data("<html></html>".utf8).write(to: webRoot.appendingPathComponent("index.html"))
        let cache = root.appendingPathComponent("settings.json")

        let nodeA = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "peer-a", "HostName": "Alpha", "DNSName": "alpha.ts.net.", "OS": "macOS", "Online": false,
        ]))
        let nodeB = try XCTUnwrap(TSAccess.Node(dictionary: [
            "ID": "peer-b", "HostName": "Beta", "DNSName": "beta.ts.net.", "OS": "macOS", "Online": false,
        ]))
        let cachedA = DesktopPeer(
            id: "peer-a", name: "Alpha", hostName: "Alpha", available: true,
            url: URL(string: "https://alpha.ts.net:7443"),
            lan: [LANInterface(mac: "aa:bb:cc:dd:ee:01", ip: "192.168.1.11", broadcast: "192.168.1.255", subnet: "192.168.1.0/24")]
        )
        let cachedB = DesktopPeer(
            id: "peer-b", name: "Beta", hostName: "Beta", available: true,
            url: URL(string: "https://beta.ts.net:7443"),
            lan: [LANInterface(mac: "aa:bb:cc:dd:ee:02", ip: "192.168.1.12", broadcast: "192.168.1.255", subnet: "192.168.1.0/24")]
        )
        WakeOnLAN.cacheOnlinePeers([cachedA], to: cache)

        let host = await MainActor.run { () -> HostController in
            let controller = HostController()
            controller.access = TSAccess(
                url: URL(string: "https://mac.ts.net:7443")!,
                addresses: ["100.64.0.10"],
                peers: [nodeA, nodeB]
            )
            controller.peersDiscoverer = { nodes, forceRefresh in
                try await PeerDiscovery.discoverJSONPayload(
                    nodes: nodes,
                    wolCacheURL: cache,
                    forceRefresh: forceRefresh
                )
            }
            return controller
        }

        let srv = HostHTTPServer(
            webRoot: webRoot,
            port: 0,
            handler: { req in await host.handle(req) },
            createUpload: { _, _, _, _, _, _ in throw PlatformError("unused", status: 500) },
            downloadLookup: { _ in nil }
        )
        server = srv
        runTask = Task { try await srv.run() }
        try await srv.waitUntilListening()
        let listeningPort = await srv.listeningPort
        let mainPort = try XCTUnwrap(listeningPort)

        func fetchPeerIDs(_ path: String) throws -> [String] {
            let resp = try request(
                path,
                hostHeader: "127.0.0.1:\(mainPort)",
                headers: ["X-TailRemote-Local": srv.localKey],
                on: mainPort
            )
            XCTAssertEqual(resp.status, 200)
            let arr = try XCTUnwrap(try JSONSerialization.jsonObject(with: resp.body) as? [[String: Any]])
            return arr.compactMap { $0["id"] as? String }
        }

        XCTAssertEqual(try fetchPeerIDs("/api/peers"), ["peer-a"])

        WakeOnLAN.cacheOnlinePeers([cachedB], to: cache)
        XCTAssertEqual(try fetchPeerIDs("/api/peers"), ["peer-a"])
        XCTAssertEqual(try fetchPeerIDs("/api/peers?refresh=0"), ["peer-a"])
        XCTAssertEqual(Set(try fetchPeerIDs("/api/peers?refresh=1")), Set(["peer-a", "peer-b"]))
    }
}
