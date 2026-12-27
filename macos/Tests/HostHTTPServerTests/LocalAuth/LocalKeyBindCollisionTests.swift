import Foundation
import XCTest
@testable import TailRemote

final class LocalKeyBindCollisionTests: XCTestCase {
    func testFailedBindPreservesRunningServerKey() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let keyURL = root.appendingPathComponent("local.key")
        func server(port: UInt16) -> HostHTTPServer {
            HostHTTPServer(
                webRoot: root, port: port,
                handler: { _ in try .json(["authorized": true]) },
                createUpload: { _, _, _, _, _, _ in throw CancellationError() },
                downloadLookup: { _ in nil },
                localKeyURL: keyURL
            )
        }
        let first = server(port: 0)
        let firstTask = Task { try await first.run() }
        do {
            try await first.waitUntilListening()
            let boundPort = await first.listeningPort
            let port = try XCTUnwrap(boundPort)
            let original = try Data(contentsOf: keyURL)
            XCTAssertEqual(String(data: original, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines), first.localKey)
            let second = server(port: port)
            let secondTask = Task { try await second.run() }
            do {
                try await second.waitUntilListening()
                XCTFail("Second listener must fail to bind")
            } catch {}
            do {
                try await secondTask.value
                XCTFail("Second server must exit with a bind error")
            } catch {}
            XCTAssertEqual(try Data(contentsOf: keyURL), original)
            await second.stop()
            XCTAssertEqual(try Data(contentsOf: keyURL), original)
            let client = try TCPClient(port: port)
            try client.write("GET /api/status HTTP/1.1\r\nHost: 127.0.0.1:\(port)\r\nX-TailRemote-Local: \(first.localKey)\r\nConnection: close\r\n\r\n")
            XCTAssertEqual(try client.response().status, 200)
            await first.stop()
            try await firstTask.value
            XCTAssertFalse(FileManager.default.fileExists(atPath: keyURL.path))
        } catch {
            await first.stop()
            _ = await firstTask.result
            throw error
        }
    }
}
