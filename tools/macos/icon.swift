import AppKit

let art = CommandLine.arguments[1], out = CommandLine.arguments[2]
let layers = ["ic_launcher_background.png", "ic_launcher_foreground.png"].map { NSBitmapImageRep(data: try! Data(contentsOf: URL(fileURLWithPath: art + "/" + $0)))!.cgImage! }
let shown = 683.0 / Double(layers[0].width)

for (name, side) in [16, 32, 128, 256, 512].flatMap({ [("icon_\($0)x\($0)", $0), ("icon_\($0)x\($0)@2x", $0 * 2)] }) {
    let size = Double(side), box = CGRect(x: size * 100 / 1024, y: size * 100 / 1024, width: size * 824 / 1024, height: size * 824 / 1024)
    let c = CGContext(data: nil, width: side, height: side, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    c.interpolationQuality = .high
    c.addPath(CGPath(roundedRect: box, cornerWidth: size * 185 / 1024, cornerHeight: size * 185 / 1024, transform: nil))
    c.clip()
    let whole = box.width / shown, at = box.minX - (whole - box.width) / 2
    for l in layers { c.draw(l, in: CGRect(x: at, y: at, width: whole, height: whole)) }
    try! NSBitmapImageRep(cgImage: c.makeImage()!).representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out + "/" + name + ".png"))
}
