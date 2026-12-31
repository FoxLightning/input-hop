import CryptoKit
import Foundation

public struct PingStats {
    public var count = 0
    public var lastUs: UInt32 = 0
    public var averageUs: UInt32 = 0
    public var maxUs: UInt32 = 0
}

enum LinkResult { case handshakeFailed, wrongVersion, wrongCode, disconnected }

/// Wraps around every 71 minutes, so it is only good for differences.
private func nowUs() -> UInt32 { UInt32(truncatingIfNeeded: DispatchTime.now().uptimeNanoseconds / 1000) }

/// The guest end of the connection described in src/core/Link.cpp. One object serves one Client session.
final class Link {
    private static let magic = Array("MBR".utf8)
    /// Must match src/core/Link.cpp. See docs/ADR/001_ProtocolVersion.md.
    private static let protocolVersion = UInt8(ascii: "2")
    private static let nonceSize = 16
    private static let frameSize = Msg.size + CipherStream.tagSize
    private static let deadPeerTimeout = timeval(tv_sec: 3, tv_usec: 500_000)

    private let lock = NSLock()
    private var fd: Int32 = -1
    private var tx: CipherStream?
    private var interrupted = false

    private let pingLock = NSLock()
    private var ping = PingStats()
    private var pingSum: UInt64 = 0

    /// Blocks the thread until the link breaks. Owns the socket.
    func run(socket: Int32, master: SymmetricKey, onReady: () -> Void, onMessage: (Msg) -> Void) -> LinkResult {
        var on: Int32 = 1
        var timeout = Self.deadPeerTimeout
        let intSize = socklen_t(MemoryLayout<Int32>.size), timeSize = socklen_t(MemoryLayout<timeval>.size)
        setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, &on, intSize)
        setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &on, intSize)
        setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, timeSize)
        setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, timeSize)

        lock.lock()
        let cancelled = interrupted
        if !cancelled { fd = socket }
        lock.unlock()
        defer {
            lock.lock()
            fd = -1
            tx = nil
            lock.unlock()
            close(socket)
        }
        if cancelled { return .handshakeFailed }

        // Handshake
        let mine = (0..<Self.nonceSize).map { _ in UInt8.random(in: .min ... .max) }
        guard sendAll(socket, Self.magic + [Self.protocolVersion] + mine),
              let greeting = receive(socket, Self.magic.count + 1 + Self.nonceSize),
              Array(greeting.prefix(Self.magic.count)) == Self.magic else { return .handshakeFailed }
        guard greeting[Self.magic.count] == Self.protocolVersion else { return .wrongVersion }
        let theirs = Array(greeting.dropFirst(Self.magic.count + 1))
        var rx = CipherStream(key: Pairing.sessionKey(master: master, label: "host->guest", hostNonce: theirs, guestNonce: mine))
        let guestKey = Pairing.sessionKey(master: master, label: "guest->host", hostNonce: theirs, guestNonce: mine)
        lock.lock()
        tx = CipherStream(key: guestKey)
        lock.unlock()

        // Both sides prove that they know the code: a Hello made with another code does not decrypt.
        guard send(Msg(.hello)), let frame = receive(socket, Self.frameSize) else { return .handshakeFailed }
        guard let hello = rx.open(frame), hello[0] == MsgType.hello.rawValue else { return .wrongCode }

        _ = takePing()
        // The Ping also tells the other side that the link is alive.
        let timer = DispatchSource.makeTimerSource(queue: DispatchQueue(label: "InputHop.ping", qos: .userInteractive))
        timer.schedule(deadline: .now(), repeating: .milliseconds(100), leeway: .milliseconds(5))
        timer.setEventHandler { [weak self] in _ = self?.send(Msg(.ping, x: Int32(bitPattern: nowUs()))) }
        timer.resume()
        defer { timer.cancel() }

        onReady()
        while let frame = receive(socket, Self.frameSize) {
            let received = nowUs()
            guard let plain = rx.open(frame) else { break }
            let msg = Msg(wire: plain)
            switch MsgType(rawValue: msg.type) {
            case .ping:
                _ = send(Msg(.pong, x: msg.x, y: Int32(bitPattern: nowUs() &- received)))
            case .pong:
                recordPing(received &- UInt32(bitPattern: msg.x) &- UInt32(bitPattern: msg.y))
            default:
                onMessage(msg)
            }
        }
        return .disconnected
    }

    /// Thread-safe. A failed send breaks the link.
    @discardableResult
    func send(_ msg: Msg) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        guard fd >= 0, let frame = tx?.seal(msg.wire) else { return false }
        if sendAll(fd, frame) { return true }
        shutdown(fd, SHUT_RDWR)
        return false
    }

    /// Breaks the link for good: a later run() returns at once.
    func interrupt() {
        lock.lock()
        defer { lock.unlock() }
        interrupted = true
        if fd >= 0 { shutdown(fd, SHUT_RDWR) }
    }

    /// Measurements since the previous call.
    func takePing() -> PingStats {
        pingLock.lock()
        defer { pingLock.unlock() }
        var out = ping
        if out.count > 0 { out.averageUs = UInt32(pingSum / UInt64(out.count)) }
        ping = PingStats()
        pingSum = 0
        return out
    }

    private func recordPing(_ rtt: UInt32) {
        pingLock.lock()
        defer { pingLock.unlock() }
        ping.count += 1
        ping.lastUs = rtt
        ping.maxUs = max(ping.maxUs, rtt)
        pingSum += UInt64(rtt)
    }

    private func sendAll(_ fd: Int32, _ data: [UInt8]) -> Bool {
        var sent = 0
        while sent < data.count {
            let n = data.withUnsafeBytes { Darwin.send(fd, $0.baseAddress! + sent, data.count - sent, 0) }
            if n < 0 && errno == EINTR { continue }
            if n <= 0 { return false }
            sent += n
        }
        return true
    }

    private func receive(_ fd: Int32, _ size: Int) -> [UInt8]? {
        var data = [UInt8](repeating: 0, count: size)
        var got = 0
        while got < size {
            let n = data.withUnsafeMutableBytes { recv(fd, $0.baseAddress! + got, size - got, 0) }
            if n < 0 && errno == EINTR { continue }
            if n <= 0 { return nil }
            got += n
        }
        return data
    }
}
