import SwiftUI

struct AutomationList: View {
  @ObservedObject var bridge: Bridge
  var goHome: () -> Void
  @State private var editing: Routine?
  @State private var removing: Routine?
  private func add() {
    guard let p = outputs.first else { return }
    editing = Routine(type: p.type, seq: p.index)
  }
  private var outputs: [ActionTarget] { bridge.actionTargets }
  var body: some View {
    List {
      if !bridge.stationConnected {
        Section {
          Button("前往首页连接电源", action: goHome)
        }
        if !bridge.cachedRules.isEmpty {
          Section("上次连接") {
            ForEach(bridge.cachedRules) { item in
              LabeledContent(item.summary, value: item.action)
            }
          }
        }
      } else {
        Section {
          if bridge.rules.isEmpty {
            if bridge.changingPlan || bridge.phase == .loading {
              ProgressView()
            } else if outputs.isEmpty {
              Text("暂无可用动作").foregroundStyle(.secondary)
            } else {
              Text("暂无自动化").foregroundStyle(.secondary)
            }
          }
          ForEach(bridge.rules) { item in
            HStack {
              Button {
                editing = item
              } label: {
                VStack(alignment: .leading, spacing: 4) {
                  Text(item.summary)
                  Text(item.action).foregroundStyle(.secondary).font(.subheadline)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
              }.buttonStyle(.plain)
              Toggle(
                item.enabled ? "已启用" : "已停用",
                isOn: Binding(
                  get: { item.enabled },
                  set: { value in
                    var copy = bridge.rules
                    if let i = copy.firstIndex(where: { $0.id == item.id }) {
                      copy[i].enabled = value
                      bridge.replaceRules(copy)
                    }
                  })
              ).labelsHidden().fixedSize().disabled(item.draft)
            }
            .disabled(!bridge.canEdit || !bridge.v5)
            .swipeActions { Button("删除", role: .destructive) { removing = item } }
          }
        }
        if !bridge.v5 {
          Text("请更新 DJBridge 固件").foregroundStyle(.secondary)
        } else if bridge.rules.contains(where: { $0.enabled && $0.trigger == 0 })
          && bridge.clockSource == 0
        {
          Button("同步时间") { bridge.syncTime() }
        }
        if !bridge.ruleStatus.isEmpty {
          Section {
            if bridge.v5 && bridge.needsSync {
              Button("同步到 DJBridge") { bridge.replaceRules(bridge.rules) }.disabled(!bridge.canEdit)
            }
          } footer: {
            Text(bridge.ruleStatus)
          }
        }
      }
    }
    .navigationTitle("自动化")
    .navigationBarTitleDisplayMode(.large)
    .toolbar {
      ToolbarItem(placement: .topBarTrailing) {
        Button(action: add) { Image(systemName: "plus") }.accessibilityLabel("添加自动化")
          .disabled(!bridge.v5 || !bridge.canEdit || outputs.isEmpty || bridge.rules.count >= 6)
      }
    }
    #if targetEnvironment(simulator) && DEBUG
      .task {
        if ProcessInfo.processInfo.arguments.contains("--preview-editor") {
          editing = bridge.rules.first
        }
      }
    #endif
    .sheet(item: $editing) { item in
      AutomationEdit(bridge: bridge, item: item)
    }
    .alert(
      "删除自动化？", isPresented: Binding(get: { removing != nil }, set: { if !$0 { removing = nil } }),
      presenting: removing
    ) { item in
      Button("取消", role: .cancel) {}
      Button("删除", role: .destructive) {
        bridge.replaceRules(bridge.rules.filter { $0.id != item.id })
      }
    }
    .onChange(of: bridge.stationConnected) { _, connected in
      if !connected {
        editing = nil
        removing = nil
      }
    }
  }
}

private struct AutomationEdit: View {
  @ObservedObject var bridge: Bridge
  @Environment(\.dismiss) private var dismiss
  @State private var rule: Routine
  @State private var conflict = false
  init(bridge: Bridge, item: Routine) {
    self.bridge = bridge
    var copy = item
    if item.draft { copy.enabled = true }
    _rule = State(initialValue: copy)
  }
  private var isNew: Bool { !bridge.rules.contains(where: { $0.id == rule.id }) }
  private var outputs: [ActionTarget] { bridge.actionTargets }
  private var proposal: [Routine] {
    var value = bridge.rules
    if let i = value.firstIndex(where: { $0.id == rule.id }) {
      value[i] = rule
    } else {
      value.append(rule)
    }
    return value
  }
  private var time: Binding<Date> {
    Binding(
      get: {
        Calendar.current.date(from: DateComponents(hour: rule.value / 60, minute: rule.value % 60))
          ?? Date()
      },
      set: {
        let c = Calendar.current.dateComponents([.hour, .minute], from: $0)
        rule.value = (c.hour ?? 0) * 60 + (c.minute ?? 0)
      })
  }
  var body: some View {
    NavigationStack {
      Form {
        Section {
          Picker("条件", selection: $rule.trigger) {
            ForEach(bridge.triggers, id: \.self) {
              i in
              Text(Routine.conditions[i]).tag(i)
            }
          }.onChange(of: rule.trigger) { old, new in
            if [11, 12].contains(old) != [11, 12].contains(new) || new < 10 { rule.ssid = "" }
            rule.value = new >= 7 ? 0 : new == 0 ? 480 : new <= 2 ? 20 : 100
            rule.days = 127
          }
          if rule.trigger == 0 {
            DatePicker("时间", selection: time, displayedComponents: .hourAndMinute)
            NavigationLink("重复") {
              List(0..<7, id: \.self) { day in
                Toggle(
                  ["星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"][day],
                  isOn: Binding(
                    get: { rule.days & (1 << day) != 0 },
                    set: { if $0 { rule.days |= 1 << day } else { rule.days &= ~(1 << day) } }))
              }.navigationTitle("重复")
            }
          } else if rule.trigger <= 2 {
            Picker("电量", selection: $rule.value) {
              ForEach(0...100, id: \.self) { pct in Text("\(pct)%").tag(pct) }
            }.labelsHidden().pickerStyle(.wheel).frame(height: 150)
          } else if rule.named {
            TextField(rule.bluetooth ? "蓝牙广播名称" : "Wi-Fi 名称", text: $rule.ssid)
              .autocorrectionDisabled()
              .textInputAutocapitalization(.never)
              .submitLabel(.done)
            if bridge.v8 {
              NavigationLink("从附近选择") {
                NearbyNames(
                  bridge: bridge, kind: rule.bluetooth ? .bluetooth : .wifi, selection: $rule.ssid)
              }
            }
          } else if rule.trigger < 7 {
            LabeledContent("功率 (W)") {
              TextField("0", value: $rule.value, format: .number.grouping(.never))
                .multilineTextAlignment(.trailing).keyboardType(.numberPad)
            }
          }
        } header: {
          Text("如果")
        } footer: {
          if (1...6).contains(rule.trigger) { Text("越过阈值时执行一次。") }
          if rule.named {
            if !rule.ssid.isEmpty && !rule.validName {
              Text("名称最长 32 字节。")
            } else if !rule.bluetooth {
              Text("仅限 2.4 GHz，无需密码。")
            }
            if rule.trigger == 12 || rule.trigger == 13 { Text("发现后连续两次未检测到时执行。") }
          }
        }
        Section("就执行") {
          Picker(
            "动作",
            selection: Binding(
              get: { rule.portID },
              set: { value in
                if let p = outputs.first(where: { $0.id == value }) {
                  rule.type = p.type
                  rule.seq = p.index
                }
              })
          ) {
            if !outputs.contains(where: { $0.id == rule.portID }) { Text("不可用").tag(rule.portID) }
            ForEach(outputs) { target in Text(target.title).tag(target.id) }
          }
          Picker("状态", selection: $rule.on) {
            Text("关闭").tag(false)
            Text("开启").tag(true)
          }
        }
        Section { Toggle("启用", isOn: $rule.enabled) }
      }
      .navigationTitle(isNew ? "添加自动化" : "编辑自动化")
      .navigationBarTitleDisplayMode(.inline)
      .toolbar {
        ToolbarItem(placement: .cancellationAction) { Button("取消") { dismiss() } }
        ToolbarItem(placement: .confirmationAction) {
          Button("保存") {
            guard Routine.valid(proposal) else {
              conflict = true
              return
            }
            bridge.replaceRules(proposal)
            dismiss()
          }.disabled(
            !bridge.canEdit || rule.draft || !rule.validName || rule.days == 0
              || !(0...20000).contains(rule.value)
              || !outputs.contains(where: { $0.id == rule.portID }))
        }
      }
      .alert("已有相同条件的动作。", isPresented: $conflict) { Button("好", role: .cancel) {} }
      .onChange(of: bridge.stationConnected) { _, connected in if !connected { dismiss() } }
    }
  }
}
