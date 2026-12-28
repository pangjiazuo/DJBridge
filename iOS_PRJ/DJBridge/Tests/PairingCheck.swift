import CryptoKit
import Foundation

// Round-trip with ESP32 tests/host/test_profile.c using an in-memory NVS and two test phones.
@main enum PairingCheck {
  static func main() throws {
    let firmware = Process()
    let input = Pipe(), output = Pipe()
    firmware.executableURL = URL(fileURLWithPath: CommandLine.arguments[1])
    firmware.arguments = ["pair-test"]
    firmware.standardInput = input
    firmware.standardOutput = output
    try firmware.run()
    let publicBytes = output.fileHandleForReading.readData(ofLength: 65)
    let board = try P256.KeyAgreement.PublicKey(x963Representation: publicBytes)
    let owner = P256.KeyAgreement.PrivateKey()
    func request(_ key: P256.KeyAgreement.PrivateKey, _ first: UInt8) throws -> Channel {
      let shared = try key.sharedSecretFromKeyAgreement(with: board)
      var channel = try Channel(shared: shared, challenge: Data([first] + Array(repeating: 0, count: 15)),
                                random: Data(UUID().uuidString.utf8.prefix(16)))
      let frame = try PairOffer.request(publicKey: key.publicKey.x963Representation, channel: &channel)
      try input.fileHandleForWriting.write(contentsOf: frame)
      return channel
    }
    var channel = try request(owner, 1)
    _ = try request(P256.KeyAgreement.PrivateKey(), 1)
    let reply = try channel.decode(output.fileHandleForReading.readData(ofLength: 31))
    precondition(reply == Data("PAIRED\nHELLO 5\n".utf8))
    try input.fileHandleForWriting.write(contentsOf: channel.encode(Data("scan".utf8)))
    _ = try request(owner, 3)
    try input.fileHandleForWriting.close()
    firmware.waitUntilExit()
    precondition(firmware.terminationStatus == 0)
    print("PASS Swift ↔ firmware: enrollment, acknowledgement, scan, timeout, proximity, original owner, release and new owner")
  }
}
