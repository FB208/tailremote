import AppKit
import Foundation
import XCTest
@testable import TailRemote

@MainActor
extension UpdaterMenuTests {
    private func withAdvancingManifest(
        _ body: (AppUpdater, URL, Locked<Date>, Locked<[String]>) async throws -> Void
    ) async throws {
        let webRoot = fixtureRoot.appendingPathComponent("manifest")
        try FileManager.default.createDirectory(at: webRoot, withIntermediateDirectories: true)
        let downloads = Locked<[String]>([])
        let manifest = webRoot.appendingPathComponent("latest.json")
        let server = TailHTTPServer(host: "127.0.0.1", port: 0)
        let task = Task {
            try await server.run { request in
                if request.path == "/latest.json" {
                    return HostResponse(status: 200, type: "application/json", body: (try? Data(contentsOf: manifest)) ?? Data())
                }
                downloads.withLock { $0.append(request.path) }
                return HostResponse(status: 404, type: "text/plain", body: Data())
            }
        }
        try await server.waitUntilListening()
        let listeningPort = await server.listeningPort
        let port = try XCTUnwrap(listeningPort)
        let app = try createAppBundle(at: fixtureRoot.appendingPathComponent("Fresh.app"), version: "2.3.0")
        let executable = app.appendingPathComponent("Contents/MacOS/TailRemote")
        let clock = Locked(Date())
        let updater = AppUpdater(
            manifestURL: URL(string: "http://127.0.0.1:\(port)/latest.json")!,
            now: { clock.value }, executableURLProvider: { executable }
        )
        func publish(_ version: String) throws {
            let asset: [String: Any] = [
                "version": version, "url": "http://127.0.0.1:\(port)/api/\(version).zip",
                "sha256": String(repeating: "a", count: 64)
            ]
            try JSONSerialization.data(withJSONObject: ["version": version, "platforms": ["macos": asset]])
                .write(to: manifest, options: .atomic)
        }
        do {
            try publish("2.3.1")
            await updater.checkForUpdates(manual: false, showAlerts: false)
            XCTAssertEqual(updater.availableRelease?.version, "2.3.1")
            try publish("2.4.0")
            try await body(updater, manifest, clock, downloads)
        } catch {
            await server.stop()
            task.cancel()
            _ = await task.result
            throw error
        }
        await server.stop()
        task.cancel()
        _ = await task.result
    }

    func testAvailableReleaseRefreshesFromLoopbackWhenStale() async throws {
        try await withAdvancingManifest { updater, _, clock, _ in
            clock.value = clock.value.addingTimeInterval(301)
            updater.checkIfStale()
            let refreshed = await waitUntil { updater.availableRelease?.version == "2.4.0" }
            XCTAssertTrue(refreshed)
        }
    }

    func testManualPromptRefreshesCachedReleaseFromLoopback() async throws {
        try await withAdvancingManifest { updater, _, clock, downloads in
            clock.value = clock.value.addingTimeInterval(61)
            updater.presentAvailableUpdate(try XCTUnwrap(updater.availableRelease))
            let shown = await waitUntil { NonModalAlert.activeAlert(tag: "update-available") != nil }
            XCTAssertTrue(shown)
            XCTAssertEqual(updater.availableRelease?.version, "2.4.0")
            XCTAssertEqual(NonModalAlert.activeAlert(tag: "update-available")?.messageText,
                           AppLanguage.t("update.availableTitle", ["version": "2.4.0"]))
            XCTAssertTrue(NonModalAlert.clickButton(tag: "update-available", index: 0))
            let started = await waitUntil { downloads.value.contains("/api/2.4.0.zip") }
            XCTAssertTrue(started)
            XCTAssertFalse(downloads.value.contains("/api/2.3.1.zip"))
            _ = await waitUntil { if case .error = updater.state { return true }; return false }
        }
    }

    func testRemoteInstallRefreshesCachedReleaseFromLoopback() async throws {
        try await withAdvancingManifest { updater, _, clock, downloads in
            clock.value = clock.value.addingTimeInterval(61)
            XCTAssertTrue(updater.installAvailableForRemote())
            let started = await waitUntil { downloads.value.contains("/api/2.4.0.zip") }
            XCTAssertTrue(started)
            XCTAssertEqual(updater.lastAvailableRelease?.version, "2.4.0")
            XCTAssertFalse(downloads.value.contains("/api/2.3.1.zip"))
            _ = await waitUntil { if case .error = updater.state { return true }; return false }
        }
    }

    func testManualPromptUsesCachedReleaseAfterManifestFailure() async throws {
        try await withAdvancingManifest { updater, manifest, clock, _ in
            try Data("invalid manifest".utf8).write(to: manifest)
            clock.value = clock.value.addingTimeInterval(61)
            updater.presentAvailableUpdate(try XCTUnwrap(updater.availableRelease))
            let shown = await waitUntil { NonModalAlert.activeAlert(tag: "update-available") != nil }
            XCTAssertTrue(shown)
            XCTAssertEqual(NonModalAlert.activeAlert(tag: "update-available")?.messageText,
                           AppLanguage.t("update.availableTitle", ["version": "2.3.1"]))
            NonModalAlert.dismiss(tag: "update-available")
        }
    }

    func testRemoteInstallWaitsForActiveBackgroundRefresh() async throws {
        try await withAdvancingManifest { updater, _, clock, downloads in
            clock.value = clock.value.addingTimeInterval(301)
            updater.checkIfStale()
            XCTAssertTrue(updater.installAvailableForRemote())
            XCTAssertTrue(updater.installAvailableForRemote())
            let started = await waitUntil { downloads.value.contains("/api/2.4.0.zip") }
            XCTAssertTrue(started)
            _ = await waitUntil { if case .error = updater.state { return true }; return false }
            XCTAssertEqual(downloads.value.filter { $0 == "/api/2.4.0.zip" }.count, 1)
            XCTAssertFalse(downloads.value.contains("/api/2.3.1.zip"))
        }
    }

    func testManualCheckDuringBackgroundRefreshShowsAvailableAlert() async throws {
        try await withAdvancingManifest { updater, _, clock, _ in
            clock.value = clock.value.addingTimeInterval(301)
            updater.checkIfStale()
            updater.checkForUpdates(manual: true, showAlerts: true, completion: nil)
            let shown = await waitUntil { NonModalAlert.activeAlert(tag: "update-available") != nil }
            XCTAssertTrue(shown)
            XCTAssertEqual(NonModalAlert.activeAlert(tag: "update-available")?.messageText,
                           AppLanguage.t("update.availableTitle", ["version": "2.4.0"]))
            NonModalAlert.dismiss(tag: "update-available")
        }
    }

    func testManualCheckDuringBackgroundRefreshShowsUpToDateAlert() async throws {
        try await withAdvancingManifest { updater, manifest, clock, _ in
            try Data(#"{"version":"2.3.0","platforms":{}}"#.utf8).write(to: manifest)
            clock.value = clock.value.addingTimeInterval(301)
            updater.checkIfStale()
            updater.checkForUpdates(manual: true, showAlerts: true, completion: nil)
            let shown = await waitUntil { NonModalAlert.activeAlert(tag: "update-info") != nil }
            XCTAssertTrue(shown)
            XCTAssertEqual(NonModalAlert.activeAlert(tag: "update-info")?.messageText,
                           AppLanguage.t("update.upToDateTitle"))
            NonModalAlert.dismiss(tag: "update-info")
        }
    }

    func testManualCheckDuringBackgroundRefreshShowsErrorAlert() async throws {
        try await withAdvancingManifest { updater, manifest, clock, _ in
            try Data("invalid manifest".utf8).write(to: manifest)
            clock.value = clock.value.addingTimeInterval(301)
            updater.checkIfStale()
            updater.checkForUpdates(manual: true, showAlerts: true, completion: nil)
            let shown = await waitUntil { NonModalAlert.activeAlert(tag: "update-error") != nil }
            XCTAssertTrue(shown)
            XCTAssertEqual(NonModalAlert.activeAlert(tag: "update-error")?.messageText,
                           AppLanguage.t("update.checkFailedTitle"))
            NonModalAlert.dismiss(tag: "update-error")
        }
    }

    func testRemoteInstallUsesCachedReleaseAfterManifestFailure() async throws {
        try await withAdvancingManifest { updater, manifest, clock, downloads in
            try Data("invalid manifest".utf8).write(to: manifest)
            clock.value = clock.value.addingTimeInterval(61)
            XCTAssertTrue(updater.installAvailableForRemote())
            let started = await waitUntil { downloads.value.contains("/api/2.3.1.zip") }
            XCTAssertTrue(started)
            XCTAssertEqual(updater.lastAvailableRelease?.version, "2.3.1")
            _ = await waitUntil { if case .error = updater.state { return true }; return false }
        }
    }
}
