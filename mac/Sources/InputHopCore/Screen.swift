import CoreGraphics

/// The same edge rules as in src/core/Screen.h. Coordinates are global points with the origin at the top left.
struct Screen {
    static let edgeScale: Int32 = 65535

    let displays: [CGRect]
    let bounds: CGRect

    init(displays: [CGRect]) {
        self.displays = displays.isEmpty ? [CGRect(x: 0, y: 0, width: 1, height: 1)] : displays
        bounds = self.displays.dropFirst().reduce(self.displays[0]) { $0.union($1) }
    }

    func contains(_ p: CGPoint) -> Bool { displays.contains { $0.contains(p) } }

    func nearestDisplay(_ p: CGPoint) -> CGRect {
        func distance(_ r: CGRect) -> CGFloat {
            let q = Self.clamp(p, r)
            return (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y)
        }
        return displays.first { $0.contains(p) } ?? displays.min { distance($0) < distance($1) }!
    }

    static func clamp(_ p: CGPoint, _ r: CGRect) -> CGPoint {
        CGPoint(x: min(max(p.x, r.minX), r.maxX - 1), y: min(max(p.y, r.minY), r.maxY - 1))
    }

    func edgeRatio(_ p: CGPoint, _ side: Side) -> Int32 {
        let position = side.isHorizontal ? p.y - bounds.minY : p.x - bounds.minX
        let size = max(1, (side.isHorizontal ? bounds.height : bounds.width) - 1)
        return Int32(min(max(position / size, 0), 1) * CGFloat(Self.edgeScale))
    }

    /// A point slightly inside the edge, so that a shaking hand does not throw the cursor right back.
    func edgePoint(_ side: Side, ratio: Int32) -> CGPoint {
        let r = CGFloat(min(max(ratio, 0), Self.edgeScale)) / CGFloat(Self.edgeScale)
        var p = CGPoint(x: bounds.minX + r * (bounds.width - 1), y: bounds.minY + r * (bounds.height - 1))
        switch side {
        case .right: p.x = bounds.maxX - 1
        case .left: p.x = bounds.minX
        case .top: p.y = bounds.minY
        case .bottom: p.y = bounds.maxY - 1
        }
        return Self.clamp(p, nearestDisplay(p).insetBy(dx: 4, dy: 4))
    }

    /// The cursor at from tries to reach to: does it hit the given side, with no other display behind it?
    func crossesEdge(from: CGPoint, to: CGPoint, _ side: Side) -> Bool {
        let d = nearestDisplay(from)
        var outside = from
        let hit: Bool
        switch side {
        case .right: hit = to.x >= d.maxX - 1; outside.x = d.maxX
        case .left: hit = to.x <= d.minX; outside.x = d.minX - 1
        case .top: hit = to.y <= d.minY; outside.y = d.minY - 1
        case .bottom: hit = to.y >= d.maxY - 1; outside.y = d.maxY
        }
        return hit && !contains(outside)
    }
}
