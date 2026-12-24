// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// A SwiftUI application that shows a WebFront page: the code docs/IOS.md gives, run on the simulator by RunIosSwiftUI.sh.
import SwiftUI
import UIKit

/// Tells the test when the view is really on screen, the first time and once SwiftUI put it back.
final class PageController: UIViewController {
    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        webfront_view_appeared()
    }
}

/// The controller of the page, one for the life of the application: SwiftUI takes its view away and puts it back, the page stays.
@MainActor
final class WebFrontPage: ObservableObject {
    static let shared = WebFrontPage()
    let controller: UIViewController = PageController()
    @Published var shown = true

    private init() {
        // attachTo(controller) and show() in C++ (Host.cpp); the function lets the test hide the view and show it again.
        webfront_start(Unmanaged.passUnretained(controller).toOpaque(), toggleView)
    }
}

/// Called by C++ from a thread of its own.
private func toggleView() {
    DispatchQueue.main.async { WebFrontPage.shared.shown.toggle() }
}

struct WebFrontView: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> UIViewController { WebFrontPage.shared.controller }
    func updateUIViewController(_ controller: UIViewController, context: Context) {}
    static func dismantleUIViewController(_ controller: UIViewController, coordinator: ()) { webfront_view_removed() }
}

@main
struct WebFrontSwiftUIApp: App {
    @StateObject private var page = WebFrontPage.shared

    var body: some Scene {
        WindowGroup {
            VStack {
                Text("SwiftUI")
                if page.shown { WebFrontView() }
            }
        }
    }
}
