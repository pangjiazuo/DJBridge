import CryptoKit
import Foundation

@main enum ChannelCheck {
  static func main() throws {
    let a = P256.KeyAgreement.PrivateKey()
    let b = P256.KeyAgreement.PrivateKey()
    let challenge = Data(repeating: 50, count: 16)
    let random = Data(repeating: 60, count: 16)
    let shared = try a.sharedSecretFromKeyAgreement(with: b.publicKey)
    var phone = try Channel(shared: shared, challenge: challenge, random: random)
    var board = try Channel(
      shared: b.sharedSecretFromKeyAgreement(with: a.publicKey), challenge: challenge,
      random: random, phone: false)
    let msg = Data("hello".utf8)
    let hello = try phone.encode(msg)
    precondition(hello.count == 37 && hello.prefix(16) == random)
    let received = try board.decode(Data(hello.dropFirst(16)))
    precondition(received == msg)
    let reply = try board.encode(Data("HELLO\n".utf8))
    let decoded = try phone.decode(reply)
    precondition(decoded == Data("HELLO\n".utf8))
    let scan = try phone.encode(Data("scan".utf8))
    let request = try board.decode(scan)
    precondition(request == Data("scan".utf8))
    print("PASS duplex encrypted commands")
    let offerBytes = Data("DJ/1".utf8) + Data([0]) + b.publicKey.x963Representation
    let offer = try PairOffer(offerBytes)
    precondition(!offer.expired && !offer.claimed && offer.key == b.publicKey.x963Representation)
    var invalid = offerBytes
    invalid[4] = 3
    precondition((try? PairOffer(invalid)) == nil)
    precondition((try? PairOffer(offerBytes.dropLast())) == nil)
    var candidate = try Channel(shared: shared, challenge: challenge, random: random)
    let frame = try PairOffer.request(publicKey: a.publicKey.x963Representation, channel: &candidate)
    precondition(frame.count == 106 && frame.prefix(4) == Data("JOIN".utf8))
    precondition(frame[4..<69] == a.publicKey.x963Representation)
    var receiver = try Channel(shared: shared, challenge: challenge, random: Data(frame[69..<85]), phone: false)
    let proof = try receiver.decode(Data(frame.dropFirst(85)))
    precondition(proof == Data("pair1".utf8))
    let ack = try candidate.decode(receiver.encode(Data("PAIRED\n".utf8)))
    precondition(ack == Data("PAIRED\n".utf8))
    let after = try receiver.decode(candidate.encode(Data("scan".utf8)))
    precondition(after == Data("scan".utf8))
    print("PASS BLE enrollment and first command")
  }
}
