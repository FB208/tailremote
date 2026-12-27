import AppKit
import QuartzCore

@MainActor
final class HubWindow: NSWindow {
    func repositionTrafficLights() {
        let buttons: [NSWindow.ButtonType] = [.closeButton, .miniaturizeButton, .zoomButton]
        let xOffsets: [CGFloat] = [18, 38, 58]
        // Position traffic lights at y=24pt from the top edge.
        let targetCenterFromWindowTop: CGFloat = 24
        if let titlebarView = standardWindowButton(.closeButton)?.superview,
           let container = titlebarView.superview,
           container.frame.height < HubTheme.titlebarHeight {
            let delta = HubTheme.titlebarHeight - container.frame.height
            var cf = container.frame
            cf.size.height = HubTheme.titlebarHeight
            if !((container.superview?.isFlipped) ?? false) {
                cf.origin.y -= delta
            }
            container.frame = cf
            titlebarView.frame = container.bounds
        }
        for (type, x) in zip(buttons, xOffsets) {
            guard let btn = standardWindowButton(type), let superview = btn.superview else { continue }
            var f = btn.frame
            let targetTop = targetCenterFromWindowTop - f.height * 0.5
            f.origin.x = x
            f.origin.y = superview.isFlipped
                ? targetTop
                : max(2, superview.bounds.height - targetTop - f.height)
            btn.setFrameOrigin(f.origin)
        }
    }

    override func layoutIfNeeded() {
        super.layoutIfNeeded()
        repositionTrafficLights()
    }
}

@MainActor
final class MainWindowController: NSObject {
    let model: HubViewModel
    private(set) var window: HubWindow?
    private var pollTimer: Timer?
    private var peerTimer: Timer?
    private var userResized = false
    private var lastTargetHeight: CGFloat = HubTheme.initialHeight
    private var suppressNextBecomeKeyRefresh = false

    init(model: HubViewModel) {
        self.model = model
    }

    deinit {
        pollTimer?.invalidate()
        peerTimer?.invalidate()
        NotificationCenter.default.removeObserver(self)
    }

    func show(refreshPeers shouldRefresh: Bool = true) {
        let isInitialPresentation = window == nil
        if isInitialPresentation {
            let controller = HubViewController(model: model) { [weak self] desiredHeight in
                self?.fitWindowHeight(to: desiredHeight)
            }
            let win = HubWindow(contentViewController: controller)
            win.title = "TailRemote"
            win.titleVisibility = .hidden
            win.titlebarAppearsTransparent = true
            win.titlebarSeparatorStyle = .none
            win.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
            win.collectionBehavior.insert(.fullScreenNone)
            win.isMovableByWindowBackground = true
            win.isReleasedWhenClosed = false
            win.setContentSize(NSSize(width: HubTheme.windowWidth, height: HubTheme.initialHeight))
            win.contentMinSize = NSSize(width: HubTheme.windowWidth, height: HubTheme.minHeight)
            win.contentMaxSize = NSSize(width: HubTheme.windowWidth, height: HubTheme.maxManualHeight)
            win.center()
            let nc = NotificationCenter.default
            nc.addObserver(self, selector: #selector(windowDidResize(_:)), name: NSWindow.didResizeNotification, object: win)
            nc.addObserver(self, selector: #selector(windowDidEndLiveResize(_:)), name: NSWindow.didEndLiveResizeNotification, object: win)
            nc.addObserver(self, selector: #selector(windowDidBecomeKey(_:)), name: NSWindow.didBecomeKeyNotification, object: win)
            nc.addObserver(self, selector: #selector(windowWillStartLiveResize(_:)), name: NSWindow.willStartLiveResizeNotification, object: win)
            nc.addObserver(self, selector: #selector(windowWillClose(_:)), name: NSWindow.willCloseNotification, object: win)
            win.repositionTrafficLights()
            window = win
            fitWindowHeight(to: controller.naturalContentHeight())
        }
        #if !TAILREMOTE_RELEASE_APP || TAILREMOTE_UI_TEST
        let uiTestMode = UITestHarness.isEnabled(CommandLine.arguments)
        #else
        let uiTestMode = false
        #endif
        if !uiTestMode && !isInitialPresentation { model.refreshLocal() }
        (window?.contentViewController as? HubViewController)?.render(model.makeState())
        suppressNextBecomeKeyRefresh = !shouldRefresh && !(window?.isKeyWindow ?? false)
        NSApp.setActivationPolicy(.regular)
        window?.makeKeyAndOrderFront(nil)
        window?.repositionTrafficLights()
        NSApp.activate(ignoringOtherApps: true)
        if !uiTestMode { startPolling() }
        if shouldRefresh && !uiTestMode {
            model.refreshPeers()
        }
    }

    @objc private func windowDidResize(_ notification: Notification) {
        window?.repositionTrafficLights()
    }

    @objc private func windowDidEndLiveResize(_ notification: Notification) {
        window?.repositionTrafficLights()
    }

    @objc private func windowDidBecomeKey(_ notification: Notification) {
        #if !TAILREMOTE_RELEASE_APP || TAILREMOTE_UI_TEST
        if UITestHarness.isEnabled(CommandLine.arguments) { return }
        #endif
        model.updater.checkIfStale()
        if suppressNextBecomeKeyRefresh {
            suppressNextBecomeKeyRefresh = false
            return
        }
        model.refreshLocal()
        model.refreshViewingPeers()
        model.refreshPeers()
    }

    @objc private func windowWillStartLiveResize(_ notification: Notification) {
        userResized = true
    }

    private func fitWindowHeight(to desiredContentHeight: CGFloat) {
        guard let window else { return }
        let screenCap = (window.screen?.visibleFrame.height ?? 760) - 48
        let maxAutoHeight = min(HubTheme.maxAutoHeight, max(HubTheme.initialHeight, screenCap))
        let clamped = min(max(ceil(desiredContentHeight), HubTheme.minHeight), maxAutoHeight)
        let currentContentHeight = window.contentRect(forFrameRect: window.frame).height
        if userResized && clamped < currentContentHeight { return }
        guard abs(clamped - currentContentHeight) >= 2, abs(clamped - lastTargetHeight) >= 1 else { return }
        lastTargetHeight = clamped

        let oldFrame = window.frame
        let newFrameRect = window.frameRect(forContentRect: NSRect(x: 0, y: 0, width: oldFrame.width, height: clamped))
        var targetFrame = oldFrame
        targetFrame.size.height = newFrameRect.height
        targetFrame.origin.y = oldFrame.maxY - newFrameRect.height

        if !window.isVisible {
            window.setFrame(targetFrame, display: true, animate: false)
            return
        }
        NSAnimationContext.runAnimationGroup { ctx in
            ctx.duration = 0.22
            ctx.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
            window.animator().setFrame(targetFrame, display: true)
        }
    }

    @objc private func windowWillClose(_ notification: Notification) {
        pollTimer?.invalidate()
        pollTimer = nil
        peerTimer?.invalidate()
        peerTimer = nil
        let closingWindow = notification.object as? NSWindow ?? window
        // Hide Dock icon again once closed.
        DispatchQueue.main.async {
            let hasVisibleMainWindow = NSApp.windows.contains {
                $0 !== closingWindow && $0.isVisible && $0.canBecomeMain && !($0 is NSPanel)
            }
            if !hasVisibleMainWindow {
                NSApp.setActivationPolicy(.accessory)
            }
        }
    }

    private func startPolling() {
        pollTimer?.invalidate()
        pollTimer = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.model.refreshLocal() }
        }
        peerTimer?.invalidate()
        peerTimer = Timer.scheduledTimer(withTimeInterval: 8.0, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.model.refreshPeers(background: true) }
        }
    }
}

// MARK: - Inline Link Label

@MainActor
final class InlineLinkLabel: NSView {
    var onOpenURL: (URL) -> Void = { NSWorkspace.shared.open($0) }

    private let textField = NSTextField(labelWithString: "")
    private var linkPrefix = ""
    private var linkPrefixColor: NSColor = .secondaryLabelColor
    private var linkTitle = ""
    private var linkRange: NSRange?
    private var linkURL: URL?
    private var isHoveringLink = false
    private var isFocused = false
    private var hoverTrackingArea: NSTrackingArea?

    init(size: CGFloat) {
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
        setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        textField.font = NSFont.systemFont(ofSize: size)
        textField.textColor = .secondaryLabelColor
        textField.isEditable = false
        textField.isSelectable = false
        textField.isBezeled = false
        textField.drawsBackground = false
        textField.translatesAutoresizingMaskIntoConstraints = false
        textField.maximumNumberOfLines = 1
        textField.lineBreakMode = .byTruncatingTail
        textField.cell?.usesSingleLineMode = true
        textField.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        addSubview(textField)
        textField.pinEdges(to: self)
    }

    required convenience init?(coder: NSCoder) { fatalError() }

    override var acceptsFirstResponder: Bool { linkURL != nil }

    override var canBecomeKeyView: Bool {
        linkURL != nil && !isHiddenOrHasHiddenAncestor
    }

    override var focusRingType: NSFocusRingType {
        get { linkURL != nil ? .exterior : .none }
        set {}
    }

    override var focusRingMaskBounds: NSRect {
        linkEnclosingRect() ?? bounds
    }

    override func drawFocusRingMask() {
        guard linkURL != nil else { return }
        NSBezierPath(roundedRect: focusRingMaskBounds, xRadius: 3, yRadius: 3).fill()
    }

    override func becomeFirstResponder() -> Bool {
        guard linkURL != nil else { return false }
        isFocused = true
        rebuildAttributedString()
        noteFocusRingMaskChanged()
        return true
    }

    override func resignFirstResponder() -> Bool {
        isFocused = false
        rebuildAttributedString()
        noteFocusRingMaskChanged()
        return true
    }

    override func isAccessibilityElement() -> Bool { linkURL != nil }

    override func accessibilityRole() -> NSAccessibility.Role? {
        linkURL != nil ? .link : super.accessibilityRole()
    }

    override func accessibilityLabel() -> String? {
        linkURL != nil ? "\(linkPrefix) \(linkTitle)" : super.accessibilityLabel()
    }

    override func accessibilityTitle() -> String? {
        linkURL != nil ? linkTitle : super.accessibilityTitle()
    }

    override func accessibilityURL() -> URL? { linkURL }

    override func accessibilityChildren() -> [Any]? {
        linkURL != nil ? [] : super.accessibilityChildren()
    }

    override func accessibilityPerformPress() -> Bool {
        activateLink()
    }

    func setPlainText(_ text: String, color: NSColor) {
        linkURL = nil
        linkRange = nil
        isHoveringLink = false
        isFocused = false
        textField.maximumNumberOfLines = 1
        textField.lineBreakMode = .byTruncatingTail
        textField.cell?.usesSingleLineMode = true
        textField.cell?.wraps = false
        textField.textColor = color
        textField.stringValue = text
        textField.setAccessibilityElement(true)
        textField.cell?.setAccessibilityElement(true)
        noteFocusRingMaskChanged()
    }

    func setInlineLink(prefix: String, prefixColor: NSColor, linkText: String, url: URL) {
        let changed = linkPrefix != prefix || linkPrefixColor != prefixColor || linkTitle != linkText || linkURL != url
        linkPrefix = prefix
        linkPrefixColor = prefixColor
        linkTitle = linkText
        linkURL = url
        textField.maximumNumberOfLines = 0
        textField.lineBreakMode = .byWordWrapping
        textField.cell?.usesSingleLineMode = false
        textField.cell?.wraps = true
        textField.setAccessibilityElement(false)
        textField.cell?.setAccessibilityElement(false)
        if changed || linkRange == nil { rebuildAttributedString() }
        noteFocusRingMaskChanged()
    }

    @discardableResult
    private func activateLink() -> Bool {
        guard let url = linkURL else { return false }
        onOpenURL(url)
        return true
    }

    private func rebuildAttributedString() {
        guard linkURL != nil else { return }
        let baseFont = textField.font ?? NSFont.systemFont(ofSize: 12.5)
        let combined = NSMutableAttributedString(
            string: "\(linkPrefix) ",
            attributes: [.font: baseFont, .foregroundColor: linkPrefixColor]
        )
        let start = combined.length
        var linkAttrs: [NSAttributedString.Key: Any] = [.font: baseFont, .foregroundColor: NSColor.linkColor]
        if isHoveringLink || isFocused { linkAttrs[.underlineStyle] = NSUnderlineStyle.single.rawValue }
        combined.append(NSAttributedString(string: linkTitle, attributes: linkAttrs))
        linkRange = NSRange(location: start, length: combined.length - start)
        textField.attributedStringValue = combined
    }

    private func linkRects() -> [NSRect] {
        guard let linkRange, linkURL != nil, textField.bounds.width > 0, textField.bounds.height > 0 else { return [] }
        let textRect = textField.cell?.titleRect(forBounds: textField.bounds) ?? textField.bounds
        let storage = NSTextStorage(attributedString: textField.attributedStringValue)
        let layoutManager = NSLayoutManager()
        let container = NSTextContainer(size: NSSize(width: textRect.width, height: .greatestFiniteMagnitude))
        container.lineFragmentPadding = 0
        layoutManager.addTextContainer(container)
        storage.addLayoutManager(layoutManager)
        layoutManager.ensureLayout(for: container)

        let glyphRange = layoutManager.glyphRange(forCharacterRange: linkRange, actualCharacterRange: nil)
        var rects: [NSRect] = []
        layoutManager.enumerateEnclosingRects(
            forGlyphRange: glyphRange,
            withinSelectedGlyphRange: NSRange(location: NSNotFound, length: 0),
            in: container
        ) { rect, _ in
            let inField = rect.offsetBy(dx: textRect.origin.x, dy: textRect.origin.y)
            rects.append(self.convert(inField, from: self.textField))
        }
        return rects
    }

    private func linkEnclosingRect() -> NSRect? {
        let rects = linkRects()
        guard var union = rects.first else { return nil }
        for r in rects.dropFirst() { union = union.union(r) }
        return union.insetBy(dx: -2, dy: -1)
    }

    private func isPointInLink(_ point: NSPoint) -> Bool {
        linkRects().contains { $0.insetBy(dx: -2, dy: -2).contains(point) }
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let hoverTrackingArea { removeTrackingArea(hoverTrackingArea) }
        let area = NSTrackingArea(
            rect: bounds,
            options: [.mouseEnteredAndExited, .mouseMoved, .activeInKeyWindow, .inVisibleRect],
            owner: self,
            userInfo: nil
        )
        addTrackingArea(area)
        hoverTrackingArea = area
    }

    private func updateHover(at point: NSPoint) {
        let overLink = isPointInLink(point)
        if overLink != isHoveringLink {
            isHoveringLink = overLink
            rebuildAttributedString()
        }
        if linkURL != nil { (overLink ? NSCursor.pointingHand : NSCursor.arrow).set() }
    }

    override func mouseEntered(with event: NSEvent) { updateHover(at: convert(event.locationInWindow, from: nil)) }
    override func mouseMoved(with event: NSEvent) { updateHover(at: convert(event.locationInWindow, from: nil)) }

    override func mouseExited(with event: NSEvent) {
        if isHoveringLink {
            isHoveringLink = false
            rebuildAttributedString()
        }
        if linkURL != nil { NSCursor.arrow.set() }
    }

    override func mouseDown(with event: NSEvent) {
        if isPointInLink(convert(event.locationInWindow, from: nil)) {
            activateLink()
            return
        }
        super.mouseDown(with: event)
    }

    override func keyDown(with event: NSEvent) {
        if linkURL != nil, event.keyCode == 49 || event.keyCode == 36 || event.keyCode == 76 {
            activateLink()
            return
        }
        super.keyDown(with: event)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        if linkURL != nil { rebuildAttributedString() }
    }
}
