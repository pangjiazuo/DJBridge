import SwiftUI

@main
struct DJBridgeApp: App {
  @UIApplicationDelegateAdaptor(BluetoothLaunch.self) private var launch
  var body: some Scene {
    WindowGroup { Dashboard(bridge: launch.bridge) }
  }
}

@MainActor
private final class BluetoothLaunch: NSObject, UIApplicationDelegate {
  let bridge = Bridge()
  func application(
    _ application: UIApplication,
    didFinishLaunchingWithOptions options: [UIApplication.LaunchOptionsKey: Any]? = nil
  ) -> Bool {
    #if !targetEnvironment(simulator)
      bridge.prepareRestoration()
    #endif
    return true
  }
}
private struct Dashboard: View {
  @ObservedObject var bridge: Bridge
  @Environment(\.scenePhase) private var scenePhase
  @State private var tab = 0
  @State private var showingHistory = false
  var body: some View {
    TabView(selection: $tab) {
      Devices(bridge: bridge)
        .tabItem { Label("首页", systemImage: "house.fill") }.tag(0)
      NavigationStack {
        AutomationList(bridge: bridge) { tab = 0 }
      }
      .tabItem { Label("自动化", systemImage: "clock.fill") }.tag(1)
      NavigationStack {
        BridgeSettings(bridge: bridge, showingHistory: $showingHistory)
      }.tabItem { Label("设置", systemImage: "gearshape.fill") }.tag(2)
    }
    .alert(
      "自动化执行失败",
      isPresented: Binding(
        get: { bridge.failureAlert != nil }, set: { if !$0 { bridge.failureAlert = nil } }),
      presenting: bridge.failureAlert
    ) { _ in
      Button("查看记录") {
        bridge.acknowledgeFailures()
        tab = 2
        showingHistory = true
      }
      Button("知道了", role: .cancel) { bridge.acknowledgeFailures() }
    } message: { text in
      Text(text)
    }
    .task {
      #if targetEnvironment(simulator) && DEBUG
        if ProcessInfo.processInfo.arguments.contains("--preview-automation") { tab = 1 }
        if ProcessInfo.processInfo.arguments.contains("--preview-settings") { tab = 2 }
      #elseif !targetEnvironment(simulator)
        bridge.active()
        #if DEBUG
          if ProcessInfo.processInfo.arguments.contains("--djbridge-log-check") {
            await bridge.checkBoardLogTransport()
          }
          if ProcessInfo.processInfo.arguments.contains("--djbridge-scan-check") {
            await bridge.checkRadioTransport()
          }
        #endif
      #endif
    }
    .onChange(of: scenePhase) { _, phase in
      if phase == .active {
        bridge.expireMeters()
        #if !targetEnvironment(simulator)
          bridge.active()
        #endif
      } else if phase == .background {
        bridge.background()
      }
    }
  }
}

struct Devices: View {
  @ObservedObject var bridge: Bridge
  @State private var selected: Port?
  @State private var binding: Nearby?
  @State private var showDetails = false
  @State private var started = false
  @State private var showLogs = false
  @State private var login = false

  var body: some View {
    NavigationStack {
      List {
        if bridge.stationConnected {
          PowerStatus(bridge: bridge, selection: $selected)
        } else if bridge.bridgeConnected {
          Section {
            LabeledContent(bridge.name, value: "已连接")
          } header: {
            Text("DJBridge")
          }
          if bridge.phase == .key || bridge.phase == .auth {
            Authorization(bridge: bridge, login: $login)
          } else {
            stations
          }
        } else {
          nearby
        }
      }
      .listStyle(.insetGrouped)
      .navigationTitle(bridge.stationConnected ? bridge.model.title : "DJBridge")
      .toolbar {
        ToolbarItem(placement: .topBarTrailing) { Button("日志") { showLogs = true } }
        if bridge.bridgeConnected {
          if bridge.stationConnected {
            ToolbarItem(placement: .topBarTrailing) {
              Button("刷新", systemImage: "arrow.clockwise") { bridge.refresh() }
                .disabled(!bridge.canEdit || bridge.simulated)
            }
          }
          ToolbarItem(placement: .topBarTrailing) {
            Button("设备信息", systemImage: "info.circle") { showDetails = true }
          }
        } else if bridge.phase == .pairing {
          ToolbarItem(placement: .cancellationAction) {
            Button("取消") { bridge.stop() }
          }
        }
      }
      .sheet(isPresented: $login) { AccountSheet(bridge: bridge) }
      .sheet(isPresented: $showLogs) { LogsView(log: bridge.log) }
      .sheet(isPresented: $showDetails) { DeviceDetails(bridge: bridge) }
      .alert(
        "绑定 " + (binding?.name ?? "DJBridge") + "？",
        isPresented: Binding(get: { binding != nil }, set: { if !$0 { binding = nil } }),
        presenting: binding
      ) { item in
        Button("取消", role: .cancel) {}
        Button("绑定") { bridge.select(item, bind: true) }
      } message: { _ in
        Text("请核对小板名称，把手机靠近小板。绑定后只有这部手机可以连接。")
      }
      .alert(
        selected?.question ?? "",
        isPresented: Binding(
          get: { selected != nil }, set: { if !$0 { selected = nil } }
        ), presenting: selected
      ) { port in
        Button("取消", role: .cancel) {}
        Button(port.enabled == true ? "关闭" : "开启", role: port.enabled == true ? .destructive : nil)
        {
          bridge.setPort(port)
        }
      }
      .alert(
        bridge.message ?? "",
        isPresented: Binding(
          get: { bridge.message != nil && !showDetails },
          set: { if !$0 { bridge.message = nil } }
        )
      ) { Button("好", role: .cancel) {} }
      .onChange(of: bridge.phase) { _, phase in
        if phase != .key { login = false }
        if phase != .online { selected = nil }
        if !bridge.bridgeConnected { showDetails = false }
      }
      .task {
        guard !started else { return }
        started = true
        #if targetEnvironment(simulator) && DEBUG
          if ProcessInfo.processInfo.arguments.contains("--account-test") {
            try? await Task.sleep(for: .milliseconds(600))
            login = true
          }
          if ProcessInfo.processInfo.arguments.contains("--preview-logs") { showLogs = true }
        #endif
      }
    }
  }

  private var nearby: some View {
    Section {
      if bridge.phase == .pairing {
        LabeledContent(bridge.name, value: bridge.enrolling ? "正在绑定…" : "正在连接…")
      } else {
        ForEach(bridge.nearby) { item in
          LabeledContent {
            if item.matched {
              Button("连接") { bridge.select(item) }.buttonStyle(.borderless)
            } else if bridge.pairedName == nil && item.name.contains("-") {
              Button("绑定") { binding = item }.buttonStyle(.borderless)
            } else {
              Text("未绑定")
            }
          } label: {
            VStack(alignment: .leading) {
              Text(item.name)
              if (-127 ... -1).contains(item.rssi) {
                Text("\(item.rssi) dBm").font(.footnote).foregroundStyle(.secondary)
              }
            }
          }
        }
        if bridge.phase == .browsing {
          HStack {
            Button("停止搜索") { bridge.endSearch() }
            Spacer()
            ProgressView().accessibilityLabel("正在搜索")
          }
        } else {
          Button(bridge.nearby.isEmpty ? "搜索 DJBridge" : "重新搜索") { bridge.search() }
        }
      }
    } header: {
      Text("DJBridge")
    } footer: {
      if !bridge.notice.isEmpty {
        Text(bridge.notice)
      } else if bridge.pairedName == nil && bridge.phase != .pairing {
        Text("小板通电后 2 分钟内，在这里点「绑定」。请使用 1.1 或更新的固件。")
      } else if !bridge.nearby.isEmpty && !bridge.nearby.contains(where: { $0.matched }) {
        Text("未发现已绑定的 DJBridge。")
      }
    }
  }
  private var stations: some View {
    Section {
      if bridge.phase == .scanning || bridge.phase == .linking {
        HStack {
          Text(bridge.phase == .scanning ? "正在搜索…" : "正在连接…").foregroundStyle(.secondary)
          Spacer()
          ProgressView()
        }
      } else {
        ForEach(bridge.stations, id: \.self) { address in
          Button {
            bridge.link(address)
          } label: {
            VStack(alignment: .leading) {
              Text("DJI " + (bridge.models[address] ?? .mini).title)
              if bridge.models[address] == .original {
                Text("暂不支持此型号的传输方式").font(.footnote).foregroundStyle(.secondary)
              }
              Text(address).font(.footnote).foregroundStyle(.secondary)
            }
          }.disabled(bridge.models[address] == .original)
        }
        Button("重新搜索") { bridge.scan() }
      }
    } header: {
      Text("电源")
    } footer: {
      if !bridge.notice.isEmpty { Text(bridge.notice) }
    }
  }
}

private struct PowerStatus: View {
  @ObservedObject var bridge: Bridge
  @Binding var selection: Port?
  @AppStorage("dj.showMeters") private var showMeters = true
  @AppStorage("dj.showEstimate") private var showEstimate = true

  @Environment(\.dynamicTypeSize) private var size
  var body: some View {
    Section {
      VStack(alignment: .leading, spacing: 14) {
        HStack(spacing: 8) {
          Text(bridge.soc.map { "\(Int($0.rounded()))%" } ?? "—")
            .font(.largeTitle.weight(.semibold)).monospacedDigit().contentTransition(.numericText())
            .accessibilityLabel("电量").accessibilityValue(
              bridge.soc.map { "\(Int($0.rounded()))%" } ?? "未知")
          Spacer()
          if showEstimate, let n = bridge.batteryInfo["minutes"],
            let d = bridge.batteryInfo["direction"], (0...2).contains(d), n > 0 && n < 65535
          {
            Text((d == 1 ? "充满还需 " : "剩余 ") + duration(n))
              .font(.subheadline).foregroundStyle(.secondary).multilineTextAlignment(.trailing)
          }
          if let light = bridge.light { lampButton(light) }
        }
        ProgressView(value: bridge.soc ?? 0, total: 100)
          .progressViewStyle(.linear).tint(chargeColor).controlSize(.large).accessibilityHidden(
            true)
        ViewThatFits(in: .horizontal) {
          HStack(spacing: 4) {
            metric("输入", "arrow.down.left", watts(bridge.incoming), .green)
            metric("输出", "arrow.up.right", watts(bridge.outgoing), .blue)
            metric("温度", "thermometer.medium", temperature, thermalColor)
          }
          VStack {
            LabeledContent("输入", value: watts(bridge.incoming))
            LabeledContent("输出", value: watts(bridge.outgoing))
            LabeledContent("温度", value: temperature)
          }
        }
      }.padding(.vertical, 6)
    }
    Section {
      if bridge.phase == .loading && bridge.ports.isEmpty {
        HStack {
          Text("正在读取…").foregroundStyle(.secondary)
          Spacer()
          ProgressView()
        }
      } else if bridge.ports.isEmpty {
        Text(bridge.notice.isEmpty ? "无可用端口" : bridge.notice).foregroundStyle(.secondary)
      } else {
        LazyVGrid(
          columns: [
            GridItem(
              .adaptive(minimum: size.isAccessibilitySize ? 206 : size > .large ? 140 : 101),
              spacing: 8)
          ], spacing: 8
        ) {
          ForEach(bridge.ports) { port in
            portTile(port)
          }
        }
        .listRowInsets(EdgeInsets())
        .listRowBackground(Color.clear)
      }
    } footer: {
      if bridge.autoRunning {
        Text("自动化执行中…")
      } else if bridge.phase == .setting {
        Text("正在确认状态…")
      } else if let result = bridge.result {
        Text(result)
      }
    }
    if bridge.v4 {
      Section { NavigationLink("电源设置") { PowerSettings(bridge: bridge) } }
    }
  }
  private func lampButton(_ light: StationLight) -> some View {
    Button {
      bridge.apply(light.mode, light.isOn ? 1 : 2)
    } label: {
      Image(systemName: light.isOn ? "lightbulb.fill" : "lightbulb")
        .font(.title2).frame(width: 44, height: 44)
        .foregroundStyle(light.isOn ? Color.orange : .secondary)
        .background((light.isOn ? Color.yellow : Color.secondary).opacity(0.13), in: Circle())
    }
    .buttonStyle(.plain)
    .contextMenu {
      Section("亮度") {
        ForEach(light.levels, id: \.self) { level in
          Button {
            bridge.apply(light.brightness, level)
          } label: {
            if light.mode.value == 2 && light.brightness.value == level {
              Label(light.levelTitle(level), systemImage: "checkmark")
            } else {
              Text(light.levelTitle(level))
            }
          }
        }
      }
    }
    .accessibilityLabel("照明灯")
    .accessibilityValue(light.mode.label(light.mode.value))
    .accessibilityHint("轻点开关，长按调节亮度")
    .disabled(!bridge.canEdit)
  }
  private func portTile(_ port: Port) -> some View {
    let on = port.enabled == true
    let pending = bridge.pending?.id == port.id
    let meter = showMeters ? bridge.meters.first(where: { $0.id == port.title }) : nil
    let state = port.enabled == nil ? "未知" : on ? "开" : "关"
    var detail = state
    if let meter, meter.input > 0 || meter.output > 0 {
      detail = meter.input > 0 ? "↓ \(meter.input) W" : "\(meter.output) W"
    }
    return Button {
      if port.offered && !bridge.simulated { selection = port }
    } label: {
      VStack(alignment: .leading, spacing: 6) {
        HStack(spacing: 3) {
          if pending {
            ProgressView().controlSize(.small)
          } else {
            Image(systemName: port.offered ? "power" : "lock.fill")
              .font(.callout.weight(.semibold))
              .foregroundStyle(on ? Color.white : .secondary)
          }
          Spacer(minLength: 0)
          Text(pending ? "确认中" : detail)
            .font(.caption.weight(.medium)).monospacedDigit().lineLimit(1).minimumScaleFactor(0.75)
            .foregroundStyle(on ? Color.white : .secondary)
        }
        Text(port.title).font(.subheadline.weight(.semibold)).lineLimit(
          size.isAccessibilitySize ? nil : 1
        ).minimumScaleFactor(0.8)
      }
      .padding(.horizontal, 12).padding(.vertical, 11)
      .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
      .foregroundStyle(on ? Color.white : .primary)
      .background(
        on ? Color.accentColor : Color(uiColor: .secondarySystemGroupedBackground),
        in: RoundedRectangle(cornerRadius: 18, style: .continuous)
      )
      .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .accessibilityLabel(port.title)
    .accessibilityValue(
      (port.offered ? state : port.readOnlyText) + (detail == state ? "" : " " + detail)
    )
    .disabled(!port.offered || !bridge.canEdit)
  }
  private var chargeColor: Color {
    switch ChargeBand.level(bridge.soc) {
    case .low: return .red
    case .medium: return .yellow
    case .high: return .green
    case .unavailable: return .secondary
    }
  }
  private var thermalColor: Color {
    let mode = bridge.batteryInfo["thermal"]
    return mode == 2 ? .red : mode == 3 ? .cyan : .orange
  }
  private var temperature: String {
    guard let state = bridge.batteryInfo["thermal"], state > 0, let n = bridge.batteryInfo["temp"]
    else { return "—" }
    return String(format: "%.1f °C", Double(n) / 100)
  }
  private func duration(_ n: Int) -> String {
    if n < 60 { return "\(n) 分钟" }
    return "\(n/60) 小时" + (n % 60 == 0 ? "" : " \(n%60) 分钟")
  }
  private func metric(_ name: String, _ icon: String, _ value: String, _ color: Color) -> some View
  {
    VStack(alignment: .leading, spacing: 6) {
      HStack(spacing: 4) {
        Image(systemName: icon).foregroundStyle(color)
        Text(name).foregroundStyle(.secondary)
      }
      .font(.subheadline)
      Text(value).font(.headline).monospacedDigit()
    }.fixedSize(horizontal: true, vertical: false).frame(maxWidth: .infinity, alignment: .leading)
      .accessibilityElement(children: .combine)
  }
  private func watts(_ value: Int?) -> String { value.map { "\($0) W" } ?? "—" }
}

private struct Authorization: View {
  @ObservedObject var bridge: Bridge
  @State private var key = ""
  @State private var entering = false
  @State private var manual = false
  @Binding var login: Bool

  var body: some View {
    Section {
      LabeledContent(bridge.model.title, value: bridge.station)
      if bridge.phase == .auth || bridge.forgetting {
        HStack {
          Text(bridge.forgetting ? "正在删除…" : "正在验证…")
          Spacer()
          ProgressView()
        }
      } else if !entering && (bridge.boardSaved || bridge.known) {
        if bridge.boardSaved {
          Button("使用 DJBridge 授权") { bridge.useSaved() }
        } else {
          Button(bridge.supportsStore ? "验证并保存到 DJBridge" : "使用本机授权") {
            bridge.authorize(nil, save: true)
          }
        }
        Button("重新授权") { entering = true }
      } else {
        Button("登录 DJI 账号") { login = true }
        DisclosureGroup("手动输入", isExpanded: $manual) {
          SecureField("32 位设备凭据", text: $key)
            .textInputAutocapitalization(.never).autocorrectionDisabled().keyboardType(
              .asciiCapable)
          Button("验证并保存") {
            bridge.authorize(key, save: true)
            key = ""
          }.disabled(!validCredential(key))
        }
      }
    } header: {
      Text("电源授权")
    } footer: {
      if bridge.phase == .key {
        if !bridge.supportsStore {
          Text("当前固件仅支持保存到 iPhone。升级后可转存到 DJBridge。")
        } else if bridge.damaged {
          Text("DJBridge 读取失败，请重新授权。")
        } else if !bridge.boardSaved || entering {
          Text("验证通过后，授权将保存到 DJBridge。")
        }
      }
    }

  }
}

private struct DeviceDetails: View {
  @ObservedObject var bridge: Bridge
  @Environment(\.dismiss) private var dismiss
  @State private var forget = false

  var body: some View {
    NavigationStack {
      Form {
        Section {
          LabeledContent("DJBridge", value: bridge.name)
          if !bridge.station.isEmpty {
            LabeledContent("电源", value: bridge.model.title)
            LabeledContent("蓝牙地址", value: bridge.station)
          }
          if bridge.phase == .key || bridge.stationConnected {
            LabeledContent("电源授权", value: bridge.profileStatus)
          }
          if let updated = bridge.lastReading {
            LabeledContent("更新时间") { Text(updated, style: .time) }
          }
        }
        BatteryDetails(bridge: bridge)
        if !bridge.accessories.isEmpty {
          Section("配件") {
            ForEach(bridge.accessories.keys.sorted(), id: \.self) { key in
              LabeledContent(key, value: bridge.accessories[key]?.value ?? "")
            }
          }
        }
        if !bridge.meters.isEmpty {
          Section("端口功率") {
            ForEach(bridge.meters.sorted { $0.id < $1.id }) { meter in
              LabeledContent(
                meter.id,
                value: meter.input > 0
                  ? "输入 \(meter.input) W　输出 \(meter.output) W" : "\(meter.output) W")
            }
          }
        }
        Section {
          Button("断开连接") {
            dismiss()
            bridge.stop()
          }.disabled(
            bridge.phase == .setting || bridge.autoRunning || bridge.changingPlan
              || bridge.auxiliary)
          if (bridge.known || bridge.boardSaved || bridge.damaged)
            && (bridge.canEdit || bridge.phase == .key)
          {
            Button("删除电源授权", role: .destructive) { forget = true }.disabled(bridge.forgetting)
          }
        }
      }
      .navigationTitle("设备信息")
      .navigationBarTitleDisplayMode(.inline)
      .toolbar { ToolbarItem(placement: .confirmationAction) { Button("完成") { dismiss() } } }
      .alert(
        bridge.boardSaved || bridge.damaged ? "从 DJBridge 和本机删除此电源授权？" : "从本机删除此电源授权？",
        isPresented: $forget
      ) {
        Button("取消", role: .cancel) {}
        Button("删除", role: .destructive) {
          bridge.forget()
          dismiss()
        }
      }
    }
  }
}
