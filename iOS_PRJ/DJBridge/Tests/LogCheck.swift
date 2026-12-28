import Foundation

@main enum LogCheck {
  static func main() throws {
    let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    defer { try? FileManager.default.removeItem(at: root) }
    let book = EventLog(root: root)
    book.record(.app, "启动")
    book.record(.radio, "信号强度 (dBm)", number: -51)
    let sample = Port("USB-C seq=0 state=ON control=YES")!
    book.port(sample, action: "已确认开启")
    let restored = EventLog(root: root)
    precondition(restored.entries.count == 3)
    let file = try restored.export()
    let raw = try String(contentsOf: file, encoding: .utf8)
    precondition(
      file.pathExtension == "txt" && raw.contains("USB-C 0") && raw.contains("已确认开启")
        && raw.contains("-51"))
    precondition(raw.range(of: "[0-9a-fA-F]{32}", options: .regularExpression) == nil)
    restored.clear()
    precondition(!FileManager.default.fileExists(atPath: file.path))
    precondition(EventLog(root: root).entries.isEmpty)
    let ring = EventLog(root: root, transient: true)
    for i in 0...520 { ring.record(.board, "测试", number: i) }
    precondition(ring.entries.count == 500 && ring.entries[0].text == "测试 21")
    let device=BoardLogTransfer(token:7,firmware:"1.0")
    try device.receive("DLOG 7 BEGIN 96 5000000000")
    for i in 1...96 {try device.receive("DLOG 7 \(i) \(4294967296+i) \(1+(i-1)%25) 1 2")}
    precondition(!device.complete && device.count==96 && (try? device.write(in:root))==nil)
    try device.receive("DLOG 7 END")
    let dump=try device.write(in:root)
    let parsed=try String(contentsOf:dump.url,encoding:.utf8)
    precondition(parsed.contains("固件 1.0") && parsed.contains("手机认证成功") && parsed.contains("最低") && parsed.contains("96 条"))
    dump.remove()
    precondition(!FileManager.default.fileExists(atPath:dump.url.path))
    for bad in ["DLOG 7 END","DLOG 7 2 50 7 1 0","DLOG 7 1 500 7 0 0","DLOG 8 1 1 1 0 0","DLOG 7 1 1 1 raw 0","DLOG 7 1 2 128 0 0"] {
      let test=BoardLogTransfer(token:7,firmware:"1.0")
      try test.receive("DLOG 7 BEGIN 1 100")
      do {try test.receive(bad);preconditionFailure("invalid row accepted")} catch {}
    }
    print("PASS ESP32 log: complete snapshot, 96 rows, foreign, malformed and partial records refused, protected file and cleanup")
    print("PASS: save, relaunch, UTF-8 txt export, cleanup, clear, 500-entry history")
  }
}
