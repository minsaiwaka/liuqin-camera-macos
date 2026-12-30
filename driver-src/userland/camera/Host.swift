// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import AVFoundation
import SystemExtensions
import IOKit

final class CameraManager: NSObject, NSApplicationDelegate, OSSystemExtensionRequestDelegate {
    private let extID = "org.liuqin.camera.extension"
    private var window: NSWindow!
    private let state = NSTextField(wrappingLabelWithString: "")
    private let detail = NSTextField(wrappingLabelWithString: "")
    private lazy var enable = NSButton(title: "启用扩展", target: self, action: #selector(activate))
    private lazy var disable = NSButton(title: "停用扩展", target: self, action: #selector(deactivate))
    private lazy var reload = NSButton(title: "刷新", target: self, action: #selector(refresh))
    private var pending: OSSystemExtensionRequest?
    private var enabling = false
    private var inventoryEpoch: UInt64 = 0
    private let lenses = [
        ("A8475600-6D43-4B2A-8201-000000000001", "前置摄像头"),
        ("A8475600-6D43-4B2A-8201-000000000002", "后置摄像头")
    ]

    func applicationDidFinishLaunching(_ notification: Notification) {
        let rect = NSRect(x: 0, y: 0, width: 506, height: 226)
        window = NSWindow(contentRect: rect, styleMask: [.titled,.closable,.miniaturizable],
                          backing: .buffered, defer: false)
        window.title = "小米平板摄像头"
        window.isReleasedWhenClosed = false
        state.font = .systemFont(ofSize: 18, weight: .semibold)
        detail.textColor = .secondaryLabelColor
        detail.isSelectable = true
        state.frame = NSRect(x: 26, y: 147, width: 458, height: 52)
        detail.frame = NSRect(x: 26, y: 65, width: 456, height: 78)
        reload.frame = NSRect(x: 20, y: 20, width: 90, height: 34)
        disable.frame = NSRect(x: 241, y: 20, width: 118, height: 34)
        enable.frame = NSRect(x: 364, y: 20, width: 118, height: 34)
        for view in [state, detail, reload, disable, enable] as [NSView] {
            window.contentView?.addSubview(view)
        }
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate()
        refresh()
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    private func available() -> Bool {
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("LiuqinCamera"))
        guard service != IO_OBJECT_NULL else { return false }
        IOObjectRelease(service)
        return true
    }
    @objc private func refresh() {
        guard pending == nil else { return }
        inventoryEpoch &+= 1
        let epoch = inventoryEpoch
        let installed = Bundle.main.bundleURL.deletingLastPathComponent().standardizedFileURL.path == "/Applications"
        let ready = available()
        reload.isEnabled = true
        enable.isEnabled = installed && ready
        disable.isEnabled = installed
        guard installed else {
            state.stringValue = "请将应用移至「应用程序」"
            detail.stringValue = "移动后重新打开「小米平板摄像头」。"
            return
        }
        guard ready else {
            state.stringValue = "未检测到摄像头驱动"
            detail.stringValue = ""
            return
        }
        state.stringValue = "正在检查摄像头…"
        detail.stringValue = ""
        // Query AVFoundation without constructing a capture input or session.
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let discovery = AVCaptureDevice.DiscoverySession(
                deviceTypes: [.builtInWideAngleCamera, .external],
                mediaType: .video, position: .unspecified)
            let ids = Set(discovery.devices.filter { $0.isConnected }.map { $0.uniqueID.uppercased() })
            DispatchQueue.main.async { [weak self] in
                guard let self, epoch == self.inventoryEpoch, self.pending == nil else { return }
                let count = self.lenses.filter { ids.contains($0.0) }.count
                self.state.stringValue = count == 0 ? "系统尚未列出摄像头" : "系统已识别 \(count) 个摄像头"
                self.detail.stringValue = self.lenses.map { lens in
                    lens.1 + (ids.contains(lens.0) ? "　已识别" : "　未检测到")
                }.joined(separator: "\n")
            }
        }
    }
    @objc private func activate() {
        guard available() else { refresh(); return }
        send(.activationRequest(forExtensionWithIdentifier: extID, queue: .main), active: true)
    }
    @objc private func deactivate() {
        send(.deactivationRequest(forExtensionWithIdentifier: extID, queue: .main), active: false)
    }
    private func send(_ req: OSSystemExtensionRequest, active: Bool) {
        guard pending == nil else { return }
        pending = req
        enabling = active
        req.delegate = self
        reload.isEnabled = false
        enable.isEnabled = false
        disable.isEnabled = false
        state.stringValue = active ? "正在启用扩展…" : "正在停用扩展…"
        detail.stringValue = ""
        OSSystemExtensionManager.shared.submitRequest(req)
    }
    func requestNeedsUserApproval(_ request: OSSystemExtensionRequest) {
        guard pending === request else { return }
        state.stringValue = "等待系统授权"
        detail.stringValue = "请在「系统设置」中确认摄像头扩展请求。"
    }
    func request(_ request: OSSystemExtensionRequest,
                 actionForReplacingExtension old: OSSystemExtensionProperties,
                 withExtension new: OSSystemExtensionProperties) -> OSSystemExtensionRequest.ReplacementAction {
        guard pending === request, enabling, old.bundleIdentifier == extID, new.bundleIdentifier == extID,
              new.bundleVersion.compare(old.bundleVersion, options: .numeric) == .orderedDescending else { return .cancel }
        let box = NSAlert()
        box.messageText = "更新摄像头扩展？"
        box.informativeText = "版本 \(old.bundleShortVersion) → \(new.bundleShortVersion)"
        box.addButton(withTitle: "更新")
        box.addButton(withTitle: "取消")
        return box.runModal() == .alertFirstButtonReturn ? .replace : .cancel
    }
    func request(_ request: OSSystemExtensionRequest, didFinishWithResult result: OSSystemExtensionRequest.Result) {
        guard pending === request else { return }
        pending = nil
        refresh()
        inventoryEpoch &+= 1
        switch result {
        case .completed:
            state.stringValue = enabling ? "已启用扩展" : "已停用扩展"
            detail.stringValue = enabling ? "正在检查摄像头…" : ""
            let epoch = inventoryEpoch
            if enabling {
                DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
                    guard let self, epoch == self.inventoryEpoch else { return }
                    self.refresh()
                }
            }
        case .willCompleteAfterReboot:
            state.stringValue = "下次启动系统后生效"
            detail.stringValue = ""
        @unknown default: state.stringValue = "请检查系统扩展状态"
        }
    }
    func request(_ request: OSSystemExtensionRequest, didFailWithError error: Error) {
        guard pending === request else { return }
        pending = nil
        refresh()
        inventoryEpoch &+= 1
        state.stringValue = "系统未完成请求"
        detail.stringValue = error.localizedDescription
    }
}
let application = NSApplication.shared
let manager = CameraManager()
application.delegate = manager
application.setActivationPolicy(.regular)
application.run()
