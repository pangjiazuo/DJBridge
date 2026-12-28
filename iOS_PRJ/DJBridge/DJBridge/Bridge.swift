import CoreBluetooth
import Security
import SwiftUI

private let serviceID = CBUUID(string: "C3590211-3924-41FD-B8B1-7A421E08A001")
private let writeID = CBUUID(string: "C3590211-3924-41FD-B8B1-7A421E08A002")
private let readID = CBUUID(string: "C3590211-3924-41FD-B8B1-7A421E08A003")

private let pairID = CBUUID(string: "C3590211-3924-41FD-B8B1-7A421E08A004")

enum Vault {
  static func query(_ id: String) -> [String: Any] {
    [
      kSecClass as String: kSecClassGenericPassword,
      kSecAttrService as String: "org.djbridge.station", kSecAttrAccount as String: id,
    ]
  }
  // Migration from 1.4 reads only this application's station item attributes.
  static func soleStation() -> String? {
    var q = query("")
    q.removeValue(forKey: kSecAttrAccount as String)
    q[kSecReturnAttributes as String] = true
    q[kSecMatchLimit as String] = kSecMatchLimitAll
    var result: CFTypeRef?
    guard SecItemCopyMatching(q as CFDictionary, &result) == errSecSuccess,
      let items = result as? [[String: Any]]
    else { return nil }
    let ids = items.compactMap { $0[kSecAttrAccount as String] as? String }.filter {
      $0.range(of: "^[0-9A-Fa-f-]{36}/([A-F0-9]{2}:){5}[A-F0-9]{2}$", options: .regularExpression)
        != nil
    }
    return ids.count == 1 ? ids[0] : nil
  }
  static func get(_ id: String) -> String? {
    var q = query(id)
    q[kSecReturnData as String] = true
    var value: CFTypeRef?
    guard SecItemCopyMatching(q as CFDictionary, &value) == errSecSuccess,
      let bytes = value as? Data
    else { return nil }
    return String(data: bytes, encoding: .ascii)
  }
  static func remove(_ id: String) -> Bool {
    let result = SecItemDelete(query(id) as CFDictionary)
    return result == errSecSuccess || result == errSecItemNotFound
  }
  static func store(_ key: String, for id: String) -> Bool {
    let payload = [
      kSecValueData as String: Data(key.utf8) as Any,
      kSecAttrAccessible as String: kSecAttrAccessibleWhenUnlockedThisDeviceOnly as Any,
    ]
    let q = query(id)
    let result = SecItemUpdate(q as CFDictionary, payload as CFDictionary)
    if result == errSecItemNotFound {
      return SecItemAdd(q.merging(payload) { $1 } as CFDictionary, nil) == errSecSuccess
    }
    return result == errSecSuccess
  }
}

struct Nearby: Identifiable {
  let id: UUID
  let peripheral: CBPeripheral?
  let name: String
  let rssi: Int
  let matched: Bool
}

enum Phase: String {
  case idle = "未连接"
  case browsing = "搜索中"
  case pairing = "连接中"
  case bridge = "DJBridge 已连接"
  case scanning = "查找电源"
  case listed = "选择电源"
  case linking = "正在连接"
  case key = "等待授权"
  case auth = "正在认证"
  case loading = "读取端口"
  case online = "已连接"
  case setting = "等待回读"
}

final class Bridge: NSObject, ObservableObject, CBCentralManagerDelegate, CBPeripheralDelegate {
  @Published var phase = Phase.idle
  @Published var nearby = [Nearby]()
  @Published var name = ""
  @Published var stations = [String]()
  @Published var station = ""
  @Published var ports = [Port]()
  @Published var soc: Double?
  @Published var incoming: Int?
  @Published var outgoing: Int?
  @Published var meters = [Meter]()
  @Published var notice = ""
  @Published var lastReading: Date?
  @Published var message: String?
  @Published var result: String?
  @Published var simulated = false
  @Published var autoConnect = UserDefaults.standard.object(forKey: "dj.auto") as? Bool ?? true {
    didSet { UserDefaults.standard.set(autoConnect, forKey: "dj.auto") }
  }
  @Published var v4 = false
  @Published var v5 = false
  @Published var v6 = false
  @Published var v7 = false
  @Published var v8 = false
  @Published var boardVersion: String?
  @Published private(set) var readingBoardLog = false
  private var boardTransfer: BoardLogTransfer?
  private var boardDeadline: DispatchWorkItem?
  private var boardCompletion: ((BoardLogFile?) -> Void)?
  var light: StationLight? { StationLight(options) }
  var actionTargets: [ActionTarget] {
    var available = ports.filter { $0.offered }.map { ActionTarget(type: $0.type, index: $0.index) }
    if v8 && light != nil { available.append(ActionTarget(type: Routine.lightType, index: 0)) }
    return available
  }
  var triggers: [Int] {
    v8 ? Array(0...7) + [11, 12, 10, 13] : Array(0..<(v7 ? 11 : v6 ? 10 : 8))
  }
  private var incomingNames = [Int: String]()
  @Published var radioResults = [RadioName]()
  @Published var scanningRadio: RadioKind?
  @Published var radioError = false
  private var radioTimeout: DispatchWorkItem?
  private var pendingNames = [RadioName]()
  @Published var networkSaved = false
  @Published var networkState = ""

  @Published var alertFailures =
    UserDefaults.standard.object(forKey: "dj.alertFailures") as? Bool ?? true
  {
    didSet {
      UserDefaults.standard.set(alertFailures, forKey: "dj.alertFailures")
      if alertFailures { showUnread() } else { failureAlert = nil }
    }
  }
  @Published var autoSync = UserDefaults.standard.object(forKey: "dj.autoSync") as? Bool ?? true {
    didSet {
      UserDefaults.standard.set(autoSync, forKey: "dj.autoSync")
      if autoSync && v5 { syncTime() }
    }
  }
  @Published var refreshOnReturn =
    UserDefaults.standard.object(forKey: "dj.refreshReturn") as? Bool ?? true
  {
    didSet { UserDefaults.standard.set(refreshOnReturn, forKey: "dj.refreshReturn") }
  }
  @Published var clockSource = 0
  @Published var clockTime: Date?
  @Published var clockStatus = ""
  @Published var failures = [JobFault]()
  @Published var failureAlert: String?
  @Published var historyStatus = ""
  @Published var recovering = false
  private var receivedFailures = [Int: JobFault]()
  private var acknowledged = 0
  private var displayed = 0
  private var clockTimeout: DispatchWorkItem?
  private var historyTimeout: DispatchWorkItem?

  @Published var model = StationModel.mini
  @Published var models = [String: StationModel]()
  @Published var options = [PowerOption]()
  @Published var info = [String: String]()
  @Published var packs = [String: String]()
  @Published var batteryInfo = [String: Int]()
  @Published var accessories = [String: (value: String, seen: Date)]()
  @Published var needsSync = false
  var cachedRules: [Routine] {
    guard let last = UserDefaults.standard.string(forKey: lastKey),
      let text = UserDefaults.standard.string(forKey: "dj.rules." + last)
    else { return [] }
    return Routine.restore(text) ?? []
  }
  @Published var rules = [Routine]()
  @Published var ruleStatus = ""
  @Published var changingPlan = false
  @Published var auxiliary = false
  @Published var autoRunning = false
  @Published var settingStatus = ""
  @Published var retrying = false
  @Published var resumed = false
  private var preferred: String?
  private var automatic = false
  private var foreground = true
  private var reconnectCount = 0
  private var blocked = false
  private var loadTries = 0
  private var round = 0
  private var pendingPlan: [Routine]?
  private var planTimer: DispatchWorkItem?
  private var nextOptions = [PowerOption]()
  private var nextInfo = [String: String]()
  private var nextPacks = [String: String]()
  private var readingExtras = false
  private var lightWrite = false
  private var writingOption = false
  private var gettingPlan = false
  private var waitingAuto = false
  private var optionOK = false
  private var loadedOnce = false
  private var autoConfirmed = false
  private var autoLighting = false
  private var ruleKey: String { "dj.rules." + credentialsID }
  var canEdit: Bool {
    phase == .online && !auxiliary && !autoRunning && !changingPlan && !forgetting && !retrying
  }
  private var lastKey: String { "dj.last" }
  private var autoTarget: String? {
    guard automatic, let preferred, let device,
      preferred.hasPrefix(device.identifier.uuidString + "/")
    else { return nil }
    return String(preferred.suffix(17))
  }
  @Published private var identity: BridgeIdentity?
  var pairedName: String? { identity?.name }
  @Published private(set) var enrolling = false
  @Published private(set) var releasing = false
  @Published private(set) var supportsPairing = false
  private var candidate: BridgeIdentity?
  private var alreadyClaimed = false
  private var releaseDeadline: DispatchWorkItem?
  private var channel: Channel?
  let log = EventLog()
  private var updates = [UUID: TimeInterval]()
  private var receivedLive = false
  private var manualStop = false

  private var manager: CBCentralManager?
  private var restoredPeer: CBPeripheral?
  private var unlockObserver: NSObjectProtocol?
  private var retryAfterUnlock = false
  private var lastBoard: UUID? {
    guard let last = UserDefaults.standard.string(forKey: lastKey) else { return nil }
    return UUID(uuidString: String(last.prefix(36)))
  }
  var setupID: UUID? {
    if v5, let id = device?.identifier { return id }
    return lastBoard
  }
  private var managerOptions: [String: Any] {
    [CBCentralManagerOptionRestoreIdentifierKey: "org.djbridge.mobile.central.v1"]
  }
  private var connectionOptions: [String: Any] {
    #if os(iOS)
      return [CBConnectPeripheralOptionEnableAutoReconnect: autoConnect]
    #else
      return [:]
    #endif
  }
  func prepareRestoration() {
    #if os(iOS)
      unlockObserver = NotificationCenter.default.addObserver(
        forName: UIApplication.protectedDataDidBecomeAvailableNotification, object: nil,
        queue: .main
      ) { [weak self] _ in
        guard let self, self.retryAfterUnlock, !self.manualStop, self.autoConnect else { return }
        self.retryAfterUnlock = false
        if self.phase == .idle { self.search(restoring: true) }
      }
      if lastBoard != nil && autoConnect {
        manager = CBCentralManager(delegate: self, queue: .main, options: managerOptions)
        search(restoring: true)
      }
    #endif
  }
  func centralManager(_ central: CBCentralManager, willRestoreState dict: [String: Any]) {
    let peers = dict[CBCentralManagerRestoredStatePeripheralsKey] as? [CBPeripheral] ?? []
    for peer in peers {
      guard autoConnect, !manualStop, peer.identifier == lastBoard else {
        central.cancelPeripheralConnection(peer)
        continue
      }
      restoredPeer = peer
    }
    if central.state == .poweredOn { centralManagerDidUpdateState(central) }
  }
  private func adopt(_ p: CBPeripheral, using central: CBCentralManager, reconnecting: Bool) {
    guard autoConnect, !manualStop, !blocked, p.identifier == lastBoard, let identity else {
      return
    }
    if phase == .browsing { endSearch() }
    timeout?.cancel()
    device = p
    p.delegate = self
    preferred = UserDefaults.standard.string(forKey: lastKey)
    automatic = true
    phase = .pairing
    name = "DJBridge" + String(identity.name.suffix(5))
    notice = "等待 DJBridge…"
    if reconnecting || p.state == .connecting { return }
    // In-memory authenticated frame counters cannot be restored. Establish a
    // new link if iOS preserved an already connected peripheral.
    if p.state == .connected {
      central.cancelPeripheralConnection(p)
    } else if p.state == .disconnected {
      central.connect(p, options: connectionOptions)
    }
  }

  private var device: CBPeripheral?
  private var tx: CBCharacteristic?
  private var rx: CBCharacteristic?
  private var lines = Lines()
  private var timeout: DispatchWorkItem?
  private var snapshot = Snapshot()
  private var nextKey: String?
  private var remember = false
  @Published private(set) var supportsStore = false
  @Published private(set) var boardSaved = false
  @Published private(set) var damaged = false
  @Published private(set) var forgetting = false
  private var forgetDeadline: DispatchWorkItem?
  var profileStatus: String {
    if forgetting { return "正在删除…" }
    if boardSaved { return "已保存到 DJBridge" }
    if damaged { return "读取失败" }
    if known { return "已保存到 iPhone" }
    return "未保存"
  }
  @Published private(set) var pending: Port?
  private var confirmed = false
  private var wantsSearch = false
  private var batteryAt: Date?
  private var wattsAt: Date?
  private var watchdog: Timer?
  private var credentialsID: String { "\(device?.identifier.uuidString ?? "")/\(station)" }
  var bridgeConnected: Bool { ![.idle, .browsing, .pairing].contains(phase) }
  var stationConnected: Bool { [.loading, .online, .setting].contains(phase) }
  var known: Bool { !station.isEmpty && Vault.get(credentialsID) != nil }
  override init() {
    super.init()
    log.record(.app, "启动")
    watchdog = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
      self?.expireMeters()
    }
    #if targetEnvironment(simulator) && DEBUG
      if ProcessInfo.processInfo.arguments.contains("--preview-list")
        || ProcessInfo.processInfo.arguments.contains("--preview-logs")
      {
        simulated = true
        nearby = [
          Nearby(id: UUID(), peripheral: nil, name: "DJBridge-0001", rssi: -47, matched: true),
          Nearby(id: UUID(), peripheral: nil, name: "DJBridge-0002", rssi: -73, matched: false),
        ]
        log.record(.radio, "开始搜索")
        log.record(.board, "发现已绑定的 DJBridge，信号 (dBm)", number: -47)
        log.record(.board, "发现其他 DJBridge，信号 (dBm)", number: -73)
        log.record(.radio, "搜索结束，设备数", number: 2)
      }
      if ProcessInfo.processInfo.arguments.contains("--preview-authorization") {
        simulated = true
        log.record(.power, "已连接电源并订阅通知")
        phase = .key
        supportsStore = !ProcessInfo.processInfo.arguments.contains("--legacy")
        boardSaved = ProcessInfo.processInfo.arguments.contains("--stored")
        name = "DJBridge-0001"
        station = "02:00:00:00:00:01"
      }
      if ProcessInfo.processInfo.arguments.contains("--preview-station") {
        simulated = true
        phase = .online
        name = "DJBridge-0001"
        station = "模拟电源"
        v4 = true
        v5 = true
        v6 = true
        v7 = true
        v8 = true
        boardVersion = "1.1"
        clockTime = Date()
        clockSource = 1
        batteryInfo = ["minutes": 116, "direction": 1, "thermal": 1, "temp": 2760, "primary": 1]
        rules = [
          Routine(), Routine(trigger: 7, value: 0, seq: 2, on: true),
          Routine(trigger: 0, value: 1320, type: 3, seq: 1),
        ]
        info = ["cycles": "32", "capacity": "1008", "firmware": "01.00.0300"]
        options = [
          "OPT 1 90 50 100", "OPT 2 10 0 30", "OPT 7 500 500 1000", "OPT 5 1 1 3",
          "OPT 6 60 10 100", "OPT 8 1 1 2",
        ].compactMap(PowerOption.init)
        if ProcessInfo.processInfo.arguments.contains("--wifi-rule") {
          rules = [Routine(trigger: 10, value: 0, on: true, ssid: "Home 2.4G")]
        }
        soc =
          ProcessInfo.processInfo.arguments.contains("--low")
          ? 16 : ProcessInfo.processInfo.arguments.contains("--mid") ? 40 : 78
        meters = [Meter(id: "USB-C 1", input: 0, output: 42, updated: Date())]
        rules.append(Routine(trigger: 11, value: 0, type: 9, seq: 0, on: true, ssid: "Camp"))
        rules.append(Routine(trigger: 12, value: 0, type: 9, seq: 0, on: false, ssid: "Camp"))
        if ProcessInfo.processInfo.arguments.contains("--light-rule") {
          rules = Array(rules.suffix(2))
        }
        if ProcessInfo.processInfo.arguments.contains("--no-light") {
          options.removeAll { $0.id == 5 || $0.id == 6 }
        }
        if ProcessInfo.processInfo.arguments.contains("--lamp") {
          options.removeAll { $0.id == 5 }
          if let lit = PowerOption("OPT 5 2 1 3") { options.append(lit) }
        }
        incoming = 120
        outgoing = 42
        lastReading = Date()
        notice = ""
        ports = [
          "AC seq=1 state=OFF control=YES", "SDC seq=1 state=OFF control=NO",
          "USB-C seq=1 state=ON control=YES",
          "USB-C seq=2 state=OFF control=YES",
          "USB-A seq=1 state=OFF control=YES", "USB-A seq=2 state=ON control=YES",
        ].compactMap(Port.init)
      }
    #endif
  }
  func expireMeters() {
    if simulated { return }
    if let batteryAt, Date().timeIntervalSince(batteryAt) > 25 {
      soc = nil
      self.batteryAt = nil
      batteryInfo = [:]
    }
    if let wattsAt, Date().timeIntervalSince(wattsAt) > 25 {
      incoming = nil
      outgoing = nil
      self.wattsAt = nil
    }
    if accessories.values.contains(where: { Date().timeIntervalSince($0.seen) > 15 }) {
      accessories = accessories.filter { Date().timeIntervalSince($0.value.seen) <= 15 }
    }
    if meters.contains(where: { Date().timeIntervalSince($0.updated) > 25 }) {
      meters.removeAll { Date().timeIntervalSince($0.updated) > 25 }
    }
  }
  private func timer(_ seconds: Double, _ failure: StaticString) {
    timeout?.cancel()
    let item = DispatchWorkItem { [weak self] in self?.close(failure) }
    timeout = item
    DispatchQueue.main.asyncAfter(deadline: .now() + seconds, execute: item)
  }
  func active() {
    let wasAway = !foreground
    foreground = true
    if wasAway && v5 && !simulated {
      if autoSync { syncTime() }
      requestHistory()
    }
    if phase == .idle && !manualStop && !simulated && (nearby.isEmpty || wasAway) {
      search(restoring: true)
    } else if wasAway && refreshOnReturn && canEdit && !simulated {
      refresh()
    }
  }
  func background() {
    foreground = false
    if phase == .browsing && !automatic { endSearch() }
  }
  func endSearch() {
    guard phase == .browsing else { return }
    timeout?.cancel()
    wantsSearch = false
    if manager?.state == .poweredOn { manager?.stopScan() }
    phase = .idle
    notice = nearby.isEmpty ? "未找到 DJBridge。" : ""
    log.record(.radio, "搜索结束，设备数", number: nearby.count)
  }
  func stop() {
    manualStop = true
    restoredPeer = nil
    automatic = false
    if v4 && !v5 && bridgeConnected { send("quit") }
    log.record(.board, "手动断开")
    close()
  }
  func search(restoring: Bool = false) {
    guard phase == .idle || phase == .browsing else { return }
    manualStop = false
    if !restoring {
      reconnectCount = 0
      blocked = false
    }
    preferred = UserDefaults.standard.string(forKey: lastKey) ?? Vault.soleStation()
    automatic = restoring && autoConnect && !blocked && preferred != nil
    #if os(iOS)
      if identity == nil && !UIApplication.shared.isProtectedDataAvailable {
        retryAfterUnlock = true
        notice = "请解锁 iPhone 后重试。"
        return
      }
    #endif
    do { if identity == nil { identity = try BridgeIdentity() } } catch BridgeIdentity.Failure
      .noBoard
    {
      identity = nil
      log.record(.board, "手机尚未绑定")
    } catch {
      identity = nil
      notice = "请解锁 iPhone 后重试。"
      log.record(.board, "无法读取手机身份")
      return
    }
    if identity == nil { automatic = false }
    nearby = []
    updates.removeAll()
    phase = .browsing
    log.record(.radio, "开始搜索")
    wantsSearch = true
    notice = ""
    if let manager {
      centralManagerDidUpdateState(manager)
    } else {
      manager = CBCentralManager(delegate: self, queue: .main, options: managerOptions)
    }
  }
  func centralManagerDidUpdateState(_ central: CBCentralManager) {
    switch central.state {
    case .poweredOn:
      if let peer = restoredPeer, identity != nil {
        restoredPeer = nil
        adopt(peer, using: central, reconnecting: false)
        return
      }
      guard wantsSearch else { return }
      if automatic, let id = lastBoard, identity != nil,
        let previous = central.retrievePeripherals(withIdentifiers: [id]).first
      {
        adopt(previous, using: central, reconnecting: false)
        return
      }
      if !central.isScanning {
        central.scanForPeripherals(
          withServices: [serviceID], options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
      }
      timeout?.cancel()
      if automatic && !foreground { return }
      let done = DispatchWorkItem { [weak self] in self?.endSearch() }
      timeout = done
      DispatchQueue.main.asyncAfter(deadline: .now() + 12, execute: done)
    case .unknown, .resetting: break
    case .unauthorized: close("请在“设置”中允许蓝牙访问。")
    case .poweredOff: close("请打开蓝牙。")
    default: close("蓝牙不可用。")
    }
  }
  func centralManager(
    _ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
    advertisementData: [String: Any], rssi RSSI: NSNumber
  ) {
    guard phase == .browsing, wantsSearch else { return }
    let advertised = advertisementData[CBAdvertisementDataLocalNameKey] as? String
    let id = peripheral.identifier
    let i = nearby.firstIndex(where: { $0.id == id })
    let old = i.map { nearby[$0].name }
    let label = advertised ?? old ?? peripheral.name ?? "MiniBridge"
    let name =
      label.range(of: "^(MiniBridge|DJBridge)-[0-9A-F]{4}$", options: .regularExpression) != nil
      ? label : "MiniBridge"
    let matched =
      identity.map { name.suffix(5) == $0.name.suffix(5) && name.contains("-") } ?? false
    let now = ProcessInfo.processInfo.systemUptime
    if let i, now - (updates[id] ?? 0) < 1 && nearby[i].name == name { return }
    updates[id] = now
    let item = Nearby(
      id: id, peripheral: peripheral, name: name, rssi: RSSI.intValue, matched: matched)
    if let i {
      nearby[i] = item
    } else {
      nearby.append(item)
      log.record(
        .board, matched ? "发现已绑定的 DJBridge，信号 (dBm)" : "发现其他 DJBridge，信号 (dBm)", number: item.rssi)
    }
    if automatic, matched, preferred?.hasPrefix(id.uuidString + "/") == true {
      select(item, restoring: true)
    }
  }
  func select(_ item: Nearby, restoring: Bool = false, bind: Bool = false) {
    guard phase == .idle || phase == .browsing,
      let current = nearby.first(where: { $0.id == item.id }), current.name == item.name,
      let peripheral = current.peripheral
    else { return }
    if bind {
      guard !restoring, !current.matched, identity == nil, current.name.contains("-") else { return }
    } else if !current.matched || identity == nil { return }
    enrolling = bind
    if phase == .browsing { endSearch() }
    guard manager?.state == .poweredOn else {
      close("请打开蓝牙。")
      return
    }
    automatic = restoring
    if !restoring {
      blocked = false
      reconnectCount = 0
    }
    log.record(.board, restoring ? "恢复上次连接，信号 (dBm)" : "手动连接，信号 (dBm)", number: current.rssi)
    phase = .pairing
    name = current.name
    device = peripheral
    device?.delegate = self
    notice = ""
    timer(15, "连接超时，请靠近后重试。")
    manager?.connect(peripheral, options: connectionOptions)
  }
  func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
    guard device === peripheral else { return }
    timer(15, "连接超时，请靠近后重试。")
    log.record(.radio, "已连接，正在发现服务")
    peripheral.discoverServices([serviceID])
  }
  func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
    guard peripheral === device else { return }
    guard error == nil, let s = peripheral.services?.first(where: { $0.uuid == serviceID }) else {
      close("未找到 DJBridge 服务。")
      return
    }
    peripheral.discoverCharacteristics([writeID, readID, pairID], for: s)
  }
  func peripheral(
    _ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?
  ) {
    guard peripheral === device else { return }
    guard error == nil,
      let write = service.characteristics?.first(where: {
        $0.uuid == writeID && $0.properties.contains(.write)
      }),
      let read = service.characteristics?.first(where: {
        $0.uuid == readID && $0.properties.contains([.read, .notify])
      })
    else {
      close("DJBridge 接口不兼容。")
      return
    }
    log.record(
      .radio, "已发现读写特征，最大写入字节数", number: peripheral.maximumWriteValueLength(for: .withResponse))
    tx = write
    rx = read
    let pair = service.characteristics?.first { $0.uuid == pairID && $0.properties.contains(.read) }
    supportsPairing = pair != nil
    if enrolling {
      guard let pair else {
        close("请先将 ESP32-C3 固件升级到 1.1 或更高版本。")
        return
      }
      peripheral.readValue(for: pair)
    } else {
      peripheral.readValue(for: read)
    }
  }
  func peripheral(
    _ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?
  ) {
    guard peripheral === device else { return }
    if characteristic.uuid == pairID {
      guard enrolling, phase == .pairing, candidate == nil, let rx, error == nil,
        let data = characteristic.value, let offer = try? PairOffer(data)
      else { close("未能读取绑定信息。"); return }
      if offer.expired {
        close("绑定时间已过，请重新给小板通电，2 分钟内完成绑定。")
        return
      }
      alreadyClaimed = offer.claimed
      do {
        candidate = try BridgeIdentity(name: name, peer: offer.key)
        peripheral.readValue(for: rx)
      } catch { close("无法建立手机身份，请解锁后重试。") }
      return
    }
    guard characteristic.uuid == readID else { return }
    guard error == nil, let value = characteristic.value else {
      close("读取失败，请重新连接。")
      return
    }
    if phase == .pairing && channel == nil {
      guard let identity = enrolling ? candidate : self.identity, value.count == 20, value.prefix(4) == Data("MB/2".utf8) else {
        close("DJBridge 版本不匹配。")
        return
      }
      do {
        channel = try identity.channel(Data(value.suffix(16)))
      } catch {
        close("DJBridge 验证失败。")
        return
      }
      peripheral.setNotifyValue(true, for: characteristic)
      return
    }
    guard let record = try? channel?.decode(value), let messages = lines.ingest(record) else {
      close("DJBridge 验证失败。")
      return
    }
    for line in messages where device != nil {
      if enrolling {
        guard line == "PAIRED", let candidate, candidate.persist() else {
          close("未能保存绑定，请解锁并重新绑定。")
          return
        }
        identity = candidate
        self.candidate = nil
        enrolling = false
        message = "已绑定 " + name
        log.record(.board, "蓝牙绑定成功")
      } else if releasing {
        if line == "PHONE RELEASED" {
          close()
          clearLocalBinding()
          return
        }
      } else { handle(line) }
    }
  }
  func peripheral(
    _ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic,
    error: Error?
  ) {
    guard peripheral === device, characteristic.uuid == readID else { return }
    guard error == nil, characteristic.isNotifying else {
      close("无法订阅 DJBridge 通知。")
      return
    }
    if phase == .pairing && channel != nil {
      log.record(.radio, "已订阅通知")
      if enrolling {
        guard let candidate, let tx, var active = channel,
          let frame = try? PairOffer.request(publicKey: candidate.publicKey, channel: &active),
          frame.count <= peripheral.maximumWriteValueLength(for: .withResponse)
        else { close("蓝牙传输长度不足，请重新连接。"); return }
        channel = active
        peripheral.writeValue(frame, for: tx, type: .withResponse)
      } else {
        send("hello")
      }
      timer(8, "DJBridge 未响应。")
    }
  }
  func peripheral(
    _ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?
  ) {
    if peripheral === device && error != nil { close("蓝牙发送失败，请重新连接。") }
  }
  #if os(iOS)
    func centralManager(
      _ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral,
      timestamp: CFAbsoluteTime, isReconnecting: Bool, error: Error?
    ) {
      lost(central, peripheral, reconnecting: isReconnecting, error: error)
    }
  #endif
  func centralManager(
    _ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?
  ) {
    lost(central, peripheral, reconnecting: false, error: error)
  }
  private func lost(
    _ central: CBCentralManager, _ p: CBPeripheral, reconnecting: Bool, error: Error?
  ) {
    guard device === p else { return }
    if let error { log.record(.radio, "断开错误码", number: (error as NSError).code) }
    if releasing {
      close("未收到解绑确认，请重新连接后核对。")
      return
    }
    if enrolling {
      close(alreadyClaimed ? "小板已绑定其他手机，请用原手机解除绑定。" : "绑定失败，请把手机靠近小板后重试。")
      return
    }
    if autoConnect && !manualStop && !blocked && !forgetting && identity != nil
      && p.identifier == lastBoard && central.state == .poweredOn
    {
      log.record(.board, "等待系统重连 DJBridge")
      device = nil
      close()
      adopt(p, using: central, reconnecting: reconnecting)
    } else {
      close(bridgeConnected ? "DJBridge 已断开。" : "连接失败，请检查绑定。")
    }
  }
  func centralManager(
    _ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?
  ) {
    if device === peripheral {
      if let error { log.record(.radio, "连接错误码", number: (error as NSError).code) }
      close("连接失败，请重试。")
    }
  }
  func releaseBoard() {
    guard bridgeConnected, !simulated, supportsPairing, !releasing else { return }
    manualStop = true
    releasing = true
    let deadline = DispatchWorkItem { [weak self] in
      if self?.releasing == true { self?.close("解绑未确认，请重连后核对。") }
    }
    releaseDeadline = deadline
    DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: deadline)
    send("release-phone")
  }
  func clearLocalBinding() {
    guard phase == .idle, !simulated else { return }
    guard Vault.remove(BridgeIdentity.boardAccount) else {
      message = "清除失败，请解锁后重试。"
      return
    }
    if let last = UserDefaults.standard.string(forKey: lastKey) {
      UserDefaults.standard.removeObject(forKey: "dj.rules." + last)
      UserDefaults.standard.removeObject(forKey: "local.dj.rules." + last)
      _ = Vault.remove(last)
    }
    UserDefaults.standard.removeObject(forKey: lastKey)
    UserDefaults.standard.removeObject(forKey: "dj.model")
    identity = nil
    restoredPeer = nil
    nearby = []
    notice = "已移除手机绑定记录。"
  }
  private func send(_ command: String) {
    if releasing && command != "release-phone" { return }
    guard let data = try? channel?.encode(Data(command.utf8)), let device, let tx,
      device.state == .connected,
      data.count <= device.maximumWriteValueLength(for: .withResponse)
    else {
      close("蓝牙传输失败。")
      return
    }
    device.writeValue(data, for: tx, type: .withResponse)
  }
  func close(_ reason: StaticString = "") {
    let recover =
      !manualStop && !blocked && autoConnect && foreground && !simulated && device != nil
      && (automatic || stationConnected) && phase != .setting && !auxiliary && !forgetting
      && !changingPlan && !reason.description.isEmpty && reconnectCount < 2
    if !reason.description.isEmpty { log.record(.board, reason) }
    round += 1
    let token = round
    automatic = false
    v4 = false
    v5 = false
    v6 = false
    v7 = false
    v8 = false
    boardVersion = nil
    finishBoardLog(nil)
    incomingNames = [:]
    clearScan()
    networkSaved = false
    networkState = ""
    recovering = false
    needsSync = false
    clockTimeout?.cancel()
    historyTimeout?.cancel()
    clockSource = 0
    clockStatus = ""
    historyStatus = ""
    clockTime = nil
    receivedFailures = [:]
    failures = []
    failureAlert = nil
    acknowledged = 0
    displayed = 0
    resumed = false
    models = [:]
    model = .mini
    options = []
    info = [:]
    packs = [:]
    batteryInfo = [:]
    rules = []
    ruleStatus = ""
    changingPlan = false
    planTimer?.cancel()
    pendingPlan = nil
    auxiliary = false
    autoRunning = false
    waitingAuto = false
    retrying = false
    readingExtras = false
    writingOption = false
    gettingPlan = false
    loadedOnce = false
    settingStatus = ""
    loadTries = 0
    if recover {
      reconnectCount += 1
      DispatchQueue.main.asyncAfter(deadline: .now() + Double(reconnectCount) * 2) { [weak self] in
        guard let self, self.round == token, self.phase == .idle, !self.manualStop, self.foreground,
          self.autoConnect
        else { return }
        self.search(restoring: true)
      }
    }
    timeout?.cancel()
    wantsSearch = false
    if manager?.state == .poweredOn { manager?.stopScan() }
    let old = device
    device = nil
    old?.delegate = nil
    if let old, manager?.state == .poweredOn { manager?.cancelPeripheralConnection(old) }
    enrolling = false
    releasing = false
    releaseDeadline?.cancel()
    releaseDeadline = nil
    candidate = nil
    alreadyClaimed = false
    supportsPairing = false
    tx = nil
    rx = nil
    channel = nil
    updates.removeAll()
    forgetDeadline?.cancel()
    forgetting = false
    supportsStore = false
    boardSaved = false
    damaged = false
    lines = Lines()
    nextKey = nil
    remember = false
    name = ""
    stations = []
    station = ""
    nearby = []
    ports = []
    meters = []
    accessories = [:]
    needsSync = false
    soc = nil
    incoming = nil
    outgoing = nil
    lastReading = nil
    snapshot = Snapshot()
    notice = reason.description
    receivedLive = false
    if pending != nil {
      log.record(.usb, "操作中断，状态未知")
      notice = "端口状态未知，请重新查询。"
      message = notice
    }
    pending = nil
    confirmed = false
    phase = .idle
    simulated = false
    result = nil
  }
  func scan() {
    guard phase == .listed || phase == .bridge else { return }
    stations = []
    log.record(.power, "开始搜索电源")
    phase = .scanning
    notice = ""
    timer(20, "电源扫描超时。")
    send("scan")
  }
  func link(_ address: String, restoring: Bool = false) {
    guard phase == .listed && stations.contains(address) else { return }
    automatic = restoring
    model = models[address] ?? .mini
    guard model != .original else {
      message = "此型号的传输方式尚未支持。"
      return
    }
    log.record(.power, restoring ? "恢复上次电源" : "手动连接电源")
    station = address
    phase = .linking
    notice = ""
    timer(35, "连接超时，请断开 DJI Home。")
    send("link " + address)
  }
  func authorize(_ key: String?, save: Bool) {
    guard phase == .key, !forgetting else { return }
    guard let key = key ?? Vault.get(credentialsID), validCredential(key) else {
      message = "请输入 32 位设备凭据。"
      return
    }
    nextKey = (save && !supportsStore) ? key : nil
    remember = save
    log.record(.access, "开始验证电源")
    phase = .auth
    notice = ""
    timer(15, "电源认证超时。")
    let op = (supportsStore && save) ? "authsave" : "auth"
    send("\(op) \(Int64(Date().timeIntervalSince1970*1000)) \(key)")
  }
  func useSaved() {
    guard phase == .key, !forgetting, supportsStore, boardSaved else { return }
    nextKey = nil
    remember = false
    log.record(.access, "使用 DJBridge 授权")
    phase = .auth
    timer(15, "电源认证超时。")
    send("use \(Int64(Date().timeIntervalSince1970*1000))")
  }
  func forget() {
    guard !forgetting, phase == .key || phase == .online else { return }
    if supportsStore && (boardSaved || damaged) {
      forgetting = true
      let item = DispatchWorkItem { [weak self] in
        guard let self, self.forgetting else { return }
        self.close("删除结果未知，请重连确认。")
      }
      forgetDeadline = item
      DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: item)
      send("forget")
    } else {
      finishRemoval()
    }
  }
  private func finishRemoval() {
    UserDefaults.standard.removeObject(forKey: ruleKey)
    if UserDefaults.standard.string(forKey: lastKey) == credentialsID {
      UserDefaults.standard.removeObject(forKey: lastKey)
    }
    let cleared = Vault.remove(credentialsID)
    message = cleared ? "授权已删除。" : "请解锁后删除本机凭据。"
    close()
  }
  func refresh(afterWrite: Bool = false) {
    if !afterWrite { result = nil }
    guard canEdit && !simulated else { return }
    loadTries = 0
    log.record(.usb, "查询端口")
    phase = .loading
    snapshot = Snapshot()
    notice = ""
    timer(15, "查询超时，请重新连接。")
    send("ports")
  }
  func setPort(_ port: Port) {
    guard !simulated, canEdit, ports.contains(port), let request = port.command else {
      return
    }
    log.port(port, action: port.enabled == true ? "请求关闭" : "请求开启")
    phase = .setting
    pending = port
    confirmed = false
    snapshot = Snapshot()
    result = nil
    notice = ""
    timer(90, "回读超时，结果未知。")
    send(request)
  }
  private func meter(_ line: String) {
    guard stationConnected else { return }
    if !receivedLive {
      log.record(.power, "收到实时数据")
      receivedLive = true
    }
    let parts = line.split(separator: " ").map(String.init)
    func val(_ key: String) -> String? {
      parts.first { $0.hasPrefix(key + "=") }.map {
        String($0.dropFirst(key.count + 1).prefix(while: { $0.isNumber || $0 == "." }))
      }
    }
    if let number = val("soc").flatMap(Double.init), (0...100).contains(number) {
      soc = number
      batteryAt = Date()
      batteryInfo = [:]
      for token in parts.dropFirst() {
        let a = token.split(separator: "=")
        if a.count == 2, let n = Int(a[1]) { batteryInfo[String(a[0])] = n }
      }
      lastReading = Date()
    }
    guard let i = val("input").flatMap(Int.init), let o = val("output").flatMap(Int.init) else {
      return
    }
    if let index = val("meter_seq"), parts.count > 1 {
      let label = Port.names.firstIndex(of: parts[1]).map { Port.titles[$0] } ?? parts[1]
      let id = "\(label) \(index)"
      meters.removeAll { $0.id == id }
      meters.append(Meter(id: id, input: i, output: o, updated: Date()))
    } else {
      incoming = i
      outgoing = o
      wattsAt = Date()
    }
    lastReading = Date()
  }
  private func handle(_ line: String) {
    if forgetting && (line == "FORGOTTEN" || line == "FORGET FAILED") {
      forgetDeadline?.cancel()
      forgetting = false
      if line == "FORGOTTEN" {
        boardSaved = false
        damaged = false
        log.record(.access, "已从 DJBridge 删除授权")
        finishRemoval()
      } else {
        message = "DJBridge 删除失败。"
      }
      return
    }
    if line.hasPrefix("DLOG ") {
      if let transfer = boardTransfer {
        do {
          try transfer.receive(line)
          if transfer.complete {
            let file = try transfer.write()
            log.record(.board, "ESP32 日志条数", number: transfer.count)
            finishBoardLog(file)
          }
        } catch { finishBoardLog(nil) }
      }
      return
    }
    if handleEngine(line) { return }
    if v4 && handleExtended(line) { return }
    if line.hasPrefix("LIVE ") {
      meter(line)
      return
    }
    if line.hasPrefix("ERROR") || line.hasPrefix("STOP") || line == "DISCONNECTED"
      || line == "RESET_REQUIRED"
    {
      if line.contains("rejected") {
        blocked = true
        automatic = false
      }
      let why: StaticString =
        line.contains("rejected")
        ? "授权失败，请核对凭据。"
        : line.contains("MTU") ? "蓝牙传输长度不足。" : "连接中断，请断开 DJI Home 后重试。"
      close(why)
      return
    }
    switch phase {
    case .pairing where line.hasPrefix("ATTACHED "):
      let a = line.split(separator: " ").map(String.init)
      guard a.count == 3, let type = StationModel(rawValue: a[2]), type != .original,
        a[1].range(of: "^([A-F0-9]{2}:){5}[A-F0-9]{2}$", options: .regularExpression) != nil
      else {
        close("DJBridge 响应无效。")
        return
      }
      v4 = true
      model = type
      supportsStore = true
      boardSaved = true
      resumed = true
      station = a[1]
      phase = .auth
      timer(25, "恢复会话超时。")
      send("resume")
    case .pairing where line == "HELLO" || line == "HELLO 4":
      v4 = line == "HELLO 4"
      timeout?.cancel()
      phase = .bridge
      log.record(.board, "加密认证成功")
      scan()
    case .scanning:
      if line.hasPrefix("FOUND ") {
        let fields = line.split(separator: " ").map(String.init)
        guard fields.count == (v4 ? 3 : 2), let type = StationModel(rawValue: v4 ? fields[2] : "98")
        else { return }
        let mac = fields[1]
        if mac.range(of: "^([A-F0-9]{2}:){5}[A-F0-9]{2}$", options: .regularExpression) != nil
          && !stations.contains(mac)
        {
          models[mac] = type
          stations.append(mac)
        }
      } else if line == "SCAN_DONE" {
        timeout?.cancel()
        log.record(.power, "电源搜索完成，设备数", number: stations.count)
        phase = .listed
        if let addr = autoTarget, stations.contains(addr), models[addr] != .original,
          (UserDefaults.standard.string(forKey: "dj.model") ?? "98") == models[addr]?.rawValue
        {
          link(addr, restoring: true)
          return
        }
        automatic = false
        notice = stations.isEmpty ? "未找到电源，请断开 DJI Home 后重试。" : ""
      }
    case .linking
    where ["SUBSCRIBED", "SUBSCRIBED STORED", "SUBSCRIBED EMPTY", "SUBSCRIBED DAMAGED"].contains(
      line):
      supportsStore = line != "SUBSCRIBED"
      boardSaved = line == "SUBSCRIBED STORED"
      damaged = line == "SUBSCRIBED DAMAGED"
      if boardSaved { log.record(.access, "DJBridge 已有授权") }
      if damaged { log.record(.access, "DJBridge 授权读取失败") }
      if !supportsStore { log.record(.access, "旧版固件，仅支持本机保存") }
      timeout?.cancel()
      log.record(.power, "已连接电源并订阅通知")
      phase = .key
      notice = ""
      if autoTarget == station && !damaged {
        if boardSaved { useSaved() } else if known { authorize(nil, save: true) }
      }
    case .auth where line == "PROFILE UNAVAILABLE":
      timeout?.cancel()
      boardSaved = false
      damaged = true
      phase = .key
      message = "无法读取已有授权，请重新授权。"
    case .auth where supportsStore && remember && line == "SAVED OK":
      boardSaved = true
      damaged = false
      remember = false
      log.record(.access, "DJBridge 已保存并回读授权")
      if !Vault.remove(credentialsID) { message = "已存入 DJBridge，未能清除本机旧凭据。" }
    case .auth where supportsStore && remember && line == "SAVE FAILED":
      remember = false
      message = "本次授权成功，但未能保存到 DJBridge。"
      log.record(.access, "DJBridge 保存失败")
    case .auth where (!resumed && line == "AUTH OK") || (resumed && line == "RESUMED"):
      if device != nil {
        UserDefaults.standard.set(credentialsID, forKey: lastKey)
        UserDefaults.standard.set(model.rawValue, forKey: "dj.model")
      }
      reconnectCount = 0
      blocked = false
      automatic = false
      loadTries = 0
      rules = Routine.restore(UserDefaults.standard.string(forKey: ruleKey) ?? "") ?? []
      if boardVersion != nil {
        log.record(.board, "已连接 DJBridge 固件")
      } else if v8 {
        log.record(.board, "已连接 v8 固件")
      } else if v7 {
        log.record(.board, "已连接 v7 固件")
      } else if v6 {
        log.record(.board, "已连接 v6 固件")
      } else if v5 {
        log.record(.board, "已连接 v5 固件")
      }
      if supportsStore && remember { message = "DJBridge 未确认保存，请重新连接后查看。" }
      log.record(.access, "电源授权成功")
      if remember, let nextKey, !Vault.store(nextKey, for: credentialsID) {
        message = "授权成功，未能保存凭据。"
      }
      nextKey = nil
      remember = false
      phase = .loading
      snapshot = Snapshot()
      notice = ""
      timer(16, "端口查询超时。")
    case .loading, .setting:
      if Port.names.dropFirst().contains(where: { line.hasPrefix($0 + " seq=") }) {
        snapshot.append(line)
      } else if line.hasPrefix("CAPS ") {
        snapshot.validate(line)
      } else if line.hasPrefix("UNKNOWN ") {
        if line.contains("rules absent") {
          log.record(.usb, "等待电源上报端口能力")
        } else if line.contains("port table") {
          log.record(.usb, "端口表无效")
        } else if line.contains("invalid rules") {
          log.record(.usb, "端口能力无效")
        } else {
          log.record(.usb, "端口回复无效")
        }
      } else if line.hasPrefix("ACK OK") {
        log.record(.usb, "已应答，等待回读")
      } else if let pending, line == pending.expected {
        log.port(pending, action: pending.enabled == true ? "回读已关闭" : "回读已开启")
        confirmed = true
      } else if line.hasPrefix("ALREADY ") {
        log.record(.usb, "端口状态未变")
        result = "状态未变。"
      } else if line.hasPrefix("BLOCKED ") {
        log.record(.usb, "端口能力变更，未执行")
        result = "端口已变更，未执行。"
      } else if line.hasPrefix("UNCONFIRMED ") {
        result = "状态未确认，请刷新。"
      } else if line == "READY" {
        timeout?.cancel()
        let changing = phase == .setting
        phase = .online
        if changing {
          if confirmed {
            result = nil
          } else if result == nil {
            result = "状态未确认，请刷新。"
          }
          if !confirmed && result == "状态未确认，请刷新。" { log.record(.usb, "状态未确认") }
          pending = nil
          confirmed = false
          refresh(afterWrite: true)
        } else {
          if !snapshot.complete || snapshot.rows.isEmpty, loadTries < 3, device != nil {
            loadTries += 1
            retrying = true
            phase = .loading
            log.record(.usb, "自动补读端口", number: loadTries)
            let token = round
            DispatchQueue.main.asyncAfter(deadline: .now() + [0.5, 1.2, 2.5][loadTries - 1]) {
              [weak self] in
              guard let self, self.round == token, self.phase == .loading, self.retrying else {
                return
              }
              self.retrying = false
              self.snapshot = Snapshot()
              self.timer(16, "端口查询超时。")
              self.send("ports")
            }
            return
          }
          loadTries = 0
          ports = snapshot.complete ? snapshot.rows : []
          if snapshot.complete {
            log.record(.usb, "端口数", number: ports.count)
            log.record(.usb, "可控端口数", number: ports.filter(\.offered).count)
          } else {
            log.record(.usb, "端口表或规则不完整")
          }
          notice =
            !snapshot.complete ? "端口信息不完整。" : ports.isEmpty ? "未检测到可用端口。" : ""
          if v4 && !autoRunning && !forgetting && device != nil {
            if !loadedOnce {
              loadedOnce = true
              loadPlan()
            } else if result == nil {
              readOptions()
            }
          }
        }
      }
    default: break
    }
  }
}

extension Bridge {
  private func planTimeout() {
    let job = DispatchWorkItem { [weak self] in
      guard let self, self.changingPlan else { return }
      self.changingPlan = false
      self.pendingPlan = nil
      self.gettingPlan = false
      self.ruleStatus = "保存状态未知，请重新连接确认。"
    }
    planTimer?.cancel()
    planTimer = job
    DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: job)
  }
  private func loadPlan() {
    incomingNames = [:]
    changingPlan = true
    gettingPlan = true
    planTimeout()
    send("plan")
  }
  func replaceRules(_ list: [Routine]) {
    guard canEdit || simulated else { return }
    guard Routine.valid(list) else {
      ruleStatus = "规则重复或冲突。"
      return
    }
    guard
      list.allSatisfy({ r in
        triggers.contains(r.trigger)
          && (!r.enabled || actionTargets.contains(where: { $0.id == r.portID }))
      })
    else {
      ruleStatus = "当前设备不支持此条件或动作。"
      return
    }
    if simulated {
      rules = list
      return
    }
    guard v5 else {
      ruleStatus = "请更新 DJBridge 固件"
      return
    }
    changingPlan = true
    pendingPlan = list
    gettingPlan = false
    ruleStatus = "正在保存…"
    planTimeout()
    incomingNames = [:]
    for (index, hex) in Routine.nameFields(list).sorted(by: { $0.key < $1.key }) {
      send("wn \(index) \(hex)")
      if !changingPlan { return }
    }
    send("plan " + Routine.encode(list))
  }
  func readOptions() {
    guard v4, canEdit, !simulated else { return }
    nextOptions = []
    nextInfo = [:]
    nextPacks = [:]
    auxiliary = true
    readingExtras = true
    writingOption = false
    optionOK = false
    timer(10, "读取设置超时。")
    send("details")
  }
  func apply(_ option: PowerOption, _ value: Int) {
    guard canEdit, v4, !simulated, options.contains(option), option.choices.contains(value),
      value != option.value || (option.id == 6 && light?.mode.value != 2)
    else { return }
    lightWrite = option.id == 5 || option.id == 6
    writingOption = true
    auxiliary = true
    readingExtras = false
    optionOK = false
    settingStatus = "正在确认…"
    timer(46, "设置结果未知，请重新连接。")
    log.record(.power, "请求修改设置", number: option.id)
    send("cfg \(option.id) \(value)")
  }
  private func handleExtended(_ line: String) -> Bool {
    if line.hasPrefix("ATT ") || line.hasPrefix("INLET ") {
      let n = line.split(separator: " ").dropFirst().compactMap { Int($0) }
      guard n.count >= 3, (1...8).contains(n[0]) else { return true }
      let port = Port.titles[n[0]] + " " + String(n[1])
      if line.hasPrefix("ATT "), n.count == 3, (1...5).contains(n[2]) {
        accessories[port] = (PowerOption.accessoryTitles[n[2]], Date())
      } else if n.count == 8, (1...3).contains(n[3]) {
        let label = port + " · " + ["", "光伏", "车充", "电网"][n[3]] + String(n[2])
        let input =
          "输入 " + String(n[4]) + " W"
          + (n[6] > 0 ? String(format: " %.2f V", Double(n[6]) / 100) : "")
        let output =
          "输出 " + String(n[5]) + " W"
          + (n[7] > 0 ? String(format: " %.2f V", Double(n[7]) / 100) : "")
        accessories[label] = (
          [n[4] > 0 || n[5] == 0 ? input : "", n[5] > 0 ? output : ""].filter { !$0.isEmpty }
            .joined(separator: "\n"), Date()
        )
      }
      return true
    }
    if line.hasPrefix("WNAME ") {
      let f = line.split(separator: " ")
      if changingPlan, f.count == 3, let i = Int(f[1]), (0..<6).contains(i) {
        incomingNames[i] = String(f[2])
      }
      return true
    }
    if line.hasPrefix("PLAN ") {
      defer { incomingNames = [:] }
      guard changingPlan else { return true }
      planTimer?.cancel()
      changingPlan = false
      let read = gettingPlan
      gettingPlan = false
      let body = String(line.dropFirst(5))
      let expected = pendingPlan
      pendingPlan = nil
      if let list = Routine.decode(body, names: incomingNames),
        expected == nil
          || (Routine.encode(expected ?? []) == body
            && Routine.nameFields(expected ?? []) == incomingNames)
      {
        if read && list.isEmpty && !rules.isEmpty
          && UserDefaults.standard.bool(forKey: "local." + ruleKey)
        {
          needsSync = true
          ruleStatus = "旧规则尚未在 DJBridge 运行。"
        } else {
          needsSync = false
          rules = list
          UserDefaults.standard.set(Routine.cache(list), forKey: ruleKey)
          UserDefaults.standard.removeObject(forKey: "local." + ruleKey)
          ruleStatus = read ? "" : "已保存到 DJBridge。"
          log.record(.automation, read ? "已读取板上规则" : "DJBridge 已回读规则", number: list.count)
          if read && !list.isEmpty && Routine.encode(list) != body {
            needsSync = true
            ruleStatus = "时区有变，请重新保存规则。"
          }
        }
      } else {
        ruleStatus = body == "NOAUTH" ? "请先将电源授权保存到 DJBridge。" : "DJBridge 未确认保存。"
      }
      if read { readOptions() }
      return true
    }
    if line == "BUSY" {
      if changingPlan {
        changingPlan = false
        pendingPlan = nil
        gettingPlan = false
        ruleStatus = "DJBridge 忙，请重试。"
      }
      if !autoRunning && (auxiliary || phase == .setting || phase == .loading) {
        timeout?.cancel()
        auxiliary = false
        readingExtras = false
        writingOption = false
        phase = .online
        pending = nil
        settingStatus = "设备忙，请重试。"
      }
      return true
    }
    if line.hasPrefix("AUTO START ") {
      autoRunning = true
      waitingAuto = false
      autoConfirmed = false
      autoLighting = false
      log.record(
        .automation, "DJBridge 执行规则", number: Int(line.split(separator: " ").last ?? "0") ?? 0)
      timer(100, "自动化结果未知，请重新连接。")
      return true
    }
    if line == "AUTO DONE" {
      if autoRunning {
        autoRunning = false
        waitingAuto = false
        timeout?.cancel()
        phase = .online
        pending = nil
        retrying = false
        auxiliary = false
        writingOption = false
        readingExtras = false
        result = autoConfirmed ? "自动化已确认。" : nil
        log.record(.automation, autoConfirmed ? "状态已回读" : "状态未确认")
        if !snapshot.complete { refresh(afterWrite: true) } else if autoLighting { readOptions() }
      }
      return true
    }
    if autoRunning && !line.hasPrefix("LIVE ") && !line.hasPrefix("ERROR")
      && !line.hasPrefix("STOP") && line != "DISCONNECTED"
    {
      if line.hasPrefix("CONFIG ") { autoLighting = true }
      if line.hasPrefix("CONFIRMED ") || line.hasPrefix("ALREADY ") || line == "CONFIG OK" {
        autoConfirmed = true
      }
      if line == "READY" && !waitingAuto {
        waitingAuto = true
        snapshot = Snapshot()
        return true
      }
      if waitingAuto {
        if line.hasPrefix("CAPS ") {
          snapshot.validate(line)
        } else if line == "READY" {
          ports = snapshot.complete ? snapshot.rows : []
        } else if line.contains(" seq=") {
          snapshot.append(line)
        }
      }
      return true
    }
    if line.hasPrefix("CONFIG ") {
      optionOK = line == "CONFIG OK" || line == "CONFIG LIST"
      if !optionOK { settingStatus = line == "CONFIG BLOCKED" ? "设备状态已变，未执行。" : "未确认设置，请刷新。" }
      return true
    }
    if readingExtras
      && (line.hasPrefix("OPT ") || line.hasPrefix("INFO ") || line.hasPrefix("PACK "))
    {
      if let value = PowerOption(line) {
        nextOptions.removeAll { $0.id == value.id }
        nextOptions.append(value)
      } else if line.hasPrefix("INFO ") {
        for token in line.split(separator: " ").dropFirst() {
          let parts = token.split(separator: "=")
          if parts.count == 2 && parts[1] != "-" { nextInfo[String(parts[0])] = String(parts[1]) }
        }
      } else if line.hasPrefix("PACK ") {
        let a = line.split(separator: " ").map(String.init)
        if a.count == 7, let pct = Double(a[2]), let c = Double(a[5]) {
          var text = String(format: "%.1f%%", pct / 100) + " · " + a[3] + " Wh · " + a[4] + " 次"
          if c != 32767 { text += String(format: " · %.1f°C", c / 100) }
          if a[6] != "-" { text += " · " + a[6] }
          nextPacks[a[1]] = text
        }
      }
      return true
    }
    if auxiliary && line == "READY" {
      timeout?.cancel()
      auxiliary = false
      if writingOption {
        writingOption = false
        if optionOK { settingStatus = "已回读确认。" } else if lightWrite { message = "未确认灯光状态，请刷新。" }
        lightWrite = false
        log.record(.power, optionOK ? "设置回读一致" : "设置未确认")
        readOptions()
      } else if readingExtras {
        options = optionOK ? nextOptions.sorted { $0.id < $1.id } : []
        if let light, let lo = light.levels.first, let hi = light.levels.last {
          log.record(.power, "照明灯亮度下限", number: lo)
          log.record(.power, "照明灯亮度上限", number: hi)
        }
        info = optionOK ? nextInfo : [:]
        packs = optionOK ? nextPacks : [:]
        readingExtras = false
      }
      return true
    }
    return false
  }
}

extension Bridge {
  #if DEBUG && !targetEnvironment(simulator)
    // Explicit on-device regression check. Do not join networks or save names.
    func checkRadioTransport() async {
      for _ in 0..<120 {
        if v8 && canEdit && loadedOnce && !ports.isEmpty { break }
        try? await Task.sleep(for: .milliseconds(250))
        if Task.isCancelled { return }
      }
      for kind in [RadioKind.bluetooth, .wifi] {
        guard v8 && stationConnected && scanningRadio == nil else { return }
        scanNames(kind)
        while scanningRadio != nil && !Task.isCancelled {
          try? await Task.sleep(for: .milliseconds(250))
        }
        if Task.isCancelled || !stationConnected || radioError { return }
        if kind == .wifi {
          log.record(.radio, "收到 Wi-Fi 名称数", number: radioResults.count)
        } else {
          log.record(.radio, "收到蓝牙名称数", number: radioResults.count)
        }
        clearScan()
      }
    }
  #endif
  func clearScan() {
    radioTimeout?.cancel()
    scanningRadio = nil
    radioResults = []
    pendingNames = []
    radioError = false
  }
  func scanNames(_ kind: RadioKind) {
    guard v8, scanningRadio == nil else { return }
    clearScan()
    scanningRadio = kind
    #if targetEnvironment(simulator) && DEBUG
      if simulated {
        let samples =
          kind == .bluetooth ? ["Camp", "Trail Tag"] : ["Home 2.4G", "Studio", "Guest"]
        for (i, name) in samples.enumerated() {
          let hex = Routine(ssid: name).ssidHex
          _ = radioLine("RADIO \(kind.rawValue) \(-41-i*16) 1 " + hex)
        }
        _ = radioLine("RADIO \(kind.rawValue) DONE")
        return
      }
    #endif
    let job = DispatchWorkItem { [weak self] in
      self?.clearScan()
      self?.radioError = true
    }
    radioTimeout = job
    DispatchQueue.main.asyncAfter(deadline: .now() + 28, execute: job)
    send("radio " + kind.rawValue)
  }
  private func radioLine(_ line: String) -> Bool {
    guard line.hasPrefix("RADIO ") else { return false }
    guard let kind = scanningRadio else { return true }
    let prefix = "RADIO " + kind.rawValue + " "
    if line == prefix + "DONE" || line == prefix + "ERROR" {
      radioTimeout?.cancel()
      radioError = line.hasSuffix("ERROR")
      radioResults = radioError ? [] : pendingNames.sorted { $0.strength > $1.strength }
      pendingNames = []
      scanningRadio = nil
    } else if let item = RadioName(line, kind: kind), pendingNames.count < 24,
      !pendingNames.contains(where: { $0.id == item.id })
    {
      pendingNames.append(item)
    }
    return true
  }
  func setNetwork(_ ssid: String, _ password: String) {
    guard v6, !simulated, let cmd = ClockNetwork.command(ssid: ssid, password: password) else {
      return
    }
    networkState = "正在连接…"
    syncTime()
    send(cmd)
  }
  func useNetwork(clear: Bool) {
    guard v6, !simulated, networkSaved else { return }
    send(clear ? "ntpclear" : "ntpnow")
  }
  func syncTime() {
    guard v5 else { return }
    if simulated {
      clockTime = Date()
      clockSource = 1
      return
    }
    let epoch = Int64(Date().timeIntervalSince1970 * 1000)
    let zone = TimeZone.current.secondsFromGMT() / 900 + 48
    clockStatus = "正在同步…"
    clockTimeout?.cancel()
    let timeout = DispatchWorkItem { [weak self] in self?.clockStatus = "未收到时间回读" }
    clockTimeout = timeout
    DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: timeout)
    send("time \(epoch) \(zone)")
  }
  func requestHistory(clear: Bool = false) {
    guard v5, !simulated else { return }
    historyTimeout?.cancel()
    let timeout = DispatchWorkItem { [weak self] in self?.historyStatus = "未收到失败记录" }
    historyTimeout = timeout
    DispatchQueue.main.asyncAfter(deadline: .now() + 8, execute: timeout)
    send(clear ? "clearfaults" : "faults")
  }
  private func showUnread() {
    let unread = failures.filter { $0.id > acknowledged }
    guard alertFailures, let latest = unread.first, latest.id > displayed else { return }
    displayed = latest.id
    let message = latest.description + "\n" + latest.reason + "，已重试 10 次。"
    failureAlert = unread.count > 1 ? "\(unread.count) 条未读\n" + message : message
  }
  func acknowledgeFailures() {
    guard v5, let id = failures.first?.id, id > acknowledged else {
      failureAlert = nil
      return
    }
    acknowledged = id
    failureAlert = nil
    if !simulated { send("seen \(id)") }
  }
  private func beginEngine() {
    guard !v5 else { return }
    v5 = true
    v4 = true
    log.record(.board, "板上自动化已就绪")
    if autoSync { syncTime() } else { send("time") }
    requestHistory()
  }
  private func handleEngine(_ line: String) -> Bool {
    if line == "HELLO 5" && phase == .pairing {
      beginEngine()
      handle("HELLO 4")
      return true
    }
    if line == "RECOVER 5" || line == "REAUTH 5" {
      beginEngine()
      timeout?.cancel()
      planTimer?.cancel()
      phase = .linking
      recoveredReset()
      recovering = line == "RECOVER 5"
      if recovering {
        notice = "DJBridge 正在重连电源"
      } else {
        automatic = false
        phase = .bridge
        scan()
        message = "请重新授权电源。"
      }
      return true
    }
    if line.hasPrefix("ATTACHED5 ") {
      beginEngine()
      recovering = false
      phase = .pairing
      handle("ATTACHED " + String(line.dropFirst(10)))
      return true
    }
    guard v5 else { return false }
    if line.hasPrefix("FIRMWARE ") {
      let fields = line.split(separator: " ")
      if fields.count == 3, fields[2] == "LOG1", fields[1].count <= 16,
        fields[1].utf8.allSatisfy({ (48...57).contains($0) || $0 == 46 })
      {
        boardVersion = String(fields[1])
      }
      return true
    }
    if line == "FEATURE 7" || line == "FEATURE 8" {
      v8 = line == "FEATURE 8"
      v7 = true
      v6 = true
      return true
    }
    if line == "FEATURE 6" {
      v6 = true
      return true
    }
    if line == "OFFLINE DISABLED" {
      message = "请重新保存电源授权。"
      return true
    }
    if radioLine(line) { return true }
    if line.hasPrefix("NET ") {
      let fields = line.split(separator: " ")
      if fields.count == 3, let state = Int(fields[2]), (0...3).contains(state) {
        networkSaved = fields[1] == "1"
        networkState = ["", "正在校时…", "校时成功", "校时失败"][state]
      } else {
        networkState = "保存失败"
      }
      return true
    }
    if line.hasPrefix("TIME ") {
      clockTimeout?.cancel()
      let a = line.split(separator: " ")
      guard a.count == 4, let source = Int(a[1]), (0...4).contains(source),
        let stamp = Int64(a[2]), let zone = Int(a[3]), (0...104).contains(zone),
        source == 0 || (1_600_000_000_000...4_102_444_800_000).contains(stamp)
      else {
        clockStatus = "同步失败"
        return true
      }
      let time = Date(timeIntervalSince1970: Double(stamp) / 1000)
      clockSource = source
      clockTime = source == 0 ? nil : time
      clockStatus = ""
      if source == 1
        && (abs(time.timeIntervalSinceNow) > 10
          || zone != TimeZone.current.secondsFromGMT() / 900 + 48)
      {
        clockStatus = "时间或时区不一致"
      } else if source == 1 {
        log.record(.board, "DJBridge 已回读 iPhone 时间")
      }
      return true
    }
    if line.hasPrefix("FAULT ") {
      if let fault = JobFault(line), receivedFailures.count < 16 {
        receivedFailures[fault.id] = fault
      }
      return true
    }
    if line.hasPrefix("FAULTS ") {
      let a = line.split(separator: " ")
      defer { receivedFailures.removeAll() }
      historyTimeout?.cancel()
      guard a.count == 3, let newest = Int(a[1]), let ack = Int(a[2]), ack >= 0, ack <= newest,
        newest == ack || receivedFailures[newest] != nil
      else {
        historyStatus = "失败记录不完整"
        return true
      }
      failures = receivedFailures.values.sorted { $0.id > $1.id }
      acknowledged = ack
      historyStatus = ""
      if failures.isEmpty { failureAlert = nil }
      log.record(.automation, "失败记录", number: failures.count)
      showUnread()
      return true
    }
    if line == "HISTORY ERROR" {
      historyTimeout?.cancel()
      historyStatus = "DJBridge 存储失败"
      return true
    }
    if line.hasPrefix("RETRY ") {
      log.record(.automation, "等待重试", number: Int(line.split(separator: " ").last ?? "0") ?? 0)
      return true
    }
    return false
  }
  private func recoveredReset() {
    if pending != nil || writingOption { message = "连接中断，请检查电源状态。" }
    pending = nil
    retrying = false
    autoRunning = false
    waitingAuto = false
    changingPlan = false
    pendingPlan = nil
    gettingPlan = false
    loadedOnce = false
    readingExtras = false
    writingOption = false
    auxiliary = false
    resumed = false
    ports = []
    options = []
    soc = nil
    outgoing = nil
    incoming = nil
    result = nil
    snapshot = Snapshot()
  }
}

extension Bridge {
  func exportBoardLog(_ done: @escaping (BoardLogFile?) -> Void) {
    guard let version = boardVersion, !readingBoardLog, !simulated else {
      done(nil)
      return
    }
    let token = Int.random(in: 1...999_999_999)
    boardTransfer = BoardLogTransfer(token: token, firmware: version)
    boardCompletion = done
    readingBoardLog = true
    let timeout = DispatchWorkItem { [weak self] in
      if self?.boardTransfer?.token == token { self?.finishBoardLog(nil) }
    }
    boardDeadline = timeout
    DispatchQueue.main.asyncAfter(deadline: .now() + 15, execute: timeout)
    send("dlog \(token)")
  }
  private func finishBoardLog(_ file: BoardLogFile?) {
    guard readingBoardLog else { return }
    let callback = boardCompletion
    boardDeadline?.cancel()
    boardDeadline = nil
    boardCompletion = nil
    boardTransfer = nil
    readingBoardLog = false
    callback?(file)
  }
  #if DEBUG && !targetEnvironment(simulator)
    // Opt-in on-device check. Only count records and discard the temporary file.
    func checkBoardLogTransport() async {
      for _ in 0..<100 {
        if boardVersion != nil && canEdit && loadedOnce && !ports.isEmpty { break }
        try? await Task.sleep(for: .milliseconds(250))
        if Task.isCancelled { return }
      }
      exportBoardLog { [weak self] file in
        defer { file?.remove() }
        guard let file, let text = try? String(contentsOf: file.url, encoding: .utf8),
          text.contains("ESP32-C3"), text.contains("手机认证成功"), text.contains("可用内存")
        else {
          self?.log.record(.board, "ESP32 日志自检失败")
          return
        }
        self?.log.record(.board, "ESP32 日志文件自检通过")
      }
    }
  #endif
}
