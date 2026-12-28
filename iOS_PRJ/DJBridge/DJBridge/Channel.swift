import CryptoKit
import Foundation

/// Application channel v2. One authenticated record per BLE operation.
/// Separate write and notify keys, per-connection random inputs from both peers.
struct Channel {
  private let outgoing: SymmetricKey
  private let incoming: SymmetricKey
  private var writeIndex: UInt32 = 0
  private var readIndex: UInt32 = 0
  private let hello: Data
  enum Failure: Error { case badRecord, keyUnavailable }

  init(shared: SharedSecret, challenge: Data, random: Data, phone: Bool = true) throws {
    guard challenge.count == 16, random.count == 16 else { throw Failure.badRecord }
    let key = shared.hkdfDerivedSymmetricKey(
      using: SHA256.self, salt: challenge + random,
      sharedInfo: Data("PowerBridge/2".utf8), outputByteCount: 64)
    let toBoard = key.withUnsafeBytes { SymmetricKey(data: $0.prefix(32)) }
    let toPhone = key.withUnsafeBytes { SymmetricKey(data: $0.suffix(32)) }
    outgoing = phone ? toBoard : toPhone
    incoming = phone ? toPhone : toBoard
    hello = phone ? random : Data()
  }
  private func nonce(_ count: UInt32) throws -> AES.GCM.Nonce {
    var big = count.bigEndian
    let data = Data(repeating: 0, count: 8) + withUnsafeBytes(of: &big) { Data($0) }
    return try AES.GCM.Nonce(data: data)
  }
  mutating func encode(_ plain: Data) throws -> Data {
    guard writeIndex < UInt32.max, !plain.isEmpty else { throw Failure.badRecord }
    let sealed = try AES.GCM.seal(plain, using: outgoing, nonce: nonce(writeIndex))
    let prefix = writeIndex == 0 ? hello : Data()
    writeIndex += 1
    return prefix + sealed.ciphertext + sealed.tag
  }
  mutating func decode(_ data: Data) throws -> Data {
    guard readIndex < UInt32.max, data.count > 16 else { throw Failure.badRecord }
    let box = try AES.GCM.SealedBox(
      nonce: nonce(readIndex), ciphertext: data.dropLast(16), tag: data.suffix(16))
    let value = try AES.GCM.open(box, using: incoming)
    readIndex += 1
    return value
  }
}
