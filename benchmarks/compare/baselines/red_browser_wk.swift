import Cocoa
import WebKit

let startTime = Date()

final class AppDelegate: NSObject, NSApplicationDelegate, WKNavigationDelegate {
    var window: NSWindow!
    var webView: WKWebView!

    func applicationDidFinishLaunching(_ notification: Notification) {
        let rect = NSRect(x: 120, y: 120, width: 960, height: 600)
        window = NSWindow(contentRect: rect, styleMask: [.titled, .closable, .resizable],
                          backing: .buffered, defer: false)
        window.title = "red-browser-swift-baseline - WKWebView"
        window.center()
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        webView = WKWebView(frame: rect, configuration: config)
        webView.navigationDelegate = self
        window.contentView = webView
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        if CommandLine.arguments.count > 1, let url = URL(string: CommandLine.arguments[1]) {
            webView.load(URLRequest(url: url))
        } else {
            webView.loadHTMLString("<html><body><h1>baseline</h1></body></html>", baseURL: nil)
        }
        let ms = Date().timeIntervalSince(startTime) * 1000.0
        let readyURL = URL(fileURLWithPath: "/tmp/red_browser_wk_ready")
        try? String(format: "READY %.1f", ms).write(to: readyURL, atomically: true, encoding: .utf8)
    }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
