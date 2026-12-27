import AppKit
import CoreGraphics
import Foundation
import XCTest
@testable import TailRemote

final class PlatformStylusTests: XCTestCase {
    private static func makePenFrame(
        phase: UInt8,
        barrel: Bool = false,
        eraser: Bool = false,
        hasHoverTilt: Bool = false,
        hasRoll: Bool = false,
        x: UInt16 = 0x8000,
        y: UInt16 = 0x4000,
        pressure: UInt16 = 0,
        tiltX: Int16 = 0,
        tiltY: Int16 = 0,
        azimuth: UInt16 = 0,
        roll: UInt16 = 0,
        seq: UInt32 = 1
    ) -> Data {
        let flags = (phase & 0x03)
            | (barrel ? 0x04 : 0)
            | (eraser ? 0x08 : 0)
            | (hasHoverTilt ? 0x10 : 0)
            | (hasRoll ? 0x20 : 0)
        var data = Data([0x09, flags])
        var xLE = x.littleEndian
        var yLE = y.littleEndian
        var pLE = pressure.littleEndian
        var txLE = UInt16(bitPattern: tiltX).littleEndian
        var tyLE = UInt16(bitPattern: tiltY).littleEndian
        var azLE = azimuth.littleEndian
        var rlLE = roll.littleEndian
        var sqLE = seq.littleEndian
        withUnsafeBytes(of: &xLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &yLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &pLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &txLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &tyLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &azLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &rlLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &sqLE) { data.append(contentsOf: $0) }
        return data
    }

    private static func makeKeyFrame(down: Bool, modifiers: UInt8, code: String) -> Data {
        let utf8 = Array(code.utf8)
        var data = Data([down ? 0x05 : 0x06, modifiers, 0, UInt8(utf8.count)])
        data.append(contentsOf: utf8)
        return data
    }

    private static func makeMouseMoveFrame(x: UInt16, y: UInt16, seq: UInt32) -> Data {
        var data = Data([0x01, 0])
        var xLE = x.littleEndian
        var yLE = y.littleEndian
        var sqLE = seq.littleEndian
        withUnsafeBytes(of: &xLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &yLE) { data.append(contentsOf: $0) }
        withUnsafeBytes(of: &sqLE) { data.append(contentsOf: $0) }
        return data
    }

    func testDecodeAndPrivilegedForwardingContract() throws {
        let frame = Self.makePenFrame(
            phase: 1,
            barrel: true,
            eraser: true,
            hasHoverTilt: true,
            hasRoll: true,
            x: 0x1234,
            y: 0xABCD,
            pressure: 49152,
            tiltX: -4500,
            tiltY: 6750,
            azimuth: 18000,
            roll: 27050,
            seq: 0x0102_0304
        )
        XCTAssertEqual(frame.count, 20)
        XCTAssertEqual(
            BinaryInputFrame.decode(frame),
            .pen(BinaryPenFrame(
                phase: .down,
                barrel: true,
                eraser: true,
                hasHoverTilt: true,
                hasRoll: true,
                x: 0x1234,
                y: 0xABCD,
                pressure: 49152,
                tiltX: -4500,
                tiltY: 6750,
                azimuth: 18000,
                roll: 27050,
                seq: 0x0102_0304
            ))
        )

        XCTAssertNil(BinaryInputFrame.decode(frame.prefix(19)))
        XCTAssertNil(BinaryInputFrame.decode(frame + Data([0x00])))

        let line = try XCTUnwrap(PrivilegedInputClient.buildForwardLine(sessionID: "pen-s1", display: 1, data: frame))
        let outer = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(line.utf8)) as? [String: Any])
        let b64 = try XCTUnwrap(outer["payloadB64"] as? String)
        XCTAssertEqual(Data(base64Encoded: b64), frame)
    }

    func testStatusEndpointAdvertisesStylus() async throws {
        let host = await HostController()
        let resp = await host.handle(HostRequest(
            method: "GET",
            path: "/api/status",
            body: Data(),
            local: true,
            direct: false,
            directToken: nil,
            clientIP: "127.0.0.1",
            hostHeader: "127.0.0.1:17581"
        ))
        XCTAssertEqual(resp.status, 200)
        let json = try XCTUnwrap(JSONSerialization.jsonObject(with: resp.body) as? [String: Any])
        XCTAssertEqual(json["stylus"] as? Bool, true)
    }

    @MainActor
    func testProximityPressureTiltRollAndEraserSwitchCGEventFields() throws {
        var posted: [CGEvent] = []
        let bounds = CGRect(x: 100, y: 200, width: 1001, height: 501)
        let session = PlatformInputSession(bounds: bounds, stylusTimeoutNs: 0) { posted.append($0) }

        session.handleDirect(Self.makePenFrame(
            phase: 0, hasHoverTilt: false, x: 0x8000, y: 0x4000, pressure: 999, tiltX: 4500, tiltY: -4500, seq: 1
        ))
        XCTAssertEqual(posted.count, 2)
        XCTAssertEqual(posted[0].type, .tabletProximity)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletProximityEventEnterProximity), 1)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletProximityEventPointerType), 1)

        XCTAssertEqual(posted[1].type, .mouseMoved)
        XCTAssertEqual(posted[1].getIntegerValueField(.mouseEventSubtype), Int64(CGEventMouseSubtype.tabletPoint.rawValue))
        XCTAssertEqual(posted[1].getDoubleValueField(.tabletEventPointPressure), 0.0, accuracy: 0.001)
        XCTAssertEqual(posted[1].getDoubleValueField(.tabletEventTiltX), 0.0, accuracy: 0.001)
        XCTAssertEqual(posted[1].getDoubleValueField(.tabletEventTiltY), 0.0, accuracy: 0.001)
        XCTAssertEqual(posted[1].getIntegerValueField(.tabletEventPointButtons), 0)
        XCTAssertEqual(posted[1].location.x, 100.0 + Double(0x8000) / 65535.0 * 1000.0, accuracy: 0.5)
        XCTAssertEqual(posted[1].location.y, 200.0 + Double(0x4000) / 65535.0 * 500.0, accuracy: 0.5)

        posted.removeAll()
        session.handleDirect(Self.makePenFrame(
            phase: 0, barrel: true, hasHoverTilt: true, x: 0x8000, y: 0x4000, tiltX: 4500, tiltY: -2250, seq: 2
        ))
        XCTAssertEqual(posted.count, 1)
        XCTAssertEqual(posted[0].type, .mouseMoved)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventTiltX), 0.5, accuracy: 0.001)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventTiltY), -0.25, accuracy: 0.001)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletEventPointButtons), 0x02)

        posted.removeAll()
        session.handleDirect(Self.makePenFrame(
            phase: 1, barrel: true, hasRoll: true, x: 0x8000, y: 0x8000,
            pressure: 49151, tiltX: -15000, tiltY: 15000, roll: 13525, seq: 3
        ))
        XCTAssertEqual(posted.count, 1)
        XCTAssertEqual(posted[0].type, .leftMouseDown)
        XCTAssertEqual(posted[0].getIntegerValueField(.mouseEventSubtype), Int64(CGEventMouseSubtype.tabletPoint.rawValue))
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventPointPressure), 0.75, accuracy: 0.005)
        XCTAssertEqual(posted[0].getDoubleValueField(.mouseEventPressure), 0.75, accuracy: 0.01)
        let nsDown = try XCTUnwrap(NSEvent(cgEvent: posted[0]))
        XCTAssertEqual(Double(nsDown.pressure), 0.75, accuracy: 0.01)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventTiltX), -1.0, accuracy: 0.001)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventTiltY), 1.0, accuracy: 0.001)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventRotation), 135.25, accuracy: 0.05)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletEventPointButtons), 0x03)

        posted.removeAll()
        session.handleDirect(Self.makePenFrame(
            phase: 2, barrel: false, hasRoll: false, x: 0xFFFF, y: 0xFFFF,
            pressure: 65535, tiltX: 3000, tiltY: -3000, roll: 20000, seq: 4
        ))
        session.handleDirect(Self.makePenFrame(phase: 3, x: 0xFFFF, y: 0xFFFF, pressure: 500, seq: 5))
        XCTAssertEqual(posted.count, 2)
        XCTAssertEqual(posted[0].type, .leftMouseDragged)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventPointPressure), 1.0, accuracy: 0.001)
        XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventRotation), 0.0, accuracy: 0.001)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletEventPointButtons), 0x01)
        XCTAssertEqual(posted[1].type, .leftMouseUp)
        XCTAssertEqual(posted[1].getDoubleValueField(.tabletEventPointPressure), 0.0, accuracy: 0.001)
        XCTAssertEqual(posted[1].getIntegerValueField(.tabletEventPointButtons), 0x00)

        posted.removeAll()
        session.handleDirect(Self.makePenFrame(phase: 1, eraser: true, pressure: 32768, seq: 6))
        XCTAssertEqual(posted.count, 3)
        XCTAssertEqual(posted[0].type, .tabletProximity)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletProximityEventEnterProximity), 0)
        XCTAssertEqual(posted[0].getIntegerValueField(.tabletProximityEventPointerType), 1)
        XCTAssertEqual(posted[1].type, .tabletProximity)
        XCTAssertEqual(posted[1].getIntegerValueField(.tabletProximityEventEnterProximity), 1)
        XCTAssertEqual(posted[1].getIntegerValueField(.tabletProximityEventPointerType), 3)
        XCTAssertEqual(posted[2].type, .leftMouseDown)
    }

    @MainActor
    func testSequenceOrderingWraparoundAndReleaseCleanup() {
        var posted: [CGEvent] = []
        let exp = expectation(description: "proximity timeout leave")
        var waitingForLeave = true
        let session = PlatformInputSession(
            bounds: CGRect(x: 0, y: 0, width: 1001, height: 1001),
            stylusTimeoutNs: 40_000_000
        ) { event in
            posted.append(event)
            if waitingForLeave && event.type == .tabletProximity &&
                event.getIntegerValueField(.tabletProximityEventEnterProximity) == 0 {
                exp.fulfill()
            }
        }

        PlatformInputSession.perform {
            session.handleDirect(Self.makePenFrame(phase: 1, x: 0x2000, y: 0x2000, pressure: 30000, seq: 0xFFFF_FFFF))
            XCTAssertEqual(posted.count, 2)

            posted.removeAll()
            session.handleDirect(Self.makePenFrame(phase: 2, x: 0x1000, y: 0x1000, pressure: 30000, seq: 0xFFFF_FFFE))
            XCTAssertTrue(posted.isEmpty)

            session.handleDirect(Self.makePenFrame(phase: 2, x: 0x4000, y: 0x4000, pressure: 40000, seq: 2))
            XCTAssertEqual(posted.count, 1)
            XCTAssertEqual(posted[0].type, .leftMouseDragged)

            posted.removeAll()
            session.handleDirect(Self.makePenFrame(phase: 2, x: 0x1000, y: 0x1000, pressure: 20000, seq: 1))
            XCTAssertTrue(posted.isEmpty)

            session.handleDirect(Self.makePenFrame(phase: 3, x: 0x4000, y: 0x4000, seq: 1))
            XCTAssertEqual(posted.count, 1)
            XCTAssertEqual(posted[0].type, .leftMouseUp)

            posted.removeAll()
            session.handleDirect(Self.makePenFrame(phase: 0, x: 0x5000, y: 0x5000, seq: 2))
            XCTAssertTrue(posted.isEmpty)
        }

        wait(for: [exp], timeout: 1.0)
        PlatformInputSession.perform {
            waitingForLeave = false
            XCTAssertEqual(posted.count, 1)
            XCTAssertEqual(posted[0].type, .tabletProximity)
            XCTAssertEqual(posted[0].getIntegerValueField(.tabletProximityEventEnterProximity), 0)

            posted.removeAll()
            session.handleDirect(Self.makePenFrame(phase: 1, x: 0x8000, y: 0x8000, pressure: 50000, seq: 10))
            XCTAssertEqual(posted.count, 2)
            posted.removeAll()
            session.releaseHeld()
            XCTAssertEqual(posted.count, 2)
            XCTAssertEqual(posted[0].type, .leftMouseUp)
            XCTAssertEqual(posted[0].getDoubleValueField(.tabletEventPointPressure), 0.0, accuracy: 0.001)
            XCTAssertEqual(posted[1].type, .tabletProximity)
            XCTAssertEqual(posted[1].getIntegerValueField(.tabletProximityEventEnterProximity), 0)

            posted.removeAll()
            session.handleDirect(Self.makePenFrame(phase: 0, x: 0x2000, y: 0x2000, seq: 1))
            XCTAssertEqual(posted.count, 2)
            XCTAssertEqual(posted[0].type, .tabletProximity)
            XCTAssertEqual(posted[1].type, .mouseMoved)

            posted.removeAll()
            session.releaseHeld()
            XCTAssertEqual(posted.count, 1)
            posted.removeAll()
            session.releaseHeld()
            XCTAssertTrue(posted.isEmpty)
        }
    }

    @MainActor
    func testLeaveProximityBeforeRegularMouseAndModifierPreservation() {
        var posted: [CGEvent] = []
        let session = PlatformInputSession(
            bounds: CGRect(x: 0, y: 0, width: 1001, height: 1001),
            stylusTimeoutNs: 0
        ) { posted.append($0) }

        // Hold ShiftLeft (0x38 -> .maskShift + device 0x02) + AltRight (0x3D -> .maskAlternate + device 0x40) + Fn
        session.handleDirect(Self.makeKeyFrame(down: true, modifiers: 1, code: "ShiftLeft"))
        session.handleDirect(Self.makeKeyFrame(down: true, modifiers: 5, code: "AltRight"))
        session.handleDirect(Self.makeKeyFrame(down: true, modifiers: 5, code: "Fn"))
        posted.removeAll()

        // Stylus down + drag must carry held Shift + Option + device bits + SecondaryFn
        session.handleDirect(Self.makePenFrame(phase: 1, x: 0x4000, y: 0x4000, pressure: 40000, seq: 10))
        session.handleDirect(Self.makePenFrame(phase: 2, x: 0x6000, y: 0x6000, pressure: 50000, seq: 11))
        XCTAssertEqual(posted.count, 3)
        for ev in posted {
            XCTAssertTrue(ev.flags.contains(.maskShift))
            XCTAssertTrue(ev.flags.contains(.maskAlternate))
            XCTAssertTrue(ev.flags.contains(.maskSecondaryFn))
            XCTAssertTrue(ev.flags.contains(CGEventFlags(rawValue: 0x0000_0002)))
            XCTAssertTrue(ev.flags.contains(CGEventFlags(rawValue: 0x0000_0040)))
        }

        posted.removeAll()
        session.handleDirect(Self.makeMouseMoveFrame(x: 0x7000, y: 0x7000, seq: 1))
        XCTAssertTrue(posted.isEmpty)
        session.handleDirect(Self.makePenFrame(phase: 2, x: 0x6500, y: 0x6500, pressure: 50000, seq: 12))
        XCTAssertEqual(posted.map(\.type), [.leftMouseDragged])
        posted.removeAll()
        session.handleDirect(Self.makePenFrame(phase: 3, x: 0x6500, y: 0x6500, seq: 13))
        session.handleDirect(Self.makeMouseMoveFrame(x: 0x7000, y: 0x7000, seq: 2))
        XCTAssertEqual(posted.count, 3)
        XCTAssertEqual(posted[0].type, .leftMouseUp)
        XCTAssertEqual(posted[0].getIntegerValueField(.mouseEventSubtype), Int64(CGEventMouseSubtype.tabletPoint.rawValue))
        XCTAssertEqual(posted[1].type, .tabletProximity)
        XCTAssertEqual(posted[1].getIntegerValueField(.tabletProximityEventEnterProximity), 0)
        XCTAssertEqual(posted[2].type, .mouseMoved)
        XCTAssertNotEqual(posted[2].getIntegerValueField(.mouseEventSubtype), Int64(CGEventMouseSubtype.tabletPoint.rawValue))

        // Subsequent mouse moves do not re-emit proximity leave, and stale pen hover seq=11 is still dropped
        posted.removeAll()
        session.handleDirect(Self.makeMouseMoveFrame(x: 0x7500, y: 0x7500, seq: 3))
        XCTAssertEqual(posted.count, 1)
        XCTAssertEqual(posted[0].type, .mouseMoved)

        posted.removeAll()
        session.handleDirect(Self.makePenFrame(phase: 0, x: 0x1000, y: 0x1000, seq: 11))
        XCTAssertTrue(posted.isEmpty)
    }

    @MainActor
    func testSecureInputMidTapHandoffAndDaemonDisplaySwitch() {
        var localPosted: [CGEvent] = []
        var daemonForwarded: [(String, CGDirectDisplayID, Data)] = []
        var daemonReleased: [String] = []
        var secureEnabled = false
        var daemonAvailable = true

        let session = PlatformInputSession(
            bounds: CGRect(x: 0, y: 0, width: 1001, height: 1001),
            stylusTimeoutNs: 0
        ) { localPosted.append($0) }
        session.isSecureEventInputEnabled = { secureEnabled }
        session.forwardPrivilegedInput = { sid, disp, payload, willSend in
            guard daemonAvailable else { return false }
            willSend?()
            daemonForwarded.append((sid, disp, payload))
            return true
        }
        session.releasePrivilegedInput = { sid in
            daemonReleased.append(sid)
        }

        // 0. Secure input ON while daemon is NOT running (forward -> false):
        //    local down -> move -> up must stay continuous without spurious proximity leave!
        secureEnabled = true
        daemonAvailable = false
        session.handle(Self.makePenFrame(phase: 1, x: 0x2000, y: 0x2000, pressure: 30000, seq: 1))
        session.handle(Self.makePenFrame(phase: 2, x: 0x3000, y: 0x3000, pressure: 45000, seq: 2))
        session.handle(Self.makePenFrame(phase: 3, x: 0x3000, y: 0x3000, seq: 3))
        XCTAssertEqual(localPosted.count, 4)
        XCTAssertEqual(localPosted[0].type, .tabletProximity)
        XCTAssertEqual(localPosted[0].getIntegerValueField(.tabletProximityEventEnterProximity), 1)
        XCTAssertEqual(localPosted[1].type, .leftMouseDown)
        XCTAssertEqual(localPosted[2].type, .leftMouseDragged)
        XCTAssertEqual(localPosted[2].getDoubleValueField(.tabletEventPointPressure), 45000.0 / 65535.0, accuracy: 0.005)
        XCTAssertEqual(localPosted[3].type, .leftMouseUp)
        XCTAssertTrue(daemonForwarded.isEmpty)

        // Also test real PrivilegedInputClient against non-existent socket does not invoke willSend
        let missingClient = PrivilegedInputClient(socketPath: "/tmp/tailremote-nonexistent-\(UUID().uuidString).sock")
        var willSendCalled = false
        XCTAssertFalse(missingClient.forward(
            sessionID: "s-none",
            display: 1,
            data: Self.makePenFrame(phase: 1, seq: 1),
            willSend: { willSendCalled = true }
        ))
        XCTAssertFalse(willSendCalled)

        session.releaseHeld()
        localPosted.removeAll()
        secureEnabled = false
        daemonAvailable = true

        // 1. Local -> Daemon mid-tap handoff: pen down locally, then secure input turns ON before pen up
        session.handle(Self.makePenFrame(phase: 1, x: 0x4000, y: 0x4000, pressure: 45000, seq: 1))
        XCTAssertEqual(localPosted.count, 2)
        XCTAssertEqual(localPosted[1].type, .leftMouseDown)

        localPosted.removeAll()
        secureEnabled = true
        let upFrame = Self.makePenFrame(phase: 3, x: 0x4000, y: 0x4000, seq: 2)
        session.handle(upFrame)
        XCTAssertEqual(localPosted.count, 2)
        XCTAssertEqual(localPosted[0].type, .leftMouseUp)
        XCTAssertEqual(localPosted[1].type, .tabletProximity)
        XCTAssertEqual(localPosted[1].getIntegerValueField(.tabletProximityEventEnterProximity), 0)
        XCTAssertEqual(daemonForwarded.count, 1)
        XCTAssertEqual(daemonForwarded[0].2, upFrame)
        XCTAssertTrue(daemonReleased.isEmpty)

        // 2. Daemon -> Local mid-tap handoff: pen down forwarded to daemon, then secure input turns OFF
        localPosted.removeAll()
        session.handle(Self.makePenFrame(phase: 1, x: 0x5000, y: 0x5000, pressure: 40000, seq: 3))
        XCTAssertTrue(localPosted.isEmpty)
        XCTAssertEqual(daemonForwarded.count, 2)

        secureEnabled = false
        session.handle(Self.makePenFrame(phase: 3, x: 0x5000, y: 0x5000, seq: 4))
        XCTAssertEqual(daemonReleased.count, 1)
        XCTAssertEqual(daemonReleased[0], daemonForwarded[0].0)

        // Subsequent local frames do not redundantly call releasePrivilegedInput
        session.handle(Self.makePenFrame(phase: 0, x: 0x6000, y: 0x6000, seq: 5))
        XCTAssertEqual(daemonReleased.count, 1)

        // 3. PrivilegedInputDaemon updates existing session display when displayID changes
        var daemonSessions: [String: PlatformInputSession] = [:]
        var daemonEvents: [CGEvent] = []
        let mainDisp = CGMainDisplayID()
        let makeTestDaemonSession: (CGDirectDisplayID) -> PlatformInputSession = { _ in
            PlatformInputSession(
                bounds: CGRect(x: 0, y: 0, width: 501, height: 501),
                stylusTimeoutNs: 0
            ) { daemonEvents.append($0) }
        }
        PrivilegedInputDaemon.dispatchSessionFrame(
            sessions: &daemonSessions,
            sessionKey: "s-pen",
            displayID: kCGNullDirectDisplay,
            payloadData: Self.makePenFrame(phase: 1, x: 0x2000, y: 0x2000, pressure: 30000, seq: 1),
            makeSession: makeTestDaemonSession
        )
        XCTAssertEqual(daemonSessions["s-pen"]?.currentDisplayID, kCGNullDirectDisplay)
        XCTAssertEqual(daemonEvents.count, 2)
        daemonEvents.removeAll()

        PrivilegedInputDaemon.dispatchSessionFrame(
            sessions: &daemonSessions,
            sessionKey: "s-pen",
            displayID: mainDisp,
            payloadData: Self.makePenFrame(phase: 0, x: 0x3000, y: 0x3000, seq: 2),
            makeSession: makeTestDaemonSession
        )
        XCTAssertEqual(daemonSessions["s-pen"]?.currentDisplayID, mainDisp)
        XCTAssertGreaterThanOrEqual(daemonEvents.count, 2)
        XCTAssertEqual(daemonEvents[0].type, .leftMouseUp)
        XCTAssertEqual(daemonEvents[1].type, .tabletProximity)
        XCTAssertEqual(daemonEvents[1].getIntegerValueField(.tabletProximityEventEnterProximity), 0)
    }
}
