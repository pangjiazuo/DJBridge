import SwiftUI
import UIKit

struct LogsView: View {
  @ObservedObject var log: EventLog
  @Environment(\.dismiss) private var dismiss
  @State private var confirmClear = false
  @State private var shared: Export?
  @State private var failure = false
  private struct Export: Identifiable {
    let url: URL
    var id: URL { url }
  }
  var body: some View {
    NavigationStack {
      List {
        Section {
          Button("导出日志", systemImage: "square.and.arrow.up") {
            do { shared = Export(url: try log.export()) } catch { failure = true }
          }.disabled(log.entries.isEmpty)
        } footer: {
          if log.writeFailed { Text("日志暂未写入本机。") }
        }
        if log.entries.isEmpty {
          Text("暂无日志").foregroundStyle(.secondary)
        } else {
          Section("最近记录") {
            ForEach(log.entries.reversed()) { entry in
              VStack(alignment: .leading, spacing: 4) {
                Text(entry.text)
                HStack {
                  Text(entry.time, format: .dateTime.month().day().hour().minute().second())
                  Text(entry.area.rawValue)
                }.font(.caption).foregroundStyle(.secondary)
              }
            }
          }
        }
      }
      .navigationTitle("日志")
      .navigationBarTitleDisplayMode(.inline)
      .toolbar {
        ToolbarItem(placement: .cancellationAction) {
          Button("清除", role: .destructive) { confirmClear = true }.disabled(log.entries.isEmpty)
        }
        ToolbarItem(placement: .confirmationAction) { Button("完成") { dismiss() } }
      }
      .confirmationDialog("清除所有日志？", isPresented: $confirmClear, titleVisibility: .visible) {
        Button("清除日志", role: .destructive) { log.clear() }
        Button("取消", role: .cancel) {}
      }
      .alert("导出失败", isPresented: $failure) { Button("好", role: .cancel) {} }
      .sheet(item: $shared, onDismiss: { log.discardExport() }) { item in
        ActivitySheet(url: item.url)
      }
    }
  }
}

struct ActivitySheet: UIViewControllerRepresentable {
  let url: URL
  func makeUIViewController(context: Context) -> UIActivityViewController {
    UIActivityViewController(activityItems: [url], applicationActivities: nil)
  }
  func updateUIViewController(_ controller: UIActivityViewController, context: Context) {}
}
