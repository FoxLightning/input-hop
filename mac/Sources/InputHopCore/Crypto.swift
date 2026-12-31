import CommonCrypto
import CryptoKit
import Foundation

// Must match src/core/Crypto.cpp.
public enum Pairing {
    static let alphabet = Set("ABCDEFGHJKLMNPQRSTUVWXYZ23456789")
    static let codeLength = 14
    static let keyIterations: UInt32 = 1_000_000

    /// nil if the code is not valid.
    public static func normalize(_ code: String) -> String? {
        let out = code.uppercased().filter { $0 != "-" && !$0.isWhitespace }
        return out.count == codeLength && out.allSatisfy(alphabet.contains) ? out : nil
    }

    /// Slow on purpose, a fraction of a second.
    public static func masterKey(normalizedCode: String) -> SymmetricKey? {
        let salt = Array("InputHop/2 master".utf8)
        var out = [UInt8](repeating: 0, count: 32)
        let status = CCKeyDerivationPBKDF(CCPBKDFAlgorithm(kCCPBKDF2), normalizedCode, normalizedCode.utf8.count,
                                          salt, salt.count, CCPseudoRandomAlgorithm(kCCPRFHmacAlgSHA256),
                                          keyIterations, &out, out.count)
        return status == kCCSuccess ? SymmetricKey(data: out) : nil
    }

    static func sessionKey(master: SymmetricKey, label: String, hostNonce: [UInt8], guestNonce: [UInt8]) -> SymmetricKey {
        let input = Array(label.utf8) + hostNonce + guestNonce
        return SymmetricKey(data: Data(HMAC<SHA256>.authenticationCode(for: input, using: master)))
    }
}

/// AES-256-GCM in one direction. The nonce is a counter, so the key must be new in every session.
struct CipherStream {
    static let tagSize = 16

    private let key: SymmetricKey
    private var counter: UInt64 = 0

    init(key: SymmetricKey) { self.key = key }

    private mutating func nextNonce() throws -> AES.GCM.Nonce {
        var bytes = [UInt8](repeating: 0, count: 4)
        withUnsafeBytes(of: counter.littleEndian) { bytes.append(contentsOf: $0) }
        counter += 1
        return try AES.GCM.Nonce(data: bytes)
    }

    mutating func seal(_ plain: [UInt8]) -> [UInt8]? {
        guard let nonce = try? nextNonce(), let box = try? AES.GCM.seal(plain, using: key, nonce: nonce) else { return nil }
        return Array(box.ciphertext) + Array(box.tag)
    }

    mutating func open(_ frame: [UInt8]) -> [UInt8]? {
        guard let nonce = try? nextNonce(),
              let box = try? AES.GCM.SealedBox(nonce: nonce, ciphertext: frame.dropLast(Self.tagSize),
                                               tag: frame.suffix(Self.tagSize)),
              let plain = try? AES.GCM.open(box, using: key) else { return nil }
        return Array(plain)
    }
}
