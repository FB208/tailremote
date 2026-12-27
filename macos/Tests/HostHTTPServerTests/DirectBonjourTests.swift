import Foundation
import XCTest
@testable import TailRemote

final class DirectBonjourTests: XCTestCase {
    func testTXTRecordContractContainsExactFieldsAndNoSecrets() {
        let txt = DirectNetworkAdvertiser.buildTXTRecord(
            name: "Studio Mac",
            host: "192.168.1.42",
            port: 7444,
            scheme: "http"
        )
        let decoded = txt.mapValues { String(decoding: $0, as: UTF8.self) }
        XCTAssertEqual(decoded["name"], "Studio Mac")
        XCTAssertEqual(decoded["os"], "macOS")
        XCTAssertEqual(decoded["host"], "192.168.1.42")
        XCTAssertEqual(decoded["port"], "7444")
        XCTAssertEqual(decoded["scheme"], "http")
        XCTAssertNil(decoded["token"])
        XCTAssertEqual(decoded.count, 5)
    }

    func testLiveBonjourPublishResolveAndStop() throws {
        let serviceName = "TailRemoteTest-\(ProcessInfo.processInfo.processIdentifier)"
        let advertiser = DirectNetworkAdvertiser()
        XCTAssertFalse(advertiser.isAdvertising)

        advertiser.start(name: serviceName, host: "192.168.1.42", port: 17444, scheme: "http")
        defer { advertiser.stop() }
        XCTAssertTrue(advertiser.isAdvertising)

        final class Resolver: NSObject, NetServiceDelegate {
            let exp: XCTestExpectation
            var txt: [String: String] = [:]
            var resolvedPort: Int = -1
            init(_ exp: XCTestExpectation) { self.exp = exp }
            func netServiceDidResolveAddress(_ sender: NetService) {
                resolvedPort = sender.port
                if let data = sender.txtRecordData() {
                    txt = NetService.dictionary(fromTXTRecord: data).mapValues {
                        String(decoding: $0, as: UTF8.self)
                    }
                }
                exp.fulfill()
            }
        }

        let exp = expectation(description: "bonjour resolve")
        let resolver = Resolver(exp)
        let probe = NetService(domain: "local.", type: "_tailremote._tcp.", name: serviceName)
        probe.delegate = resolver
        probe.schedule(in: .main, forMode: .common)
        probe.resolve(withTimeout: 5.0)

        wait(for: [exp], timeout: 6.0)
        probe.stop()
        probe.remove(from: .main, forMode: .common)

        XCTAssertEqual(resolver.resolvedPort, 17444)
        XCTAssertEqual(resolver.txt["name"], serviceName)
        XCTAssertEqual(resolver.txt["os"], "macOS")
        XCTAssertEqual(resolver.txt["host"], "192.168.1.42")
        XCTAssertEqual(resolver.txt["port"], "17444")
        XCTAssertEqual(resolver.txt["scheme"], "http")
        XCTAssertNil(resolver.txt["token"])

        advertiser.stop()
        XCTAssertFalse(advertiser.isAdvertising)
    }

    func testTailscaleServeTXTRecordContractContainsURLAndNoDirectFields() {
        let serveURL = "https://studio-mac.tail1234.ts.net:7443"
        let txt = DirectNetworkAdvertiser.buildTXTRecord(
            name: "Studio Mac",
            host: nil,
            port: 7443,
            scheme: "",
            url: serveURL,
            deviceId: "01234567-89ab-cdef-0123-456789abcdef"
        )
        let decoded = txt.mapValues { String(decoding: $0, as: UTF8.self) }
        XCTAssertEqual(decoded["name"], "Studio Mac")
        XCTAssertEqual(decoded["os"], "macOS")
        XCTAssertEqual(decoded["id"], "01234567-89ab-cdef-0123-456789abcdef")
        XCTAssertEqual(decoded["url"], serveURL)
        XCTAssertNil(decoded["host"])
        XCTAssertNil(decoded["port"])
        XCTAssertNil(decoded["scheme"])
        XCTAssertNil(decoded["token"])
        XCTAssertEqual(decoded.count, 4)

        let dualTxt = DirectNetworkAdvertiser.buildTXTRecord(
            name: "Studio Mac",
            host: "192.168.1.42",
            port: 7444,
            scheme: "http",
            url: serveURL,
            deviceId: "01234567-89ab-cdef-0123-456789abcdef"
        )
        let dualDecoded = dualTxt.mapValues { String(decoding: $0, as: UTF8.self) }
        XCTAssertEqual(dualDecoded["name"], "Studio Mac")
        XCTAssertEqual(dualDecoded["os"], "macOS")
        XCTAssertEqual(dualDecoded["id"], "01234567-89ab-cdef-0123-456789abcdef")
        XCTAssertEqual(dualDecoded["url"], serveURL)
        XCTAssertEqual(dualDecoded["host"], "192.168.1.42")
        XCTAssertEqual(dualDecoded["port"], "7444")
        XCTAssertEqual(dualDecoded["scheme"], "http")
        XCTAssertNil(dualDecoded["token"])
        XCTAssertEqual(dualDecoded.count, 7)
    }

    func testDeviceIDPersistencePreservesSiblingSettings() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("TailRemote-devid-\(UUID())")
        defer { try? FileManager.default.removeItem(at: dir) }
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let settingsURL = dir.appendingPathComponent("settings.json")
        try SettingsStore.saveDirectNetwork(DirectNetworkConfig(enabled: true, port: 7446, token: "ABCD23"), to: settingsURL)

        let id1 = try XCTUnwrap(SettingsStore.loadOrCreateDeviceID(from: settingsURL))
        XCTAssertTrue(SettingsStore.isValidDeviceID(id1))
        let id2 = SettingsStore.loadOrCreateDeviceID(from: settingsURL)
        XCTAssertEqual(id1, id2)

        let reloadedDirect = SettingsStore.loadDirectNetwork(from: settingsURL, tailscaleInstalled: { true })
        XCTAssertTrue(reloadedDirect.enabled)
        XCTAssertEqual(reloadedDirect.port, 7446)
        XCTAssertEqual(reloadedDirect.token, "ABCD23")

        let blockerFile = dir.appendingPathComponent("not-a-dir")
        try Data("x".utf8).write(to: blockerFile)
        let unwritableURL = blockerFile.appendingPathComponent("settings.json")
        XCTAssertNil(SettingsStore.loadOrCreateDeviceID(from: unwritableURL))
    }

    func testLiveBonjourTailscaleServePublishResolveAndStop() throws {
        let serviceName = "TailRemoteTS-\(ProcessInfo.processInfo.processIdentifier)"
        let serveURL = "https://studio-mac.tail1234.ts.net:7443"
        let deviceID = "01234567-89ab-cdef-0123-456789abcdef"
        let advertiser = DirectNetworkAdvertiser()
        XCTAssertFalse(advertiser.isAdvertising)

        advertiser.start(name: serviceName, host: nil, port: 7443, scheme: "", url: serveURL, deviceId: deviceID)
        defer { advertiser.stop() }
        XCTAssertTrue(advertiser.isAdvertising)

        final class Resolver: NSObject, NetServiceDelegate {
            let exp: XCTestExpectation
            var txt: [String: String] = [:]
            var resolvedPort: Int = -1
            init(_ exp: XCTestExpectation) { self.exp = exp }
            func netServiceDidResolveAddress(_ sender: NetService) {
                resolvedPort = sender.port
                if let data = sender.txtRecordData() {
                    txt = NetService.dictionary(fromTXTRecord: data).mapValues {
                        String(decoding: $0, as: UTF8.self)
                    }
                }
                exp.fulfill()
            }
        }

        let exp = expectation(description: "bonjour tailscale resolve")
        let resolver = Resolver(exp)
        let probe = NetService(domain: "local.", type: "_tailremote._tcp.", name: serviceName)
        probe.delegate = resolver
        probe.schedule(in: .main, forMode: .common)
        probe.resolve(withTimeout: 5.0)

        wait(for: [exp], timeout: 6.0)
        probe.stop()
        probe.remove(from: .main, forMode: .common)

        XCTAssertEqual(resolver.resolvedPort, 7443)
        XCTAssertEqual(resolver.txt["name"], serviceName)
        XCTAssertEqual(resolver.txt["os"], "macOS")
        XCTAssertEqual(resolver.txt["id"], deviceID)
        XCTAssertEqual(resolver.txt["url"], serveURL)
        XCTAssertNil(resolver.txt["host"])
        XCTAssertNil(resolver.txt["port"])
        XCTAssertNil(resolver.txt["scheme"])
        XCTAssertNil(resolver.txt["token"])

        advertiser.stop()
        XCTAssertFalse(advertiser.isAdvertising)
    }
}
