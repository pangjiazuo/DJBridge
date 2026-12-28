import Foundation

struct Port: Identifiable, Equatable {
  let kind: String
  let index: Int
  let enabled: Bool?
  let offered: Bool
  var id: String { "\(kind)-\(index)" }
  static let names = ["", "GRID", "AC", "USB-A", "USB-C", "SDC", "LITE", "CAR", "XT60"]
  static let titles = ["", "交流输入", "交流输出", "USB-A", "USB-C", "SDC", "SDC Lite", "车充", "XT60"]
  var type: Int { Self.names.firstIndex(of: kind) ?? 0 }
  var title: String { Self.titles[type] + " " + String(index) }
  var requiresRule: Bool { (3...6).contains(type) }
  var token: String { type == 3 ? "A" : type == 4 ? "C" : String(type) }
  func request(_ on: Bool) -> String? {
    guard offered, let enabled, on != enabled else { return nil }
    return "confirm \(token) \(index) \(on ? "on" : "off")"
  }

  var question: String { "\(enabled == true ? "关闭" : "开启") \(title)？" }
  var readOnlyText: String { enabled.map { $0 ? "开（只读）" : "关（只读）" } ?? "未知" }
  init?(_ input: String) {
    let fields = input.split(separator: " ").map(String.init)
    guard fields.count == 4, let type = Self.names.firstIndex(of: fields[0]), type > 0,
      fields[1].hasPrefix("seq="), let seq = UInt8(fields[1].dropFirst(4)),
      ["state=ON", "state=OFF", "state=UNKNOWN"].contains(fields[2]),
      ["control=YES", "control=NO"].contains(fields[3])
    else { return nil }
    kind = fields[0]
    index = Int(seq)
    enabled = fields[2] == "state=ON" ? true : fields[2] == "state=OFF" ? false : nil
    offered = fields[3] == "control=YES" && enabled != nil && (2...7).contains(type)
  }
  var command: String? {
    guard offered, let enabled else { return nil }
    return request(!enabled)
  }
  var expected: String {
    "CONFIRMED \(kind) seq=\(index) state=\(enabled == true ? "OFF" : "ON")"
  }
}

struct Lines {
  var data = Data()
  mutating func ingest(_ fragment: Data) -> [String]? {
    data.append(fragment)
    var result: [String] = []
    while let end = data.firstIndex(of: 10) {
      let line = data[..<end]
      guard line.count < 190, line.allSatisfy({ (32...126).contains($0) }),
        let value = String(data: line, encoding: .ascii)
      else { return nil }
      result.append(value)
      data.removeSubrange(...end)
    }
    return data.count < 190 ? result : nil
  }
}

struct Snapshot {
  var rows: [Port] = []
  var validated = false
  var bad = false
  mutating func append(_ str: String) {
    guard !validated, let port = Port(str), !rows.contains(where: { $0.id == port.id }) else {
      bad = true
      return
    }
    rows.append(port)
  }
  mutating func validate(_ str: String) {
    guard !validated else {
      bad = true
      return
    }
    let parts = str.split(separator: " ").map(String.init)
    let enabled = rows.filter(\.offered).count
    guard parts.count == 5, ["rule11=0", "rule11=1"].contains(parts[1]),
      ["rule21=0", "rule21=1"].contains(parts[2]),
      ["usb=\(rows.count)", "ports=\(rows.count)"].contains(parts[3]),
      parts[4] == "controllable=\(enabled)",
      !rows.contains(where: { $0.offered && $0.requiresRule }) || parts[1] == "rule11=1"
    else {
      bad = true
      return
    }
    validated = true
  }
  var complete: Bool { validated && !bad }
}

struct Meter: Identifiable {
  var id: String
  var input: Int
  var output: Int
  var updated: Date
}

func validCredential(_ value: String) -> Bool {
  value.utf8.count == 32
    && value.utf8.allSatisfy {
      (48...57).contains($0) || (65...70).contains($0) || (97...102).contains($0)
    }
}

enum StationModel: String {
  case mini = "98"
  case v2 = "97"
  case large = "94"
  case auro = "9E"
  case original = "91"
  var title: String {
    switch self {
    case .mini: return "Power 1000 Mini"
    case .v2: return "Power 1000 V2"
    case .large: return "Power 2000"
    case .auro: return "Power Auro 2000 Elite"
    case .original: return "Power 1000"
    }
  }
}
struct PowerOption: Identifiable, Equatable {
  let id: Int
  let value: Int
  let choices: [Int]
  static let accessoryTitles = ["", "车充线", "光伏适配器", "1 kW 车充", "1.8 kW 光伏车充", "PoE 线"]
  var accessory: Bool { id >= 100000 }
  var attachment: String {
    accessory
      ? Self.accessoryTitles[id / 100000] + " · " + Port.titles[id / 10000 % 10] + " "
        + String(id % 10000 / 10) : ""
  }
  var title: String {
    if accessory {
      return ["车充", "模式", "车辆向电源充电功率", "电源向车辆充电功率", "最低车辆电压", "车辆充电电压", "自动切换电压"][id % 10]
    }
    return [
      "", "充电上限", "放电下限", "备用电量", "备用电量比例", "照明", "亮度", "充电功率", "低电量提醒", "设备待机", "屏幕休眠", "交流待机",
    ][id]
  }
  init?(_ text: String) {
    let fields = text.split(separator: " ")
    let nums = fields.dropFirst().compactMap { Int($0) }
    guard fields.first == "OPT", nums.count == fields.count - 1, nums.count >= 4,
      (1...11).contains(nums[0]) || (100000...462556).contains(nums[0]),
      nums.dropFirst().allSatisfy({ (0...86400).contains($0) })
    else { return nil }
    id = nums[0]
    value = nums[1]
    if id >= 100000 {
      guard nums.count == 4, [1, 3, 4].contains(id / 100000), [5, 6].contains(id / 10000 % 10),
        id % 10 <= 6,
        nums[2] <= value, value <= nums[3], nums[3] <= 20000
      else { return nil }
      choices = Array(nums[2]...nums[3])
      return
    }
    switch id {
    case 7: choices = Array(nums.dropFirst(2))
    case 9, 11: choices = [1800, 3600, 10800, 18000, 43200, 0]
    case 10: choices = [10, 30, 60, 300, 1800, 0]
    default:
      guard nums.count == 4, nums[2] <= nums[3], nums[3] <= 100 else { return nil }
      choices = Array(nums[2]...nums[3])
    }
    guard choices.contains(value), Set(choices).count == choices.count else { return nil }
  }
  func label(_ n: Int) -> String {
    if accessory {
      switch id % 10 {
      case 0: return n == 1 ? "开" : "关"
      case 1: return n == 1 ? "自动" : n == 2 ? "车辆 → 电源" : "电源 → 车辆"
      case 2, 3: return "\(n) W"
      default: return String(format: "%.2f V", Double(n) / 100)
      }
    }
    switch id {
    case 3, 8: return n == 1 ? "开" : "关"
    case 5: return n == 1 ? "关闭" : n == 2 ? "常亮" : "SOS"
    case 7: return "\(n) W"
    case 9...11: return Self.duration(n)
    default: return "\(n)%"
    }
  }
  static func duration(_ n: Int) -> String {
    if n == 0 { return "从不" }
    if n % 3600 == 0 { return "\(n/3600) 小时" }
    if n % 60 == 0 { return "\(n/60) 分钟" }
    return "\(n) 秒"
  }
}
struct StationLight {
  let mode: PowerOption
  let brightness: PowerOption
  var isOn: Bool { mode.value != 1 }
  var levels: [Int] {
    let range = brightness.choices
    if range.count <= 3 { return range }
    return [range[0], range[range.count / 2], range[range.count - 1]]
  }
  func levelTitle(_ value: Int) -> String {
    if value == levels.first { return "低" }
    if value == levels.last { return "高" }
    return "中"
  }
  init?(_ options: [PowerOption]) {
    guard let mode = options.first(where: { $0.id == 5 }), mode.choices.contains(1),
      mode.choices.contains(2),
      (1...3).contains(mode.value), let brightness = options.first(where: { $0.id == 6 }),
      brightness.choices.count >= 2
    else { return nil }
    self.mode = mode
    self.brightness = brightness
  }
}
struct ActionTarget: Identifiable {
  let type: Int
  let index: Int
  var id: String { type == Routine.lightType ? "LIGHT-0" : Port.names[type] + "-" + String(index) }
  var title: String { type == Routine.lightType ? "照明灯" : Port.titles[type] + " " + String(index) }
}
struct Routine: Equatable, Identifiable {
  var id = UUID()
  var trigger = 1, value = 20, days = 127, type = 4, seq = 1
  var on = false, enabled = true
  var ssid = ""
  static let conditions = [
    "定时", "电量降至", "电量升至", "输入功率降至", "输入功率升至", "输出功率降至", "输出功率升至", "每次启动 ESP32", "手机蓝牙连接后",
    "手机蓝牙断开后", "附近出现 Wi-Fi", "附近出现蓝牙", "附近蓝牙消失", "附近 Wi-Fi 消失",
  ]
  static let lightType = 9
  var target: ActionTarget { ActionTarget(type: type, index: seq) }
  var portID: String { target.id }
  var action: String { (on ? "开启 " : "关闭 ") + target.title }
  var named: Bool { (10...13).contains(trigger) }
  var bluetooth: Bool { trigger == 11 || trigger == 12 }
  var draft: Bool { bluetooth && ssid.isEmpty && !enabled }
  var summary: String {
    if named { return Self.conditions[trigger] + " · " + (ssid.isEmpty ? "待设置" : ssid) }
    if trigger >= 7 { return Self.conditions[trigger] }
    if trigger == 0 {
      let daysText =
        days == 127
        ? "每天"
        : (0..<7).filter { days & (1 << $0) != 0 }.map { ["一", "二", "三", "四", "五", "六", "日"][$0] }
          .joined(separator: "、")
      return (days == 127 ? "" : "周") + daysText
        + String(format: " %02d:%02d", value / 60, value % 60)
    }
    return Self.conditions[trigger] + " \(value)" + (trigger <= 2 ? "%" : " W")
  }
  static func encode(_ list: [Routine], zone: Int = TimeZone.current.secondsFromGMT() / 900 + 48)
    -> String
  {
    var bytes = [1, zone, list.count]
    for r in list {
      bytes += [
        r.trigger + (r.enabled ? 128 : 0), r.value % 256, r.value / 256, r.days,
        r.type + (r.on ? 128 : 0), r.seq,
      ]
    }
    return bytes.map { String(format: "%02X", $0) }.joined()
  }
  var ssidHex: String { ssid.utf8.map { String(format: "%02X", $0) }.joined() }
  static func parseName(_ text: String) -> String? {
    let chars = Array(text.utf8)
    guard (2...64).contains(chars.count), chars.count % 2 == 0 else { return nil }
    var bytes = [UInt8]()
    for i in stride(from: 0, to: chars.count, by: 2) {
      guard let byte = UInt8(String(decoding: chars[i...i + 1], as: UTF8.self), radix: 16),
        byte >= 32, byte != 127
      else { return nil }
      bytes.append(byte)
    }
    return String(bytes: bytes, encoding: .utf8)
  }
  var validName: Bool {
    !named || draft || ((1...32).contains(ssid.utf8.count) && Self.parseName(ssidHex) != nil)
  }
  static func nameFields(_ list: [Routine]) -> [Int: String] {
    var names = [Int: String]()
    for (i, item) in list.enumerated() where item.named && !item.ssid.isEmpty {
      names[i] = item.ssidHex
    }
    return names
  }
  static func cache(_ list: [Routine]) -> String {
    let names = nameFields(list)
    return ([encode(list)] + list.indices.map { names[$0] ?? "" }).joined(separator: "|")
  }
  static func restore(_ value: String) -> [Routine]? {
    let fields = value.components(separatedBy: "|")
    var names = [Int: String]()
    for (i, label) in fields.dropFirst().enumerated() where !label.isEmpty { names[i] = label }
    return decode(fields[0], names: names)
  }
  static func decode(_ text: String, names: [Int: String] = [:]) -> [Routine]? {
    let chars = Array(text.utf8)
    guard (6...78).contains(chars.count), chars.count % 2 == 0 else { return nil }
    let b = stride(from: 0, to: chars.count, by: 2).compactMap {
      Int(String(decoding: chars[$0...($0 + 1)], as: UTF8.self), radix: 16)
    }
    guard b.count * 2 == chars.count, b[0] == 1, b[1] <= 104, b.count == 3 + 6 * b[2] else {
      return nil
    }
    var list: [Routine] = []
    for j in 0..<b[2] {
      let i = 3 + 6 * j
      let t = b[i] & 127
      let v = b[i + 1] + 256 * b[i + 2]
      let p = b[i + 4] & 127
      guard t <= 13, t < 7 || (v == 0 && b[i + 3] == 127),
        v <= (t == 0 ? 1439 : t <= 2 ? 100 : 20000), (1...127).contains(b[i + 3]),
        (2...7).contains(p) || (p == lightType && b[i + 5] == 0)
      else { return nil }
      let network = names[j].flatMap(Self.parseName)
      let placeholder = (t == 11 || t == 12) && b[i] < 128 && names[j] == nil
      guard placeholder || (t >= 10 ? network != nil : names[j] == nil) else { return nil }
      list.append(
        Routine(
          trigger: t, value: v, days: b[i + 3], type: p, seq: b[i + 5], on: b[i + 4] >= 128,
          enabled: b[i] >= 128, ssid: network ?? ""))
    }
    return list
  }
  static func valid(_ list: [Routine]) -> Bool {
    guard list.count <= 6, list.allSatisfy({ $0.validName }),
      decode(encode(list), names: nameFields(list)) != nil
    else { return false }
    for (i, r) in list.enumerated() where r.enabled {
      if list.prefix(i).contains(where: {
        $0.enabled && $0.trigger == r.trigger && $0.value == r.value && $0.portID == r.portID
          && ($0.days & r.days) != 0 && (!r.named || $0.ssidHex == r.ssidHex)
      }) {
        return false
      }
    }
    return true
  }
}

struct JobFault: Identifiable {
  let id: Int
  let date: Date?
  let action: Routine
  let attempts: Int
  let reason: String
  init?(_ line: String) {
    let fields = line.split(separator: " ")
    let numbers = fields.dropFirst().prefix(8).compactMap { Int($0) }
    guard fields.first == "FAULT", numbers.count == 8, fields.count == (numbers[2] >= 10 ? 10 : 9),
      (1...4_294_967_295).contains(numbers[0]), (0...4_102_444_800).contains(numbers[1]),
      (0...13).contains(numbers[2]), (0...20000).contains(numbers[3]),
      (0...255).contains(numbers[4]),
      (2...7).contains(numbers[4] & 127)
        || (numbers[4] & 127 == Routine.lightType && numbers[5] == 0),
      (0...255).contains(numbers[5]), numbers[6] == 11, (1...2).contains(numbers[7])
    else { return nil }
    let item = Routine(
      trigger: numbers[2], value: numbers[3], type: numbers[4] & 127, seq: numbers[5],
      on: numbers[4] >= 128,
      ssid: fields.count == 10 ? (Routine.parseName(String(fields[9])) ?? "") : "")
    guard Routine.valid([item]) else { return nil }
    id = numbers[0]
    date = numbers[1] == 0 ? nil : Date(timeIntervalSince1970: Double(numbers[1]))
    action = item
    attempts = numbers[6]
    reason = numbers[7] == 1 ? "未连接电源" : "动作未确认"
  }
  var description: String {
    let when =
      action.trigger == 0
      ? String(format: "%02d:%02d", action.value / 60, action.value % 60) : action.summary
    return when + " · " + action.action
  }
}

enum ChargeBand {
  case unavailable, low, medium, high
  static func level(_ raw: Double?) -> ChargeBand {
    guard let raw, (0...100).contains(raw) else { return .unavailable }
    let level = Int(raw.rounded())
    return level <= 20 ? .low : level <= 50 ? .medium : .high
  }
}
enum ClockNetwork {
  static func command(ssid: String, password: String) -> String? {
    guard (1...32).contains(ssid.utf8.count), (8...63).contains(password.utf8.count),
      !ssid.utf8.contains(0), !password.utf8.contains(0)
    else { return nil }
    return "ntpset " + Data(ssid.utf8).base64EncodedString() + " "
      + Data(password.utf8).base64EncodedString()
  }
}

enum RadioKind: String {
  case bluetooth = "B"
  case wifi = "W"
  var title: String { self == .wifi ? "Wi-Fi" : "蓝牙" }
}
struct RadioName: Identifiable {
  let name: String
  let strength: Int
  let canJoin: Bool
  var id: Data { Data(name.utf8) }
  init?(_ text: String, kind: RadioKind) {
    let a = text.split(separator: " ")
    guard a.count == 5, a[0] == "RADIO", String(a[1]) == kind.rawValue,
      let dbm = Int(a[2]), (-127...0).contains(dbm),
      a[3] == "0" || a[3] == "1", let n = Routine.parseName(String(a[4]))
    else { return nil }
    name = n
    strength = dbm
    canJoin = a[3] == "1"
  }
}
