import SwiftUI

struct PowerSettings: View {
  @ObservedObject var bridge: Bridge
  @Environment(\.dismiss) private var dismiss
  private struct Change: Identifiable {
    let option: PowerOption
    let value: Int
    var id: Int { option.id }
  }
  @State private var change: Change?
  var body: some View {
    Form {
      if bridge.options.isEmpty {
        if bridge.auxiliary { ProgressView() } else { Text("未读取到可用设置").foregroundStyle(.secondary) }
      }
      ForEach([[1, 2, 7, 3, 4], [5, 6, 8], [9, 10, 11]], id: \.self) { ids in
        let items = ids.compactMap { id in bridge.options.first { $0.id == id } }
        if !items.isEmpty {
          Section {
            ForEach(items) { option in
              if option.id == 3 || option.id == 8 {
                Toggle(
                  option.title,
                  isOn: Binding(
                    get: { option.value == 1 },
                    set: { value in
                      change = Change(option: option, value: value ? 1 : 2)
                    }))
              } else {
                Picker(
                  option.title,
                  selection: Binding(
                    get: { option.value },
                    set: { v in
                      if v != option.value { change = Change(option: option, value: v) }
                    })
                ) {
                  ForEach(option.choices, id: \.self) { n in Text(option.label(n)).tag(n) }
                }
              }
            }
          } footer: {
            if ids.contains(8), let n = bridge.info["margin"] { Text("低电量提醒在放电下限以上 \(n)% 触发。") }
          }.disabled(!bridge.canEdit || bridge.simulated)
        }
      }
      ForEach(Array(Set(bridge.options.filter(\.accessory).map(\.attachment))).sorted(), id: \.self)
      { name in
        Section(name) {
          ForEach(bridge.options.filter { $0.attachment == name }) { option in
            AccessoryOption(option: option) { value in change = Change(option: option, value: value)
            }
            .id("\(option.id)/\(option.value)")
          }
        }.disabled(!bridge.canEdit || bridge.simulated)
      }
      if !bridge.settingStatus.isEmpty {
        Section {
        } footer: {
          Text(bridge.settingStatus)
        }
      }
    }
    .navigationTitle("电源设置")
    .navigationBarTitleDisplayMode(.inline)
    .toolbar {
      ToolbarItem(placement: .confirmationAction) {
        Button("刷新", systemImage: "arrow.clockwise") { bridge.readOptions() }.disabled(
          !bridge.canEdit || bridge.simulated)
      }
    }
    .alert(
      change.map { $0.option.title + "改为" + $0.option.label($0.value) + "？" } ?? "",
      isPresented: Binding(get: { change != nil }, set: { if !$0 { change = nil } }),
      presenting: change
    ) { c in
      Button("取消", role: .cancel) {}
      Button("确认") { bridge.apply(c.option, c.value) }
    } message: { c in
      if c.option.accessory { Text(c.option.attachment) }
      if c.option.id == 6 { Text("调节亮度会开启常亮。") }
      if [1, 2].contains(c.option.id) && bridge.options.contains(where: { $0.id == 4 }) {
        Text("备用电量将限制在新的充放电范围内。")
      }
    }
    .onChange(of: bridge.stationConnected) { _, connected in if !connected { dismiss() } }
  }
}

private struct AccessoryOption: View {
  let option: PowerOption
  let choose: (Int) -> Void
  @State private var proposed: Int
  init(option: PowerOption, choose: @escaping (Int) -> Void) {
    self.option = option
    self.choose = choose
    _proposed = State(initialValue: option.value)
  }
  var body: some View {
    if option.id % 10 == 0 {
      Toggle(option.title, isOn: Binding(get: { option.value == 1 }, set: { choose($0 ? 1 : 2) }))
    } else if option.id % 10 == 1 {
      Picker(option.title, selection: Binding(get: { option.value }, set: { choose($0) })) {
        ForEach(option.choices, id: \.self) { n in Text(option.label(n)).tag(n) }
      }
    } else {
      DisclosureGroup {
        Stepper(
          option.label(proposed), value: $proposed,
          in: (option.choices.first ?? 0)...(option.choices.last ?? 0))
        Button("应用") { choose(proposed) }.disabled(proposed == option.value)
      } label: {
        LabeledContent(option.title, value: option.label(option.value))
      }
    }
  }
}

struct BatteryDetails: View {
  @ObservedObject var bridge: Bridge
  var body: some View {
    let b = bridge.batteryInfo
    let info = bridge.info
    if b["thermal"] != nil || info["cycles"] != nil || info["firmware"] != nil {
      Section("电池") {
        if let s = b["primary"], s == 1 || s == 2 {
          LabeledContent("主电池", value: s == 1 ? "充电中" : "放电中")
        }
        if let status = b["thermal"], status > 0, let n = b["temp"] {
          LabeledContent(
            "温度",
            value: String(format: "%.1f ℃", Double(n) / 100)
              + (status == 2 ? " · 高温" : status == 3 ? " · 低温" : ""))
        }
        if let v = b["runtime"] { LabeledContent("主电池运行时间", value: "\(v) 分钟") }
        if let v = info["cycles"] { LabeledContent("循环次数", value: v) }
        if let v = info["capacity"], v != "0" { LabeledContent("容量", value: v + " Wh") }
        if let v = info["charge"], v == "2" || v == "1" {
          LabeledContent("充电类型", value: v == "2" ? "维护充电" : "普通充电")
        }
        ForEach(bridge.packs.keys.sorted(), id: \.self) { id in
          LabeledContent("扩展电池 " + id, value: bridge.packs[id] ?? "")
        }
      }
    }
    if !info.isEmpty {
      Section("设备") {
        ForEach(info.keys.filter { $0.hasPrefix("accessory") }.sorted(), id: \.self) { key in
          if let v = info[key], let k = Int(v.prefix(1)), (1...5).contains(k), !v.hasSuffix("--") {
            LabeledContent(PowerOption.accessoryTitles[k], value: String(v.dropFirst(2)))
          }
        }
        if let v = info["firmware"] { LabeledContent("固件版本", value: v) }
        if let v = info["radio"] { LabeledContent("无线模块", value: v) }
        if let v = info["cloud"] { LabeledContent("云连接", value: v == "1" ? "已连接" : "未连接") }
        if let v = info["screen"].flatMap(Int.init) {
          LabeledContent("屏幕休眠", value: PowerOption.duration(v))
        }
        if let v = info["zone"].flatMap(Int.init), abs(v) <= 840 {
          LabeledContent(
            "时区",
            value: String(format: "UTC%@%02d:%02d", v < 0 ? "-" : "+", abs(v) / 60, abs(v) % 60))
        }
      }
    }
  }
}
