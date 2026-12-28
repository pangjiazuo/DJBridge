import SwiftUI

struct BridgeSettings: View {
  @ObservedObject var bridge: Bridge
  @Binding var showingHistory: Bool
  @State private var boardFile: BoardLogFile?
  @State private var cleanup: BoardLogFile?
  @State private var exportFailed = false
  @State private var confirmRelease = false
  @State private var confirmForget = false
  @AppStorage("dj.showMeters") private var showMeters = true
  @AppStorage("dj.showEstimate") private var showEstimate = true
  var body: some View {
    Form {
      Section("连接") {
        Toggle("自动连接上次的设备", isOn: $bridge.autoConnect)
        Toggle("回到前台时刷新", isOn: $bridge.refreshOnReturn)
        if #available(iOS 26.0, *) { SystemAccessoryRow(bridge: bridge) }
        if let version = bridge.boardVersion { LabeledContent("ESP32 固件", value: version) }
        Button {
          bridge.exportBoardLog { file in
            if let file {
              cleanup = file
              boardFile = file
            } else {
              exportFailed = true
            }
          }
        } label: {
          HStack {
            Label("导出 ESP32 日志", systemImage: "square.and.arrow.up")
            if bridge.readingBoardLog {
              Spacer()
              ProgressView()
            }
          }
        }.disabled(bridge.boardVersion == nil || bridge.readingBoardLog || bridge.simulated)
      }
      Section {
        LabeledContent("手机绑定", value: bridge.pairedName ?? "未绑定")
        if bridge.pairedName != nil && !bridge.simulated {
          if bridge.bridgeConnected {
            Button(bridge.releasing ? "正在解绑…" : "解除绑定", role: .destructive) {
              confirmRelease = true
            }.disabled(!bridge.supportsPairing || bridge.releasing)
          } else if bridge.phase == .idle {
            Button("仅忘记本机记录", role: .destructive) { confirmForget = true }
          }
        }
      } footer: {
        if bridge.pairedName == nil {
          Text("小板通电后，在首页搜索并点「绑定」。")
        } else if bridge.bridgeConnected && !bridge.supportsPairing {
          Text("请先升级小板固件至 1.1。")
        } else {
          Text("换机前，用原手机连接小板并解除绑定。小板重启后，用新手机搜索绑定。")
        }
      }
      Section("自动化") {
        Toggle("失败通知", isOn: $bridge.alertFailures)
        Button {
          showingHistory = true
        } label: {
          HStack {
            Text("失败记录").foregroundStyle(.primary)
            Spacer()
            Text(String(bridge.failures.count)).foregroundStyle(.secondary)
            Image(systemName: "chevron.right").font(.footnote.weight(.semibold)).foregroundStyle(
              .tertiary)
          }
        }.disabled(!bridge.v5)
        if !bridge.historyStatus.isEmpty { Text(bridge.historyStatus).foregroundStyle(.secondary) }
      }
      Section {
        Toggle("连接时同步时间", isOn: $bridge.autoSync)
        Button("立即同步") { bridge.syncTime() }.disabled(!bridge.v5 || bridge.clockStatus == "正在同步…")
        if bridge.v6 { NavigationLink("Wi-Fi 校时") { NetworkClock(bridge: bridge) } }
        if bridge.v5 {
          if let date = bridge.clockTime {
            LabeledContent(["时间", "上次同步", "电源校时", "板载时钟", "网络校时"][bridge.clockSource]) {
              Text(date, format: .dateTime.month().day().hour().minute().second())
            }
          } else if bridge.clockStatus.isEmpty {
            Text("定时任务等待校时").foregroundStyle(.secondary)
          }
          if !bridge.clockStatus.isEmpty { Text(bridge.clockStatus).foregroundStyle(.secondary) }
        }
      } header: {
        Text("ESP32 时间")
      } footer: {
        if !bridge.v5 { Text(bridge.bridgeConnected ? "请更新 DJBridge 固件" : "请连接 DJBridge") }
      }
      Section("首页") {
        Toggle("显示剩余时间", isOn: $showEstimate)
        Toggle("显示端口功率", isOn: $showMeters)
      }
    }
    .navigationTitle("设置")
    .alert("解除手机绑定？", isPresented: $confirmRelease) {
      Button("取消", role: .cancel) {}
      Button("解除绑定", role: .destructive) { bridge.releaseBoard() }
    } message: {
      Text("将删除小板上的电源授权、自动化、校时网络和历史记录。此操作无法撤销。")
    }
    .alert("仅忘记本机记录？", isPresented: $confirmForget) {
      Button("取消", role: .cancel) {}
      Button("忘记", role: .destructive) { bridge.clearLocalBinding() }
    } message: {
      Text("此操作不会解除小板上的绑定，换机请先用本机连接小板并解除绑定。")
    }
    .sheet(
      item: $boardFile,
      onDismiss: {
        cleanup?.remove()
        cleanup = nil
      }
    ) { file in ActivitySheet(url: file.url) }
    .alert("未能导出 ESP32 日志", isPresented: $exportFailed) {
      Button("好", role: .cancel) {}
    } message: {
      Text("请确认已连接 DJBridge 后重试。")
    }
    #if targetEnvironment(simulator) && DEBUG
      .navigationDestination(
        isPresented: .constant(ProcessInfo.processInfo.arguments.contains("--preview-network"))
      ) { NetworkClock(bridge: bridge) }
    #endif
    .navigationDestination(isPresented: $showingHistory) { FailureHistory(bridge: bridge) }
  }
}
private struct FailureHistory: View {
  @ObservedObject var bridge: Bridge
  @State private var confirm = false
  var body: some View {
    List {
      ForEach(bridge.failures) { entry in
        VStack(alignment: .leading, spacing: 5) {
          Text(entry.description)
          Text(entry.reason + " · 已重试 " + String(entry.attempts - 1) + " 次").font(.subheadline)
            .foregroundStyle(.secondary)
          Group {
            if let when = entry.date {
              Text(when, format: .dateTime.year().month().day().hour().minute().second())
            } else {
              Text("时间未同步")
            }
          }.font(.footnote).foregroundStyle(.secondary)
        }
      }
      if !bridge.historyStatus.isEmpty { Text(bridge.historyStatus) }
    }
    .overlay {
      if bridge.failures.isEmpty && bridge.historyStatus.isEmpty {
        ContentUnavailableView(
          bridge.v5 ? "暂无失败记录" : "请连接 DJBridge", systemImage: "clock.arrow.circlepath")
      }
    }
    .navigationTitle("失败记录")
    .toolbar {
      if !bridge.failures.isEmpty {
        ToolbarItem(placement: .topBarTrailing) {
          Button("清空", role: .destructive) { confirm = true }
        }
      }
    }
    .onAppear { bridge.acknowledgeFailures() }
    .alert("清空 DJBridge 上的失败记录？", isPresented: $confirm) {
      Button("取消", role: .cancel) {}
      Button("清空", role: .destructive) { bridge.requestHistory(clear: true) }
    }
  }
}

struct NearbyNames: View {
  @ObservedObject var bridge: Bridge
  let kind: RadioKind
  @Binding var selection: String
  @Environment(\.dismiss) private var dismiss
  var body: some View {
    List {
      Section {
        RadioRows(bridge: bridge, kind: kind, joining: false) { row in
          selection = row.name
          dismiss()
        }
      }
    }
    .navigationTitle("附近的" + kind.title).navigationBarTitleDisplayMode(.inline)
    .toolbar { ToolbarItem(placement: .topBarTrailing) { Rescan(bridge: bridge, kind: kind) } }
    .task { bridge.scanNames(kind) }
    .onDisappear { bridge.clearScan() }
  }
}
private struct Rescan: View {
  @ObservedObject var bridge: Bridge
  let kind: RadioKind
  var body: some View {
    Button("重新扫描", systemImage: "arrow.clockwise") { bridge.scanNames(kind) }
      .disabled(bridge.scanningRadio != nil || bridge.networkState == "正在校时…")
  }
}
private struct RadioRows: View {
  @ObservedObject var bridge: Bridge
  let kind: RadioKind
  let joining: Bool
  var select: (RadioName) -> Void
  var body: some View {
    if bridge.scanningRadio != nil {
      HStack {
        Text("扫描中…")
        Spacer()
        ProgressView()
      }
    } else if bridge.radioError {
      Text("扫描失败，请重试。").foregroundStyle(.secondary)
    } else if bridge.radioResults.isEmpty {
      Text("未发现附近的" + kind.title).foregroundStyle(.secondary)
    } else {
      ForEach(bridge.radioResults) { row in
        Button {
          select(row)
        } label: {
          HStack {
            Text(verbatim: row.name).multilineTextAlignment(.leading)
            Spacer()
            if joining && !row.canJoin {
              Text("不支持").font(.caption).foregroundStyle(.secondary)
            } else if kind == .wifi {
              if joining {
                Image(systemName: "lock.fill").font(.caption).foregroundStyle(.secondary)
              }
              Image(
                systemName: "wifi",
                variableValue: row.strength > -60 ? 1 : row.strength > -76 ? 0.65 : 0.3)
            } else {
              Text(String(row.strength) + " dBm").font(.caption.monospacedDigit()).foregroundStyle(
                .secondary)
            }
          }.contentShape(Rectangle())
        }.buttonStyle(.plain).disabled(joining && (!row.canJoin || bridge.networkState == "正在校时…"))
      }
    }
  }
}
struct NetworkClock: View {
  @ObservedObject var bridge: Bridge
  @State private var ssid = ""
  @State private var password = ""
  @State private var selected = false
  @State private var customName = false
  @FocusState private var passwordFocus: Bool
  @State private var clear = false
  var body: some View {
    Form {
      Section {
        LabeledContent("网络", value: bridge.networkSaved ? "已保存" : "未配置")
        if !bridge.networkState.isEmpty { Text(bridge.networkState).foregroundStyle(.secondary) }
        if bridge.networkSaved {
          Button("立即校时") { bridge.useNetwork(clear: false) }.disabled(
            bridge.networkState == "正在校时…")
        }
      } footer: {
        Text("扫描或校时结束后，DJBridge 自动关闭 Wi-Fi。")
      }
      if bridge.v8 {
        Section {
          RadioRows(bridge: bridge, kind: .wifi, joining: true) { row in
            customName = false
            ssid = row.name
            password = ""
            selected = true
          }
        } header: {
          Text("附近的 2.4 GHz Wi-Fi")
        } footer: {
          Text("支持 WPA2 和 WPA3 个人网络。")
        }
      }
      Section {
        if !bridge.v8 {
          TextField("网络名称", text: $ssid).textInputAutocapitalization(.never)
            .autocorrectionDisabled()
          SecureField("密码", text: $password)
          Button("连接") { connect() }.disabled(!valid)
        } else {
          Button("其他网络…") {
            customName = true
            ssid = ""
            password = ""
            selected = true
          }
          .disabled(bridge.networkState == "正在校时…")
        }
        if bridge.networkSaved { Button("忘记网络", role: .destructive) { clear = true } }
      }
    }.navigationTitle("Wi-Fi 校时").navigationBarTitleDisplayMode(.inline)
      .toolbar {
        if bridge.v8 {
          ToolbarItem(placement: .topBarTrailing) { Rescan(bridge: bridge, kind: .wifi) }
        }
      }
      .alert("忘记网络？", isPresented: $clear) {
        Button("忘记", role: .destructive) { bridge.useNetwork(clear: true) }
        Button("取消", role: .cancel) {}
      }
      .sheet(
        isPresented: $selected,
        onDismiss: {
          password = ""
          ssid = ""
        }
      ) {
        NavigationStack {
          Form {
            if customName {
              TextField("网络名称", text: $ssid).textInputAutocapitalization(.never)
                .autocorrectionDisabled()
            } else {
              LabeledContent("网络") { Text(verbatim: ssid) }
            }
            SecureField("密码", text: $password).textContentType(.password).focused($passwordFocus)
              .submitLabel(.join).onSubmit { if valid { connect() } }
          }
          .onAppear { passwordFocus = !customName }
          .navigationTitle("加入网络").navigationBarTitleDisplayMode(.inline)
          .toolbar {
            ToolbarItem(placement: .cancellationAction) { Button("取消") { selected = false } }
            ToolbarItem(placement: .confirmationAction) {
              Button("连接") { connect() }.disabled(!valid)
            }
          }
        }.presentationDetents([.medium, .large])
      }
      .task { if bridge.v8 && bridge.networkState != "正在校时…" { bridge.scanNames(.wifi) } }
      .onDisappear {
        password = ""
        bridge.clearScan()
      }
  }
  private var valid: Bool {
    bridge.v6 && !bridge.simulated && ClockNetwork.command(ssid: ssid, password: password) != nil
  }
  private func connect() {
    bridge.setNetwork(ssid, password)
    password = ""
    ssid = ""
    selected = false
  }
}
