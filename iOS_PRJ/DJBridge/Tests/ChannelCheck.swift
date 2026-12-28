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
  }
}
