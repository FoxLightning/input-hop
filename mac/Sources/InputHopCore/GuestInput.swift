import CoreGraphics
import Foundation

/// Where the replayed input goes: SystemOutput, or a recorder in the checks.
public protocol InputOutput: AnyObject {
    var displays: [CGRect] { get }
    var cursor: CGPoint { get }
    var doubleClickInterval: Double { get }

    /// button is the held one: macOS has separate events for dragging.
    func move(to: CGPoint, dx: Double, dy: Double, button: Int?, flags: CGEventFlags)
    func button(_ index: Int, down: Bool, at: CGPoint, clicks: Int, flags: CGEventFlags)
    func scroll(up: Int32, right: Int32, flags: CGEventFlags)
    func key(_ code: CGKeyCode, down: Bool, isRepeat: Bool, flags: CGEventFlags)
    func modifier(_ code: CGKeyCode, flags: CGEventFlags)
    func toggleCapsLock()
    func media(_ key: MediaKey, down: Bool, isRepeat: Bool)
}

/// Replays the received input and returns the mouse when the cursor goes back past the edge, like src/core/GuestInput.cpp.
/// Belongs to one thread.
public final class GuestInput {
    private struct PhysicalKey: Hashable {
        let scan: Int32, extended: Bool, virtualKey: Int32
    }

    private static let wheelNotch = 120.0
    private static let linesPerNotch = 3.0
    private static let clickSlop: CGFloat = 4

    private let output: InputOutput
    private let speed: Double
    private let ctrlAsCommand: Bool
    private let send: (Msg) -> Void

    private var inside = false
    private var returnSide = Side.left
    private var screen = Screen(displays: [])
    private var position = CGPoint.zero
    private var lastMove = 0.0
    private var heldButtons: [Int] = []
    private var heldKeys: [PhysicalKey: KeyAction] = [:]
    private var scrollRest = (up: 0.0, right: 0.0)
    private var lastClick = (button: -1, time: 0.0, at: CGPoint.zero, count: 0)

    public init(output: InputOutput, speedPercent: Int = 100, ctrlAsCommand: Bool = false, send: @escaping (Msg) -> Void) {
        self.output = output
        speed = Double(speedPercent) / 100
        self.ctrlAsCommand = ctrlAsCommand
        self.send = send
    }

    public func handle(_ msg: Msg) {
        if msg.type == MsgType.enter.rawValue {
            guard let side = Side(rawValue: msg.a) else { return }
            returnSide = side.opposite
            inside = true
            scrollRest = (0, 0)
            screen = Screen(displays: output.displays)
            place(screen.edgePoint(returnSide, ratio: msg.x), dx: 0, dy: 0)
            return
        }
        guard inside else { return }
        switch MsgType(rawValue: msg.type) {
        case .leave:
            releaseAll()
            inside = false
        case .move: move(Double(msg.x) * speed, Double(msg.y) * speed)
        case .button: button(Int(msg.a), down: msg.b != 0)
        case .wheel: wheel(Double(msg.x), horizontal: msg.a != 0)
        case .key: key(msg)
        default: break
        }
    }

    public func releaseAll() {
        // Modifiers go last, so that a held shortcut does not turn into a plain letter.
        let keys = heldKeys.sorted { !isModifier($0.value) && isModifier($1.value) }
        for (physical, action) in keys {
            heldKeys[physical] = nil
            release(action)
        }
        for index in heldButtons { button(index, down: false) }
    }

    private var now: Double { ProcessInfo.processInfo.systemUptime }

    private var flags: CGEventFlags {
        heldKeys.values.reduce(into: CGEventFlags()) { result, action in
            if case .key(let code) = action, let modifier = KeyMap.modifiers[code] { result.insert(modifier) }
        }
    }

    private func isModifier(_ action: KeyAction) -> Bool {
        if case .key(let code) = action { return KeyMap.modifiers[code] != nil }
        return false
    }

    /// The trackpad may have moved the cursor during the pause.
    private func refreshPosition() {
        guard now - lastMove > 0.1 else { return }
        screen = Screen(displays: output.displays)
        position = output.cursor
    }

    private func place(_ p: CGPoint, dx: Double, dy: Double) {
        position = p
        lastMove = now
        output.move(to: p, dx: dx, dy: dy, button: heldButtons.first, flags: flags)
    }

    private func move(_ dx: Double, _ dy: Double) {
        guard dx != 0 || dy != 0 else { return }
        refreshPosition()
        var to = CGPoint(x: position.x + dx, y: position.y + dy)
        let towardsHost: Bool
        switch returnSide {
        case .left: towardsHost = dx < 0
        case .right: towardsHost = dx > 0
        case .top: towardsHost = dy < 0
        case .bottom: towardsHost = dy > 0
        }
        if towardsHost && heldButtons.isEmpty && screen.crossesEdge(from: position, to: to, returnSide) {
            releaseAll()
            inside = false
            send(Msg(.leave, x: screen.edgeRatio(to, returnSide)))
            return
        }
        if !screen.contains(to) { to = Screen.clamp(to, screen.nearestDisplay(to)) }
        place(to, dx: dx, dy: dy)
    }

    private func button(_ index: Int, down: Bool) {
        guard (0..<5).contains(index), heldButtons.contains(index) != down else { return }
        refreshPosition()
        if down {
            heldButtons.append(index)
            // macOS does not count clicks of artificial events by itself.
            let again = lastClick.button == index && now - lastClick.time <= output.doubleClickInterval
                && abs(position.x - lastClick.at.x) <= Self.clickSlop && abs(position.y - lastClick.at.y) <= Self.clickSlop
            lastClick = (index, now, position, again ? lastClick.count + 1 : 1)
        } else {
            heldButtons.removeAll { $0 == index }
        }
        let clicks = lastClick.button == index ? lastClick.count : 1
        output.button(index, down: down, at: position, clicks: clicks, flags: flags)
    }

    private func wheel(_ delta: Double, horizontal: Bool) {
        let lines = delta / Self.wheelNotch * Self.linesPerNotch
        // Precise wheels send parts of a notch.
        if horizontal { scrollRest.right += lines } else { scrollRest.up += lines }
        let up = scrollRest.up.rounded(.towardZero), right = scrollRest.right.rounded(.towardZero)
        guard up != 0 || right != 0 else { return }
        scrollRest.up -= up
        scrollRest.right -= right
        output.scroll(up: Int32(clamping: Int(up)), right: Int32(clamping: Int(right)), flags: flags)
    }

    private func key(_ msg: Msg) {
        let physical = PhysicalKey(scan: msg.x, extended: msg.a != 0, virtualKey: msg.x == 0 ? msg.y : 0)
        if msg.b == 0 {
            if let action = heldKeys.removeValue(forKey: physical) { release(action) }
            return
        }
        let isRepeat = heldKeys[physical] != nil
        guard let action = heldKeys[physical] ?? KeyMap.action(scan: msg.x, extended: msg.a != 0, virtualKey: msg.y,
                                                              ctrlAsCommand: ctrlAsCommand) else { return }
        heldKeys[physical] = action
        switch action {
        case .media(let key): output.media(key, down: true, isRepeat: isRepeat)
        case .key(KeyMap.capsLock): if !isRepeat { output.toggleCapsLock() }
        case .key(let code) where KeyMap.modifiers[code] != nil: if !isRepeat { output.modifier(code, flags: flags) }
        case .key(let code): output.key(code, down: true, isRepeat: isRepeat, flags: flags.union(KeyMap.ownFlags(code)))
        }
    }

    /// The key is already out of heldKeys, so flags no longer include it.
    private func release(_ action: KeyAction) {
        switch action {
        case .media(let key): output.media(key, down: false, isRepeat: false)
        case .key(KeyMap.capsLock): break
        case .key(let code) where KeyMap.modifiers[code] != nil: output.modifier(code, flags: flags)
        case .key(let code): output.key(code, down: false, isRepeat: false, flags: flags.union(KeyMap.ownFlags(code)))
        }
    }
}
