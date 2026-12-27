// swift-tools-version: 5.10
import Foundation
import PackageDescription

let tailrtcRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent()
    .deletingLastPathComponent()
    .appendingPathComponent("tailrtc")
    .standardizedFileURL
    .path

func isMbedTLS3Prefix(_ prefix: String) -> Bool {
    let fm = FileManager.default
    let buildInfoPath = "\(prefix)/include/mbedtls/build_info.h"
    let libPath = "\(prefix)/lib/libmbedtls.a"
    guard fm.fileExists(atPath: libPath),
          let contents = try? String(contentsOfFile: buildInfoPath, encoding: .utf8) else {
        return false
    }
    return contents.range(of: #"#define\s+MBEDTLS_VERSION_MAJOR\s+3\b"#, options: .regularExpression) != nil
}

var mbedtlsCandidates: [String] = []
if let envMbedtlsPrefix = ProcessInfo.processInfo.environment["TAILRTC_MBEDTLS_PREFIX"],
   !envMbedtlsPrefix.isEmpty {
    mbedtlsCandidates.append(envMbedtlsPrefix)
}
mbedtlsCandidates.append(contentsOf: [
    "\(tailrtcRoot)/.deps/mbedtls-min",
    "/opt/homebrew/opt/mbedtls@3",
    "/usr/local/opt/mbedtls@3",
    "/opt/homebrew/opt/mbedtls",
    "/usr/local/opt/mbedtls"
])
let mbedtlsPrefix = mbedtlsCandidates.first(where: isMbedTLS3Prefix)
    ?? mbedtlsCandidates.first(where: { FileManager.default.fileExists(atPath: "\($0)/lib/libmbedtls.a") })
    ?? "/opt/homebrew/opt/mbedtls@3"

let dtlsServerOnly = ProcessInfo.processInfo.environment["TAILRTC_DTLS_SERVER_ONLY"] == "1"
    && FileManager.default.fileExists(atPath: "\(mbedtlsPrefix)/lib/libmbedtls_srv.a")

var cTailRTCCFlags = [
    "-Wno-shorten-64-to-32",
    "-I\(tailrtcRoot)/include",
    "-I\(tailrtcRoot)/src",
    "-I\(mbedtlsPrefix)/include"
]
if dtlsServerOnly {
    cTailRTCCFlags.append("-DTAILRTC_DTLS_SERVER_ONLY=1")
}
let mbedtlsSSLLib = dtlsServerOnly
    ? "\(mbedtlsPrefix)/lib/libmbedtls_srv.a"
    : "\(mbedtlsPrefix)/lib/libmbedtls.a"

let package = Package(
    name: "TailRemote",
    platforms: [.macOS(.v13)],
    products: [.executable(name: "TailRemote", targets: ["TailRemote"])],
    targets: [
        .target(
            name: "CTailRTC",
            cSettings: [
                .unsafeFlags(cTailRTCCFlags)
            ],
            linkerSettings: [
                .unsafeFlags([
                    mbedtlsSSLLib,
                    "\(mbedtlsPrefix)/lib/libmbedx509.a",
                    "\(mbedtlsPrefix)/lib/libmbedcrypto.a"
                ]),
                .linkedFramework("Security"),
                .linkedFramework("CoreFoundation")
            ]
        ),
        .target(name: "VirtualDisplay", linkerSettings: [.linkedFramework("CoreGraphics"), .linkedFramework("Foundation")]),
        .executableTarget(name: "TailRemote", dependencies: ["CTailRTC", "VirtualDisplay"]),
        .testTarget(name: "HostHTTPServerTests", dependencies: ["TailRemote"])
    ]
)
