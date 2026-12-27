import AppKit
import Foundation

@MainActor
final class AppUpdater {
    static let shared = AppUpdater()
    static let didChangeNotification = Notification.Name("TailRemoteAppUpdaterDidChange")

    nonisolated static let githubManifestURL = URL(string: "https://github.com/FB208/tailremote/releases/latest/download/latest-github.json")!
    nonisolated static let atomGitReleasesURL = URL(string: "https://web-api.atomgit.com/api/v2/projects/FB208%2Ftailremote/releases?page=1&per_page=10")!
    nonisolated static let manifestURL = githubManifestURL
    private static let appBundleRequiredMessage = "Automatic updates are only available when running from TailRemote.app."

    enum State: Equatable {
        case idle
        case checking
        case available(UpdateRelease)
        case downloading(version: String, progress: Double)
        case verifying
        case installing
        case error(String)
    }

    var state: State = .idle {
        didSet {
            onStateChanged?(remoteStatusPayload())
            NotificationCenter.default.post(name: Self.didChangeNotification, object: self)
        }
    }
    var onStateChanged: (([String: Any]) -> Void)?
    private(set) var lastAvailableRelease: UpdateRelease?
    let manifestEndpoint: URL
    let now: () -> Date
    private var manifestCheckInFlight = false
    private var pendingManualAlert = false
    private var checkWaiters: [@MainActor (String?) -> Void] = []
    let makeSessionConfiguration: () -> URLSessionConfiguration
    let channelProvider: @Sendable () -> String
    private let executableURLProvider: @Sendable () -> URL?
    private let cachedInitialVersion: String?

    init(
        manifestURL: URL = AppUpdater.manifestURL,
        now: @escaping () -> Date = Date.init,
        makeSessionConfiguration: @escaping () -> URLSessionConfiguration = { .ephemeral },
        executableURLProvider: @escaping @Sendable () -> URL? = { InstalledAppBundle.currentProcessExecutableURL() },
        channelProvider: @escaping @Sendable () -> String = { SettingsStore.loadUpdateChannel() }
    ) {
        self.manifestEndpoint = manifestURL
        self.now = now
        self.makeSessionConfiguration = makeSessionConfiguration
        self.executableURLProvider = executableURLProvider
        self.channelProvider = channelProvider
        self.cachedInitialVersion = InstalledAppBundle.resolve(executableURL: executableURLProvider())?.version
    }

    var currentChannel: String {
        channelProvider() == "github" ? "github" : "atomgit"
    }

    // 切换更新渠道并立即重新触发一次静默更新检查
    func setUpdateChannel(_ channel: String) {
        let normalized = (channel == "github") ? "github" : "atomgit"
        SettingsStore.saveUpdateChannel(normalized)
        lastCheckedAt = .distantPast
        switch state {
        case .downloading, .verifying, .installing:
            break
        default:
            lastAvailableRelease = nil
            state = .idle
            checkForUpdates(manual: false)
        }
    }

    func remoteStatusPayload() -> [String: Any] {
        var payload: [String: Any] = ["current": currentVersion]
        switch state {
        case .idle, .checking: payload["state"] = "idle"
        case .available: payload["state"] = "available"
        case .downloading(_, let progress):
            payload["state"] = "downloading"
            payload["progress"] = min(1, max(0, progress))
        case .verifying: payload["state"] = "verifying"
        case .installing: payload["state"] = "installing"
        case .error(let error):
            payload["state"] = "error"
            payload["error"] = error
        }
        if payload["state"] as? String != "idle", let release = lastAvailableRelease {
            payload["available"] = release.version
            if !release.notes.isEmpty { payload["notes"] = release.notes }
        }
        return payload
    }

    @discardableResult
    func installAvailableForRemote() -> Bool {
        switch state {
        case .downloading, .verifying, .installing: return true
        case .available: prepareAvailableUpdate(install: true)
        case .checking, .error:
            guard lastAvailableRelease != nil else { return false }
            prepareAvailableUpdate(install: true)
        default: return false
        }
        return true
    }

    private var periodicTimer: DispatchSourceTimer?
    private var lastCheckedAt: Date = .distantPast
    var operationID: UInt64 = 0
    var activeCancel: (() -> Void)?

    private func resolveInstalledApp() -> InstalledAppBundle? {
        InstalledAppBundle.resolve(executableURL: executableURLProvider())
    }

    private func requireInstalledApp() throws -> InstalledAppBundle {
        guard let installed = resolveInstalledApp() else {
            throw NSError(domain: "TailRemoteUpdater", code: 10, userInfo: [
                NSLocalizedDescriptionKey: Self.appBundleRequiredMessage
            ])
        }
        return installed
    }

    var currentVersion: String {
        cachedInitialVersion ?? "dev"
    }

    var availableRelease: UpdateRelease? {
        if case .available(let release) = state { return release }
        return nil
    }

    func startAutomaticChecks() {
        guard periodicTimer == nil else { return }
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now() + .seconds(6), repeating: .seconds(24 * 60 * 60), leeway: .seconds(60))
        timer.setEventHandler { [weak self] in
            self?.checkForUpdates(manual: false)
        }
        timer.resume()
        periodicTimer = timer
    }

    func checkIfStale(minInterval: TimeInterval = 5 * 60) {
        guard now().timeIntervalSince(lastCheckedAt) >= minInterval else { return }
        checkForUpdates(manual: false)
    }

    func checkForUpdates(
        manual: Bool,
        showAlerts: Bool = true,
        completion: (@MainActor (String?) -> Void)? = nil
    ) {
        if manifestCheckInFlight {
            pendingManualAlert = pendingManualAlert || (manual && showAlerts)
            if let completion { checkWaiters.append(completion) }
            return
        }
        switch state {
        case .checking, .downloading, .verifying, .installing:
            completion?(nil)
            return
        default:
            break
        }
        guard let installed = resolveInstalledApp() else {
            if manual {
                let message = Self.appBundleRequiredMessage
                state = .idle
                if showAlerts {
                    showErrorAlert(
                        title: AppLanguage.t("update.checkFailedTitle"),
                        summary: AppLanguage.t("ai.updateFailed"),
                        rawError: message,
                        context: "App update check"
                    )
                }
                completion?(message)
                return
            }
            completion?(nil)
            return
        }
        manifestCheckInFlight = true
        lastCheckedAt = now()
        if manual {
            state = .checking
        }

        fetchManifest { [weak self] result in
            guard let self else {
                completion?(nil)
                return
            }
            let manual = manual || self.pendingManualAlert
            let showAlerts = showAlerts || self.pendingManualAlert
            self.pendingManualAlert = false
            var checkError: String?
            defer {
                self.manifestCheckInFlight = false
                let waiters = self.checkWaiters
                self.checkWaiters.removeAll()
                for waiter in waiters { waiter(checkError) }
            }
            switch result {
            case .success(let manifest):
                switch self.state {
                case .downloading, .verifying, .installing:
                    completion?(nil)
                    return
                case .checking where !manual:
                    completion?(nil)
                    return
                default:
                    break
                }
                guard let release = self.release(from: manifest, installed: installed) else {
                    self.lastAvailableRelease = nil
                    self.state = .idle
                    if manual && showAlerts {
                        self.showInfoAlert(
                            title: AppLanguage.t("update.upToDateTitle"),
                            body: AppLanguage.t("update.upToDateBody", ["version": installed.version])
                        )
                    }
                    completion?(nil)
                    return
                }

                let skipped = SettingsStore.loadSkippedUpdateVersion()
                if !manual && skipped == release.version {
                    self.state = .idle
                    completion?(nil)
                    return
                }

                self.lastAvailableRelease = release
                self.state = .available(release)
                if manual && showAlerts { self.showAvailableUpdate(release) }
                completion?(nil)
            case .failure(let error):
                checkError = error.localizedDescription
                if manual {
                    if case .checking = self.state {
                        self.state = self.lastAvailableRelease.map(State.available) ?? .idle
                    }
                    if showAlerts {
                        self.showErrorAlert(
                            title: AppLanguage.t("update.checkFailedTitle"),
                            summary: AppLanguage.t("ai.updateFailed"),
                            rawError: error.localizedDescription,
                            context: "App update check"
                        )
                    }
                } else {
                    NSLog("TailRemote update check: %@", error.localizedDescription)
                }
                completion?(error.localizedDescription)
            }
        }
    }

    func prepareAvailableUpdate(install: Bool = false, minInterval: TimeInterval = 60) {
        switch state {
        case .downloading, .verifying, .installing: return
        default: break
        }
        let proceed: @MainActor (String?) -> Void = { [weak self] _ in
            guard let self, let release = self.availableRelease ?? self.lastAvailableRelease else { return }
            switch self.state {
            case .downloading, .verifying, .installing: return
            default: break
            }
            if install { self.install(release: release) }
            else { self.showAvailableUpdate(release) }
        }
        if manifestCheckInFlight || now().timeIntervalSince(lastCheckedAt) >= minInterval {
            checkForUpdates(manual: true, showAlerts: false, completion: proceed)
        } else {
            proceed(nil)
        }
    }

    func dismissForNow() {
        if case .error = state {
            state = .idle
        }
    }

    func skipVersion(_ version: String) {
        SettingsStore.saveSkippedUpdateVersion(version)
        state = .idle
    }

    private func cancelActiveOperation() -> UInt64 {
        operationID &+= 1
        let cancel = activeCancel
        activeCancel = nil
        cancel?()
        return operationID
    }

    func retryInstall() {
        guard resolveInstalledApp() != nil else {
            state = .error(Self.appBundleRequiredMessage)
            return
        }
        prepareAvailableUpdate(install: true, minInterval: 0)
    }

    static func supportsArm64XzOTA(osVersion: OperatingSystemVersion = ProcessInfo.processInfo.operatingSystemVersion) -> Bool {
        osVersion.majorVersion >= 14
    }

    @inline(never)
    func release(from manifest: UpdateManifest, installed: InstalledAppBundle, osVersion: OperatingSystemVersion = ProcessInfo.processInfo.operatingSystemVersion) -> UpdateRelease? {
        guard let asset = manifest.assetForCurrentMac(),
              let version = asset.version ?? manifest.version,
              SemVer.isNewer(version, than: installed.version) else {
            return nil
        }
        guard let selected = asset.preferredDownload(supportsArm64Xz: Self.supportsArm64XzOTA(osVersion: osVersion)) else {
            return nil
        }
        return UpdateRelease(
            version: version,
            notes: manifest.localizedNotes(for: AppLanguage.shared.resolvedCode),
            urls: selected.urls,
            sha256: selected.sha256
        )
    }

    func install(release: UpdateRelease) {
        let opID = cancelActiveOperation()
        lastAvailableRelease = release
        let target: InstalledAppBundle
        do {
            target = try requireInstalledApp()
            guard SemVer.isNewer(release.version, than: target.version) else {
                throw NSError(domain: "TailRemoteUpdater", code: 11, userInfo: [
                    NSLocalizedDescriptionKey: "Update version \(release.version) is not newer than installed version \(target.version)."
                ])
            }
            try Self.checkInstallWritable(for: target)
        } catch {
            state = .error(error.localizedDescription)
            NSLog("TailRemote update install rejected: %@", error.localizedDescription)
            return
        }
        state = .downloading(version: release.version, progress: 0)
        downloadWithFallback(
            urls: release.urls,
            index: 0,
            lastError: nil,
            opID: opID,
            onProgress: { [weak self] progress in
                DispatchQueue.main.async {
                    guard let self, self.operationID == opID, case .downloading = self.state else { return }
                    self.state = .downloading(version: release.version, progress: progress)
                }
            },
            completion: { [weak self] result in
                var keepZip = false
                defer {
                    if !keepZip, case .success(let zipURL) = result {
                        try? FileManager.default.removeItem(at: zipURL)
                    }
                }
                guard let self, self.operationID == opID else { return }
                self.activeCancel = nil
                switch result {
                case .failure(let error):
                    if let urlError = error as? URLError, urlError.code == .cancelled {
                        self.state = .available(release)
                    } else {
                        self.state = .error(error.localizedDescription)
                        NSLog("TailRemote update install failed: %@", error.localizedDescription)
                    }
                case .success(let zipURL):
                    keepZip = true
                    self.state = .verifying
                    DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                        let stagedResult = Result {
                            try Self.verifyAndStageUpdate(zipURL: zipURL, expectedHex: release.sha256, installedApp: target)
                        }
                        try? FileManager.default.removeItem(at: zipURL)
                        DispatchQueue.main.async {
                            var helperLaunched = false
                            defer {
                                if !helperLaunched, case .success(let staged) = stagedResult {
                                    try? FileManager.default.removeItem(at: staged.stageDir)
                                }
                            }
                            guard let self, self.operationID == opID else { return }
                            switch stagedResult {
                            case .failure(let error):
                                self.state = .error(error.localizedDescription)
                                NSLog("TailRemote update install failed: %@", error.localizedDescription)
                            case .success(let staged):
                                do {
                                    let liveTarget = try self.requireInstalledApp()
                                    guard liveTarget.bundleURL == target.bundleURL else {
                                        throw NSError(domain: "TailRemoteUpdater", code: 12, userInfo: [
                                            NSLocalizedDescriptionKey: "Installed TailRemote.app location changed during update verification."
                                        ])
                                    }
                                    try Self.checkInstallWritable(for: liveTarget)
                                    self.state = .installing
                                    try Self.launchSwapHelper(
                                        newAppURL: staged.extractedApp,
                                        targetAppURL: liveTarget.bundleURL,
                                        stageDir: staged.stageDir
                                    )
                                    helperLaunched = true
                                    DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(150)) {
                                        NSApp.terminate(nil)
                                    }
                                } catch {
                                    self.state = .error(error.localizedDescription)
                                    NSLog("TailRemote update install failed: %@", error.localizedDescription)
                                }
                            }
                        }
                    }
                }
            }
        )
    }

    // MARK: - Alerts

    @inline(never)
    func presentAvailableUpdate(_ release: UpdateRelease) {
        prepareAvailableUpdate()
    }

    private func showAvailableUpdate(_ release: UpdateRelease) {
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = AppLanguage.t("update.availableTitle", ["version": release.version])
        alert.informativeText = release.notes
        let updateButton = alert.addButton(withTitle: AppLanguage.t("update.now"))
        updateButton.keyEquivalent = "\r"
        let laterButton = alert.addButton(withTitle: AppLanguage.t("update.later"))
        laterButton.keyEquivalent = "\u{1b}"
        NonModalAlert.present(alert, tag: "update-available", onResponse: { [weak self] response in
            guard response == .alertFirstButtonReturn, let self else { return }
            self.prepareAvailableUpdate(install: true)
        })
    }

    @inline(never)
    private func showInfoAlert(title: String, body: String) {
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = title
        alert.informativeText = body
        let okButton = alert.addButton(withTitle: AppLanguage.t("update.ok"))
        okButton.keyEquivalent = "\r"
        NonModalAlert.present(alert, tag: "update-info")
    }

    @inline(never)
    private func showErrorAlert(title: String, summary: String, rawError: String, context: String) {
        NonModalAlert.presentError(
            tag: "update-error",
            title: title,
            summary: summary,
            context: context,
            rawError: rawError,
            status: "currentVersion=\(currentVersion), channel=\(currentChannel)"
        )
    }
}
