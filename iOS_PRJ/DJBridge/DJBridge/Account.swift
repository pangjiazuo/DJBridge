import Foundation
import SwiftUI

struct OwnedStation: Decodable, Identifiable {
  let label: String
  let suffix: String
  let value: String
  let id = UUID()
  enum CodingKeys: String, CodingKey { case label, suffix, value }
}

private final class FixedDestination: NSObject, URLSessionTaskDelegate {
  func urlSession(
    _ session: URLSession, task: URLSessionTask,
    willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest,
    completionHandler: @escaping (URLRequest?) -> Void
  ) { completionHandler(nil) }
}

private struct Step: Decodable {
  let kind: String
  let image: Data?
  let devices: [OwnedStation]?
  let headers: [String: String]?
  let url: URL?
  let body: String?
}

private enum ClientError: Error { case invalid, network }

// Only the fixed community client in the signed application can issue requests.
// Credentials never enter the event log, cookies, caches or user defaults.
private actor AccountClient {
  private let id = UUID().uuidString
  private let session: URLSession
  private var closed = false
  init() {
    let configuration = URLSessionConfiguration.ephemeral
    configuration.httpShouldSetCookies = false
    configuration.httpCookieStorage = nil
    configuration.urlCredentialStorage = nil
    configuration.urlCache = nil
    configuration.timeoutIntervalForRequest = 16
    configuration.timeoutIntervalForResource = 25
    session = URLSession(
      configuration: configuration, delegate: FixedDestination(), delegateQueue: nil)
  }
  private func step(_ data: [String: Any]) throws -> Step {
    var payload = data
    payload["sid"] = id
    let input = try JSONSerialization.data(withJSONObject: payload)
    guard let output = PBStep(input) else { throw ClientError.invalid }
    return try JSONDecoder().decode(Step.self, from: output)
  }
  private func exchange(_ next: Step) async throws -> Data {
    guard let url = next.url, let host = url.host, url.scheme == "https",
      url.user == nil, url.password == nil, url.port == nil, url.fragment == nil,
      let headers = next.headers
    else { throw ClientError.invalid }
    let accounts = "/apis/apprest/v1/"
    let devices = ["home-api.djigate.com", "home-api-vg.djigate.com", "home-api-hz.djigate.com"]
    if host == "account.dji.com" {
      let actions = next.body == nil ? ["vcode"] : ["validate_captcha", "user_login"]
      guard actions.contains(where: { url.path == accounts + $0 }) else {
        throw ClientError.invalid
      }
    } else {
      guard devices.contains(host), url.path == "/app/api/v1/users/devices/list",
        next.body == nil, url.query == nil
      else { throw ClientError.invalid }
    }
    var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
    request.allHTTPHeaderFields = headers
    if let body = next.body {
      request.httpMethod = "POST"
      request.httpBody = Data(body.utf8)
    }
    let (data, response) = try await session.data(for: request)
    guard let http = response as? HTTPURLResponse, http.statusCode == 200,
      http.url == url, !data.isEmpty, data.count <= 2_000_000
    else { throw ClientError.network }
    return data
  }
  func perform(_ fields: [String: String]) async throws -> Step {
    guard !closed else { throw CancellationError() }
    do {
      var next = try step(fields)
      for _ in 0..<7 {
        try Task.checkCancellation()
        guard !closed else { throw CancellationError() }
        if next.kind != "http" { return next }
        let result: Data?
        do { result = try await exchange(next) } catch ClientError.invalid {
          throw ClientError.invalid
        } catch { result = nil }
        try Task.checkCancellation()
        guard !closed else { throw CancellationError() }
        next = try step([
          "action": "response", "ok": result != nil,
          "response": result?.base64EncodedString() ?? "",
        ])
      }
      throw ClientError.invalid
    } catch {
      _ = try? step(["action": "cancel"])
      throw error
    }
  }
  func close() {
    closed = true
    session.invalidateAndCancel()
    _ = try? step(["action": "cancel"])
  }
}

struct AccountSheet: View {
  @ObservedObject var bridge: Bridge
  @Environment(\.dismiss) private var dismiss
  @Environment(\.scenePhase) private var scene
  @State private var account = ""
  @State private var password = ""
  @State private var code = ""
  @State private var otp = ""
  @State private var second = false
  @State private var client = AccountClient()
  @State private var image: UIImage?
  @State private var stations = [OwnedStation]()
  @State private var problem = ""
  @State private var action = "image"
  @State private var busy = false
  @State private var revision = 0
  @State private var userAtOpen = ""
  @State private var selected: OwnedStation?
  @FocusState private var focus: Field?
  private enum Field { case account, password, image, extra }

  var body: some View {
    NavigationStack {
      Form {
        if stations.isEmpty {
          Section {
            TextField("邮箱或手机号", text: $account)
              .textContentType(.username).keyboardType(.emailAddress)
              .textInputAutocapitalization(.never).autocorrectionDisabled()
              .focused($focus, equals: .account)
              .disabled(second || (busy && action != "image"))
            SecureField("密码", text: $password)
              .textContentType(.password).focused($focus, equals: .password)
              .disabled(busy && action != "image")
            if second {
              TextField("邮箱验证码", text: $otp).textContentType(.oneTimeCode)
                .keyboardType(.numberPad).focused($focus, equals: .extra)
            } else if let image {
              HStack {
                TextField("图形验证码", text: $code)
                  .textInputAutocapitalization(.never).autocorrectionDisabled()
                  .keyboardType(.asciiCapable).focused($focus, equals: .image)
                Button {
                  run("image")
                } label: {
                  Image(uiImage: image).resizable().scaledToFit().frame(
                    maxWidth: 126, maxHeight: 48)
                }.buttonStyle(.borderless).accessibilityLabel("更换验证码").disabled(busy)
              }
            }
          } footer: {
            Text("通过社区客户端直连 DJI。密码和登录令牌不会保存。")
          }
          Section {
            if busy {
              HStack {
                Text(action == "image" ? "正在获取验证码…" : "正在登录…")
                Spacer()
                ProgressView()
              }
            } else if second || image != nil {
              Button(second ? "验证" : "登录") { run(second ? "verify" : "login") }
                .disabled(
                  account.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                    || password.isEmpty || (second ? otp.isEmpty : code.isEmpty))
              if second { Button("重新登录") { run("image") } }
            } else {
              Button("重新获取验证码") { run("image") }
            }
          } footer: {
            if !problem.isEmpty { Text(problem) }
          }
        } else {
          Section("选择已绑定的电源") {
            ForEach(stations) { item in
              Button {
                selected = item
              } label: {
                LabeledContent(
                  item.label.isEmpty ? "DJI Power" : item.label,
                  value: item.suffix.isEmpty ? "" : "尾号 " + item.suffix)
              }
            }
          }
        }
      }
      .scrollDismissesKeyboard(.interactively)
      .navigationTitle(stations.isEmpty ? "DJI 账号" : "电源")
      .navigationBarTitleDisplayMode(.inline)
      .toolbar {
        ToolbarItem(placement: .cancellationAction) { Button("取消") { dismiss() } }
      }
      .alert(
        bridge.supportsStore ? "验证并保存到 DJBridge？" : "验证并保存到本机？",
        isPresented: Binding(get: { selected != nil }, set: { if !$0 { selected = nil } }),
        presenting: selected
      ) { item in
        Button("取消", role: .cancel) {}
        Button("验证") {
          guard bridge.station == userAtOpen, bridge.phase == .key else {
            dismiss()
            return
          }
          bridge.authorize(item.value, save: true)
          dismiss()
        }
      } message: { item in
        Text(item.suffix.isEmpty ? item.label : item.label + " · " + item.suffix)
      }
      .privacySensitive()
      .opacity(scene == .background ? 0 : 1)
      .task(id: revision) { await request() }
      .onDisappear {
        account = ""
        password = ""
        otp = ""
        code = ""
        image = nil
        selected = nil
        stations = []
        let current = client
        Task { await current.close() }
      }
    }
  }
  private func run(_ operation: String) {
    guard !busy else { return }
    focus = nil
    busy = true
    action = operation
    revision += 1
  }
  @MainActor private func request() async {
    if userAtOpen.isEmpty { userAtOpen = bridge.station }
    busy = true
    defer { busy = false }
    problem = ""
    let op = action
    if op == "image" {
      second = false
      code = ""
      otp = ""
      image = nil
    }
    do {
      var fields = ["action": op]
      if op != "image" {
        fields["account"] = account.trimmingCharacters(in: .whitespacesAndNewlines)
        fields["password"] = password
        fields["captcha"] = code
        fields["otp"] = otp
      }
      let result = try await client.perform(fields)
      guard !Task.isCancelled, bridge.phase == .key, bridge.station == userAtOpen else { return }
      if op != "image" {
        image = nil
        code = ""
        otp = ""
        second = false
      }
      switch result.kind {
      case "image":
        guard let bytes = result.image, let picture = UIImage(data: bytes),
          picture.size.width <= 2048, picture.size.height <= 2048
        else { throw ClientError.network }
        image = picture
        bridge.log.record(.access, "已获取图形验证码")
      case "verify":
        second = true
        focus = .extra
        problem = op == "verify" ? "验证未通过，请核对验证码。" : "请填写 DJI 发送的验证码。"
      case "list":
        account = ""
        stations = (result.devices ?? []).filter { validCredential($0.value) }
        bridge.log.record(.access, "账号内可授权设备数", number: stations.count)
        if stations.isEmpty { problem = "未找到可授权电源，请确认 DJI Home 已绑定此设备。" }
      case "invalidImage": problem = "图形验证码有误，请重新获取。"
      case "limited": problem = "请求过于频繁，请稍后重试。"
      case "denied": problem = "登录未通过，请核对账号和密码。"
      default: throw ClientError.network
      }
      if op != "image" && !second { password = "" }
    } catch {
      guard !Task.isCancelled else { return }
      image = nil
      second = false
      password = ""
      otp = ""
      code = ""
      problem = op == "image" ? "无法获取验证码，请检查网络。" : "未能完成授权，请重试。"
      bridge.log.record(.access, "账号服务未完成请求")
    }
  }
}
