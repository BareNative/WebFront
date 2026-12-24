// swift-tools-version:5.9
// A Swift Package target that uses the generated WebFront Swift Package, as an application's own target would (RunIosConsumer.sh copies it
// next to the generated package). The definitions a WebFront target needs are the consumer's to set: a SwiftPM target cannot give them on.
import PackageDescription

let package = Package(
    name: "SwiftConsumer",
    platforms: [.iOS("16.4")],
    products: [
        .library(name: "SwiftConsumer", targets: ["SwiftConsumer"]),
    ],
    dependencies: [
        .package(path: "../WebFrontSwiftPackage"),
    ],
    targets: [
        .target(
            name: "SwiftConsumer",
            dependencies: [.product(name: "WebFront", package: "WebFrontSwiftPackage")],
            path: "Sources/SwiftConsumer",
            publicHeadersPath: "include",
            cxxSettings: [
                .define("STDNET_USE_STDEXEC", to: "1"),
                .define("WEBFRONT_EMBED_UIKIT"),
                .unsafeFlags(["-fblocks"]),
            ],
            linkerSettings: [
                .linkedFramework("UIKit"),
                .linkedFramework("WebKit"),
            ]
        ),
    ],
    cxxLanguageStandard: .cxx2b
)
