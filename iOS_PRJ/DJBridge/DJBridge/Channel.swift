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

// The public key is provisional until the board confirms it over the new channel.
struct PairOffer {
  let key: Data
  let claimed: Bool
  let expired: Bool

  init(_ value: Data) throws {
    guard value.count == 70, value.prefix(4) == Data("DJ/1".utf8),
      let state = value.dropFirst(4).first, state <= 2, value.suffix(65).first == 4
    else { throw Channel.Failure.badRecord }
    key = Data(value.suffix(65))
    claimed = state == 1
    expired = state == 2
  }

  static func request(publicKey: Data, channel: inout Channel) throws -> Data {
    guard publicKey.count == 65, publicKey.first == 4 else { throw Channel.Failure.badRecord }
    let proof = try channel.encode(Data("pair1".utf8))
    guard proof.count == 37 else { throw Channel.Failure.badRecord }
    return Data("JOIN".utf8) + publicKey + proof
  }
}
