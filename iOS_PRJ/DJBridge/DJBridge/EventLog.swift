import Combine
import Foundation

/// Record only predefined events plus bounded numeric metadata. No wire payloads,
/// device identifiers, user input or third-party error descriptions belong here.
final class EventLog: ObservableObject {
  enum Area: String, Codable {
    case app = "应用"
    case radio = "蓝牙"
    case board = "DJBridge"
    case power = "电源"
    case access = "授权"
    case usb = "端口"
    case automation = "自动化"
  }
  struct Entry: Identifiable, Codable {
    let id: UUID
    let time: Date
    let area: Area
    let text: String
  }
  static let limit = 500
  @Published private(set) var entries = [Entry]()
  @Published private(set) var writeFailed = false
  private let path: URL?
  private let folder: URL
  private let format: DateFormatter
  private let manager = FileManager.default
  private let prefix = "DJBridge-"
  init(root: URL? = nil, transient: Bool = false) {
    let location = root ?? URL.applicationSupportDirectory
    path = transient ? nil : location.appendingPathComponent("Events.json")
    folder = (root ?? FileManager.default.temporaryDirectory).appendingPathComponent(
      "DJBridgeExport", isDirectory: true)
    let f = DateFormatter()
    f.locale = Locale(identifier: "en_US_POSIX")
    f.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS Z"
    format = f
    // Migrate both the stored category and the historical display strings.
    let legacy = String(
      decoding: [0xe6, 0xa1, 0xa5, 0xe6, 0x8e, 0xa5, 0xe6, 0x9d, 0xbf] as [UInt8], as: UTF8.self)
    if let path, let data = try? Data(contentsOf: path),
      let history = try? JSONDecoder().decode(
        [Entry].self,
        from: Data(
          String(decoding: data, as: UTF8.self).replacingOccurrences(of: legacy, with: "DJBridge")
            .utf8))
    {
      entries = Array(history.suffix(Self.limit))
    }
    discardExport()
  }

  func record(_ area: Area, _ event: StaticString, number: Int? = nil) {
    let suffix = number.map { " \($0)" } ?? ""
    entries.append(.init(id: UUID(), time: Date(), area: area, text: event.description + suffix))
    if entries.count > Self.limit { entries.removeFirst(entries.count - Self.limit) }
    save()
  }
  func port(_ port: Port, action: StaticString) {
    let message = "\(port.title)　\(action.description)"
    entries.append(.init(id: UUID(), time: Date(), area: .usb, text: message))
    if entries.count > Self.limit { entries.removeFirst(entries.count - Self.limit) }
    save()
  }
  private func save() {
    guard let path else { return }
    do {
      try manager.createDirectory(
        at: path.deletingLastPathComponent(), withIntermediateDirectories: true)
      var url = path
      try JSONEncoder().encode(entries).write(
        to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
      var attrib = URLResourceValues()
      attrib.isExcludedFromBackup = true
      try url.setResourceValues(attrib)
      writeFailed = false
    } catch { writeFailed = true }
  }
  func clear() {
    entries.removeAll()
    save()
    discardExport()
  }
  func discardExport() {
    guard let items = try? manager.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
    else { return }
    for url in items where url.lastPathComponent.hasPrefix(prefix) && url.pathExtension == "txt" {
      try? manager.removeItem(at: url)
    }
  }
  func export() throws -> URL {
    try manager.createDirectory(at: folder, withIntermediateDirectories: true)
    let now = Date()
    let url = folder.appendingPathComponent(
      prefix + String(Int(now.timeIntervalSince1970)) + ".txt")
    let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "test"
    let build = Bundle.main.infoDictionary?["CFBundleVersion"] as? String ?? "0"
    let os = ProcessInfo.processInfo.operatingSystemVersion
    let head = [
      "DJBridge \(version) (\(build))",
      "iOS \(os.majorVersion).\(os.minorVersion).\(os.patchVersion)",
      "导出时间 \(format.string(from:now))", "",
    ]
    let lines = entries.map { "\(format.string(from:$0.time)) [\($0.area.rawValue)] \($0.text)" }
    let bytes = Data(((head + lines).joined(separator: "\n") + "\n").utf8)
    try bytes.write(to: url, options: [.atomic, .completeFileProtection])
    return url
  }
}

// Device logs and iPhone history have separate sources. Only accept the
// board event vocabulary and bounded numeric fields from a complete snapshot.
struct BoardLogFile: Identifiable {
  let url: URL
  var id: URL { url }
  func remove() { try? FileManager.default.removeItem(at: url) }
}
enum BoardLogError: Error { case invalid }
final class BoardLogTransfer {
  let token: Int
  let firmware: String
  private var limit: Int?
  private var at: UInt64 = 0
  private var last: UInt64 = 0
  private var rows = [String]()
  private(set) var complete = false
  var count: Int { rows.count }
  init(token: Int, firmware: String) {
    self.token = token
    self.firmware = firmware
  }
  func receive(_ line: String) throws {
    let f = line.split(separator: " ")
    guard !complete, f.count >= 3, f[0] == "DLOG", Int(f[1]) == token else {
      throw BoardLogError.invalid
    }
    if f[2] == "BEGIN" {
      guard limit == nil, f.count == 5, let n = Int(f[3]), (1...96).contains(n),
        let ms = UInt64(f[4])
      else { throw BoardLogError.invalid }
      limit = n
      at = ms
      return
    }
    guard let limit else { throw BoardLogError.invalid }
    if f[2] == "END" {
      guard f.count == 3, rows.count == limit else { throw BoardLogError.invalid }
      complete = true
      return
    }
    guard f.count == 7, rows.count < limit, Int(f[2]) == rows.count + 1,
      let ms = UInt64(f[3]), ms >= last, ms <= at,
      let code = Int(f[4]), let a = UInt32(f[5]), let b = UInt32(f[6])
    else { throw BoardLogError.invalid }
    let note: String
    switch code {
    case 1: note = "启动，复位原因码 \(a)"
    case 2: note = "恢复 \(a) 条规则，自动连接\(b==1 ? "开启":"关闭")"
    case 3: note = "手机认证成功"
    case 4: note = "手机断开"
    case 5: note = "电源认证成功，型号代码 \(String(a,radix:16,uppercase:true))"
    case 6: note = "电源连接中断，连接阶段 \(a)，会话阶段 \(b)"
    case 7: note = "端口 \(a) 个，无效端口表累计 \(b) 次"
    case 8: note = "校时完成，来源 " + ([1: "iPhone", 2: "电源", 3: "板载时钟", 4: "网络"][a] ?? "其他")
    case 9: note = "已保存 \(a) 条自动化"
    case 10:
      let target = b & 127
      let label = target == 9 ? "照明灯" : target > 0 && target < 9 ? Port.titles[Int(target)] : "未知动作"
      note = "规则 \(a) 开始执行，\(b & 128 == 0 ? "关闭":"开启") \(label)"
    case 11: note = "规则 \(a) 回读成功，第 \(b) 次尝试"
    case 12: note = "规则 \(a) 未确认，第 \(b) 次尝试"
    case 13: note = "规则 \(a) 最终失败，\(b==1 ? "电源未连接":"回读未确认")"
    case 14, 15: note = (code == 14 ? "Wi-Fi" : "蓝牙") + "扫描" + (b == 1 ? "完成，\(a) 个名称" : "失败")
    case 16: note = "网络校时" + (a == 2 ? "成功" : a == 3 ? "失败" : "停止")
    case 17: note = "电源设置 \(a) " + (b == 1 ? "回读成功" : "未确认")
    case 18: note = "端口回读成功，类型 \(a)，序号 \(b)"
    case 19: note = "电源请求异常，会话阶段 \(a)，类型 \(b)"
    case 20: note = "电源\(a==1 ? "在线":"离线")，规则 \(b) 条"
    case 21: note = "自动化回读累计成功 \(a) 次，未确认 \(b) 次"
    case 22: note = "可用内存 \(a) B，最低 \(b) B"
    case 23: note = "手机认证失败"
    case 24: note = "Wi-Fi 已关闭，累计 \(a) 次，扫描错误 \(b) 次"
    case 25: note = "搜索电源，发现 \(a) 台"
    default: throw BoardLogError.invalid
    }
    last = ms
    rows.append("[+\(ms) ms] " + note)
  }
  func write(
    in folder: URL = FileManager.default.temporaryDirectory.appendingPathComponent(
      "DJBridgeExport", isDirectory: true)
  ) throws -> BoardLogFile {
    guard complete else { throw BoardLogError.invalid }
    try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    let now = Date()
    let file = folder.appendingPathComponent(
      "DJBridge-ESP32-\(Int(now.timeIntervalSince1970))-\(token).txt")
    let header = [
      "DJBridge ESP32-C3   固件 \(firmware)", "导出时间 " + ISO8601DateFormatter().string(from: now),
      "本次启动后 \(at) ms · 最近 \(rows.count) 条记录", "",
    ]
    try Data(((header + rows).joined(separator: "\n") + "\n").utf8).write(
      to: file, options: [.atomic, .completeFileProtection])
    return BoardLogFile(url: file)
  }
}
