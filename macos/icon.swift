import AppKit

let out = CommandLine.arguments[1]
let side: CGFloat = 1024
let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 1024, pixelsHigh: 1024, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)

func rgb(_ hex: Int) -> NSColor {
    NSColor(deviceRed: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: 1)
}

func place(_ x: Double, _ y: Double) -> NSPoint {
    NSPoint(x: side / 2 + CGFloat(x) * 330, y: side / 2 - CGFloat(y) * 330 - 10)
}

let tile = NSBezierPath(roundedRect: NSRect(x: 100, y: 100, width: 824, height: 824), xRadius: 185, yRadius: 185)
NSGradient(starting: rgb(0x3a0b14), ending: rgb(0x0a0708))!.draw(in: tile, angle: -90)

let drop = NSBezierPath()
for k in 0..<240 {
    let t = Double(k) / 240 * 2 * Double.pi
    let up = (1 + cos(t)) * 0.5
    let p = place(sin(t) * 0.68 * (1 - up * up * 0.72), 0.24 - cos(t) * 0.68 - up * up * up * 0.5)
    if k == 0 { drop.move(to: p) } else { drop.line(to: p) }
}
drop.close()
NSGradient(starting: rgb(0xff3b52), ending: rgb(0x9a0c22))!.draw(in: drop, angle: -90)

let mark = NSBezierPath()
mark.move(to: place(-0.13, 0.02))
mark.line(to: place(-0.13, 0.46))
mark.line(to: place(0.25, 0.24))
mark.close()
mark.lineJoinStyle = .round
mark.lineWidth = 22
NSColor.white.set()
mark.fill()
mark.stroke()

try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
