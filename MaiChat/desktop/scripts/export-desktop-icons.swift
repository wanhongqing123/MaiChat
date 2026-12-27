// 用同一份应用图标导出桌面资源。只在 macOS 维护图标时运行，Windows 构建直接用提交的 ICO。
// 在仓库根目录运行 swift MaiChat/desktop/scripts/export-desktop-icons.swift
import AppKit
import Foundation

let repo = URL(fileURLWithPath: FileManager.default.currentDirectoryPath)
let source = repo.appendingPathComponent("MaiChat/ios/MaiChat/MaiChat/Assets.xcassets/MaiZuoIcon.appiconset/AppIcon.png")
let resources = repo.appendingPathComponent("MaiChat/desktop/resources")
let original = try Data(contentsOf: source)
guard let image = NSImage(data: original), let rep = image.representations.first,
      rep.pixelsWide == 1024, rep.pixelsHigh == 1024 else {
    fatalError("Expected the 1024 x 1024 application icon")
}

// iOS 桌面自动裁圆角；桌面资源需自带透明边角，Mac Dock 另留系统图标边距。
func png(_ pixels: Int, dock: Bool = false) throws -> Data {
    let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: pixels, pixelsHigh: pixels,
        bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
        colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    let context = NSGraphicsContext(bitmapImageRep: bitmap)!
    NSGraphicsContext.saveGraphicsState()
    defer { NSGraphicsContext.restoreGraphicsState() }
    NSGraphicsContext.current = context
    context.imageInterpolation = .high
    let canvas = CGRect(x: 0, y: 0, width: pixels, height: pixels)
    context.cgContext.clear(canvas)
    let inset = dock ? (CGFloat(pixels) * 100 / 1024).rounded() : 0
    let box = canvas.insetBy(dx: inset, dy: inset)
    let radius = box.width * 0.225
    let mask = NSBezierPath(roundedRect: box, xRadius: radius, yRadius: radius)
    if dock {
        NSGraphicsContext.saveGraphicsState()
        let shadow = NSShadow()
        shadow.shadowColor = NSColor.black.withAlphaComponent(0.22)
        shadow.shadowOffset = NSSize(width: 0, height: -box.width * 0.018)
        shadow.shadowBlurRadius = box.width * 0.035
        shadow.set()
        NSColor.white.setFill()
        mask.fill()
        NSGraphicsContext.restoreGraphicsState()
    }
    mask.addClip()
    image.draw(in: box, from: .zero, operation: .sourceOver, fraction: 1)
    guard let result = bitmap.representation(using: .png, properties: [:]) else {
        throw CocoaError(.fileWriteUnknown)
    }
    return result
}

let temporary = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
let iconset = temporary.appendingPathComponent("AppIcon.iconset")
try FileManager.default.createDirectory(at: iconset, withIntermediateDirectories: true)
defer { try? FileManager.default.removeItem(at: temporary) }
for size in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let file = "icon_\(size)x\(size)" + (scale == 2 ? "@2x" : "") + ".png"
        try png(size * scale, dock: true).write(to: iconset.appendingPathComponent(file))
    }
}
let tool = Process()
tool.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
tool.arguments = ["-c", "icns", iconset.path]
try tool.run()
tool.waitUntilExit()
guard tool.terminationStatus == 0 else { fatalError("iconutil failed") }

// Windows Vista 起支持 PNG 图层。ICO 目录使用小端，256 像素用 0 表示。
let sizes = [16, 24, 32, 48, 64, 128, 256]
var directory = Data([0, 0, 1, 0, UInt8(sizes.count), 0])
var payload = Data()
for size in sizes {
    let bytes = try png(size)
    let dim = UInt8(truncatingIfNeeded: size)
    directory.append(contentsOf: [dim, dim, 0, 0, 1, 0, 32, 0])
    for n in [bytes.count, 6 + 16 * sizes.count + payload.count] {
        withUnsafeBytes(of: UInt32(n).littleEndian) { directory.append(contentsOf: $0) }
    }
    payload.append(bytes)
}
try (directory + payload).write(to: resources.appendingPathComponent("windows/AppIcon.ico"), options: .atomic)
try Data(contentsOf: temporary.appendingPathComponent("AppIcon.icns")).write(
    to: resources.appendingPathComponent("macos/AppIcon.icns"), options: .atomic)
try png(1024).write(to: resources.appendingPathComponent("macos/AppIcon-1024.png"), options: .atomic)
