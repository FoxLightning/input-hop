// Must match src/core/Message.h.
public enum MsgType: UInt8 { case hello = 1, ping, enter, leave, move, button, wheel, pong, key }

/// A side of the screen.
public enum Side: UInt8 {
    case right = 0, left, top, bottom

    var opposite: Side {
        switch self {
        case .right: return .left
        case .left: return .right
        case .top: return .bottom
        case .bottom: return .top
        }
    }

    var isHorizontal: Bool { self == .right || self == .left }
}

/// The meaning of the fields for every type is described in src/core/Message.h.
public struct Msg: Equatable {
    public static let size = 12

    public var type: UInt8
    public var a: UInt8
    public var b: UInt8
    public var x: Int32
    public var y: Int32

    public init(_ type: MsgType, a: UInt8 = 0, b: UInt8 = 0, x: Int32 = 0, y: Int32 = 0) {
        self.type = type.rawValue
        self.a = a
        self.b = b
        self.x = x
        self.y = y
    }

    init(wire: [UInt8]) {
        func int(_ at: Int) -> Int32 {
            Int32(bitPattern: (0..<4).reduce(UInt32(0)) { $0 | UInt32(wire[at + $1]) << (8 * UInt32($1)) })
        }
        type = wire[0]
        a = wire[1]
        b = wire[2]
        x = int(4)
        y = int(8)
    }

    var wire: [UInt8] {
        var out: [UInt8] = [type, a, b, 0]
        for value in [x, y] { withUnsafeBytes(of: value.littleEndian) { out.append(contentsOf: $0) } }
        return out
    }
}
