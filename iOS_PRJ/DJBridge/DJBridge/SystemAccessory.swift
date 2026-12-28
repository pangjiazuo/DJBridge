import AccessorySetupKit
import CoreBluetooth
import SwiftUI
import UIKit

@available(iOS 26.0, *)
@MainActor
private final class SystemAccessory: ObservableObject {
  @Published var waiting = false
  @Published var registered = false
  @Published var error: String?
  private let session = ASAccessorySession()
  private var started = false
  private var ready = false
  private var target: UUID?
  private var pending = false
  func start(_ id: UUID?, request: Bool = false) {
    guard let id else { return }
    target = id
    if request {
      pending = true
      waiting = true
      error = nil
    }
    guard !started else {
      if ready { update() }
      return
    }
    started = true
    session.activate(on: .main) { [weak self] event in
      Task { @MainActor in
        guard let self else { return }
        switch event.eventType {
        case .activated:
          self.ready = true
          self.update()
        case .accessoryAdded, .accessoryChanged, .accessoryRemoved: self.update()
        case .pickerDidDismiss:
          self.waiting = false
          self.update()
        case .invalidated:
          self.waiting = false
          self.error = "系统配件服务不可用"
        default: break
        }
      }
    }
  }
  private func update() {
    guard let target else { return }
    registered = session.accessories.contains { $0.bluetoothIdentifier == target }
    if registered {
      pending = false
      waiting = false
      error = nil
      return
    }
    guard pending else { return }
    pending = false
    let descriptor = ASDiscoveryDescriptor()
    descriptor.bluetoothServiceUUID = CBUUID(string: "C3590211-3924-41FD-B8B1-7A421E08A001")
    guard let symbol = UIImage(systemName: "antenna.radiowaves.left.and.right") else {
      waiting = false
      return
    }
    let image = UIGraphicsImageRenderer(size: CGSize(width: 160, height: 160)).image { _ in
      symbol.withTintColor(.systemBlue, renderingMode: .alwaysOriginal).draw(
        in: CGRect(x: 15, y: 23, width: 130, height: 114))
    }
    let item = ASMigrationDisplayItem(name: "DJBridge", productImage: image, descriptor: descriptor)
    item.peripheralIdentifier = target
    session.showPicker(for: [item]) { [weak self] error in
      Task { @MainActor in
        guard let self else { return }
        self.waiting = false
        self.update()
        if error != nil && !self.registered { self.error = "未添加配件，请在 DJBridge 附近重试。" }
      }
    }
  }
}
@available(iOS 26.0, *)
struct SystemAccessoryRow: View {
  @ObservedObject var bridge: Bridge
  @StateObject private var accessory = SystemAccessory()
  var body: some View {
    Group {
      if accessory.registered {
        LabeledContent("系统配件", value: "已添加")
      } else {
        Button("添加为系统配件") { accessory.start(bridge.setupID, request: true) }
          .disabled(bridge.setupID == nil || bridge.simulated || accessory.waiting)
        if let error = accessory.error { Text(error).foregroundStyle(.secondary).font(.footnote) }
      }
    }
    .task(id: bridge.setupID) { if !bridge.simulated { accessory.start(bridge.setupID) } }
  }
}
