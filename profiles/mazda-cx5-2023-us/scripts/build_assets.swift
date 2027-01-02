import Foundation
import CoreGraphics
import CoreText
import ImageIO
import AppKit

// Generates on-device binary assets for MIPS32 dongle:
//   1. build/v4_assets/mazda_assets_v4.bin — High-res premultiplied RGBA sprites + fixed UI labels
//   2. build/v4_assets/mazda_font_v4.bin   — Antialiased 4-bit glyph atlas (ASCII + Hiragana/Katakana + GB2312 L1 CJK)
//
// Optional CLI flags:
//   --ssid "Mazda-wireless"      Bluetooth / Wi-Fi label shown under the brand emblem
//   --logo "assets/mazda_clean.svg"
//   --lang zh                    On-car menu UI language: "zh" (default) or "en"
//   --no-cjk                     Omit GB2312 CJK glyphs from font atlas (CJK device names render as '?')
//   --out "build/v4_assets"      Output directory

var btSsid = "Mazda-wireless"
var logoRelPath = "assets/mazda_clean.svg"
var uiLang = "zh"
var includeCjk = true
var outRelDir = "build/v4_assets"

func requireArg(_ flag: String, at idx: Int) -> String {
    guard idx + 1 < CommandLine.arguments.count else {
        fatalError("Missing value for flag \(flag)")
    }
    return CommandLine.arguments[idx + 1]
}

var argIdx = 1
while argIdx < CommandLine.arguments.count {
    let a = CommandLine.arguments[argIdx]
    switch a {
    case "--ssid":
        btSsid = requireArg(a, at: argIdx); argIdx += 2
    case "--logo":
        logoRelPath = requireArg(a, at: argIdx); argIdx += 2
    case "--lang":
        uiLang = requireArg(a, at: argIdx).lowercased(); argIdx += 2
    case "--no-cjk":
        includeCjk = false; argIdx += 1
    case "--out":
        outRelDir = requireArg(a, at: argIdx); argIdx += 2
    default:
        fatalError("Unknown argument: \(a)")
    }
}
guard uiLang == "zh" || uiLang == "en" else {
    fatalError("Unsupported --lang '\(uiLang)' (supported: zh, en)")
}

let baseDir = FileManager.default.currentDirectoryPath
let outDir = outRelDir.hasPrefix("/") ? outRelDir : (baseDir + "/" + outRelDir)
try? FileManager.default.createDirectory(atPath: outDir, withIntermediateDirectories: true)

func loadCGImage(_ path: String) -> CGImage {
    let url = URL(fileURLWithPath: path)
    guard let src = CGImageSourceCreateWithURL(url as CFURL, nil),
          let img = CGImageSourceCreateImageAtIndex(src, 0, nil) else {
        fatalError("Failed to load image: \(path)")
    }
    return img
}

let cpIcon = loadCGImage(baseDir + "/assets/carplay_icon.png")
let aaIcon = loadCGImage(baseDir + "/assets/android_auto_icon.png")

func renderBrandEmblem(path: String, size: Int) -> CGImage {
    let data = try! Data(contentsOf: URL(fileURLWithPath: path))
    let nsImg = NSImage(data: data)!
    let rep = NSBitmapImageRep(
        bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size,
        bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
        colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0
    )!
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
    NSGraphicsContext.current?.imageInterpolation = .high
    nsImg.draw(in: NSRect(x: 0, y: 0, width: size, height: size), from: .zero, operation: .sourceOver, fraction: 1.0)
    NSGraphicsContext.restoreGraphicsState()
    return rep.cgImage!
}

let brandImg = renderBrandEmblem(path: baseDir + "/" + logoRelPath, size: 368)

func renderRGBA(w: Int, h: Int, draw: (CGContext) -> Void) -> [UInt8] {
    let cs = CGColorSpaceCreateDeviceRGB()
    var buf = [UInt8](repeating: 0, count: w * h * 4)
    buf.withUnsafeMutableBytes { ptr in
        let ctx = CGContext(
            data: ptr.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
            space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        )!
        ctx.interpolationQuality = .high
        ctx.setAllowsAntialiasing(true)
        ctx.setShouldAntialias(true)
        ctx.setAllowsFontSmoothing(true)
        ctx.setShouldSmoothFonts(true)
        ctx.translateBy(x: 0, y: CGFloat(h))
        ctx.scaleBy(x: 1, y: -1)
        draw(ctx)
    }
    return buf
}

func drawFlipped(_ ctx: CGContext, _ img: CGImage, rect: CGRect, alpha: CGFloat = 1.0) {
    ctx.saveGState()
    ctx.setAlpha(alpha)
    ctx.translateBy(x: rect.minX, y: rect.maxY)
    ctx.scaleBy(x: 1, y: -1)
    ctx.draw(img, in: CGRect(x: 0, y: 0, width: rect.width, height: rect.height))
    ctx.restoreGState()
}

func drawBluetoothTag(text: String, w: Int, h: Int, glyphAlpha: CGFloat, textAlpha: CGFloat, weight: NSFont.Weight) -> [UInt8] {
    return renderRGBA(w: w, h: h) { ctx in
        let font = NSFont.systemFont(ofSize: 15.0, weight: weight)
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font,
            .foregroundColor: NSColor(calibratedWhite: 1.0, alpha: textAlpha),
            .kern: 0.22
        ]
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: text, attributes: attrs))
        var asc: CGFloat = 0, desc: CGFloat = 0, lead: CGFloat = 0
        let tw = CGFloat(CTLineGetTypographicBounds(line, &asc, &desc, &lead))
        let totalW = 13.0 + 7.0 + tw
        let startX = (CGFloat(w) - totalW) / 2.0
        let cy = CGFloat(h) / 2.0

        let sx: CGFloat = 13.0 / 14.0
        let sy: CGFloat = 15.0 / 20.0
        let oy = cy - 7.5
        ctx.saveGState()
        ctx.setStrokeColor(red: 1, green: 1, blue: 1, alpha: glyphAlpha)
        ctx.setLineWidth(1.55)
        ctx.setLineCap(.round)
        ctx.setLineJoin(.round)
        ctx.beginPath()
        ctx.move(to: CGPoint(x: startX + 2.5 * sx, y: oy + 5.5 * sy))
        ctx.addLine(to: CGPoint(x: startX + 11.5 * sx, y: oy + 14.0 * sy))
        ctx.addLine(to: CGPoint(x: startX + 7.0 * sx, y: oy + 18.2 * sy))
        ctx.addLine(to: CGPoint(x: startX + 7.0 * sx, y: oy + 1.8 * sy))
        ctx.addLine(to: CGPoint(x: startX + 11.5 * sx, y: oy + 6.0 * sy))
        ctx.addLine(to: CGPoint(x: startX + 2.5 * sx, y: oy + 14.5 * sy))
        ctx.strokePath()
        ctx.restoreGState()

        ctx.saveGState()
        ctx.textMatrix = CGAffineTransform(scaleX: 1, y: -1)
        ctx.textPosition = CGPoint(x: startX + 20.0, y: cy + (asc - desc) * 0.48)
        CTLineDraw(line, ctx)
        ctx.restoreGState()
    }
}

func renderTextSprite(_ text: String, size: CGFloat, weight: NSFont.Weight, tracking: CGFloat, color: NSColor = .white) -> (Int, Int, [UInt8]) {
    let font = NSFont.systemFont(ofSize: size, weight: weight)
    let attrs: [NSAttributedString.Key: Any] = [
        .font: font,
        .foregroundColor: color,
        .kern: tracking
    ]
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: text, attributes: attrs))
    var asc: CGFloat = 0, desc: CGFloat = 0, lead: CGFloat = 0
    let tw = CGFloat(CTLineGetTypographicBounds(line, &asc, &desc, &lead))
    let w = max(4, Int(ceil(tw)) + 8)
    let h = max(4, Int(ceil(asc + desc)) + 8)
    let rgba = renderRGBA(w: w, h: h) { ctx in
        let cy = CGFloat(h) / 2.0
        ctx.textMatrix = CGAffineTransform(scaleX: 1, y: -1)
        ctx.textPosition = CGPoint(x: 4.0, y: cy + (asc - desc) * 0.48)
        CTLineDraw(line, ctx)
    }
    return (w, h, rgba)
}

func renderPlusSprite(size: Int) -> [UInt8] {
    return renderRGBA(w: size, h: size) { ctx in
        let c = CGFloat(size) / 2.0
        let r = c - 1.0
        ctx.setFillColor(red: 1, green: 1, blue: 1, alpha: 0.14)
        ctx.fillEllipse(in: CGRect(x: c - r, y: c - r, width: r * 2, height: r * 2))
        ctx.setStrokeColor(red: 1, green: 1, blue: 1, alpha: 0.92)
        ctx.setLineWidth(2.2)
        ctx.setLineCap(.round)
        let arm = r * 0.44
        ctx.beginPath()
        ctx.move(to: CGPoint(x: c - arm, y: c))
        ctx.addLine(to: CGPoint(x: c + arm, y: c))
        ctx.move(to: CGPoint(x: c, y: c - arm))
        ctx.addLine(to: CGPoint(x: c, y: c + arm))
        ctx.strokePath()
    }
}

// ==================== 1. Build mazda_assets_v4.bin ====================
var sprites: [(Int, Int, [UInt8])] = []
sprites.append((184, 184, renderRGBA(w: 184, h: 184) { drawFlipped($0, brandImg, rect: CGRect(x: 0, y: 0, width: 184, height: 184)) }))
sprites.append((200, 26, drawBluetoothTag(text: btSsid, w: 200, h: 26, glyphAlpha: 0.42, textAlpha: 0.46, weight: .regular)))
sprites.append((200, 26, drawBluetoothTag(text: btSsid, w: 200, h: 26, glyphAlpha: 0.82, textAlpha: 0.88, weight: .medium)))
sprites.append((48, 48, renderRGBA(w: 48, h: 48) { drawFlipped($0, cpIcon, rect: CGRect(x: 0, y: 0, width: 48, height: 48)) }))
sprites.append((42, 42, renderRGBA(w: 42, h: 42) { drawFlipped($0, cpIcon, rect: CGRect(x: 0, y: 0, width: 42, height: 42)) }))
sprites.append((46, 46, renderRGBA(w: 46, h: 46) { drawFlipped($0, aaIcon, rect: CGRect(x: 0, y: 0, width: 46, height: 46)) }))
sprites.append((40, 40, renderRGBA(w: 40, h: 40) { drawFlipped($0, aaIcon, rect: CGRect(x: 0, y: 0, width: 40, height: 40)) }))
sprites.append((38, 38, renderPlusSprite(size: 38)))
sprites.append((34, 34, renderPlusSprite(size: 34)))
let lblAddNew  = (uiLang == "en") ? "Connect Other Device" : "连接其他设备"
let lblPairing = (uiLang == "en") ? "Waiting for Pairing"  : "等待新设备配对"
let lblTimeout = (uiLang == "en") ? "Not Found"            : "未找到设备"
let lblDelete  = (uiLang == "en") ? "Press to Remove"      : "再按移除"

sprites.append(renderTextSprite(lblAddNew, size: 23.0, weight: .medium, tracking: -0.3))
sprites.append(renderTextSprite(lblPairing, size: 24.0, weight: .semibold, tracking: -0.3))
sprites.append(renderTextSprite(lblTimeout, size: 16.0, weight: .regular, tracking: 0.0))
sprites.append(renderTextSprite("CarPlay", size: 30.0, weight: .semibold, tracking: -0.7))
sprites.append(renderTextSprite("Android Auto", size: 30.0, weight: .semibold, tracking: -0.7))
sprites.append((60, 60, renderRGBA(w: 60, h: 60) { drawFlipped($0, cpIcon, rect: CGRect(x: 0, y: 0, width: 60, height: 60)) }))
sprites.append((56, 56, renderRGBA(w: 56, h: 56) { drawFlipped($0, aaIcon, rect: CGRect(x: 0, y: 0, width: 56, height: 56)) }))
sprites.append(renderTextSprite(lblDelete, size: 17.5, weight: .medium, tracking: 0.0, color: NSColor(calibratedRed: 1.0, green: 69.0/255.0, blue: 58.0/255.0, alpha: 1.0)))

var assetData = Data()
func appendU32(_ d: inout Data, _ v: UInt32) {
    var le = v.littleEndian
    withUnsafeBytes(of: &le) { d.append(contentsOf: $0) }
}
func appendU16(_ d: inout Data, _ v: UInt16) {
    var le = v.littleEndian
    withUnsafeBytes(of: &le) { d.append(contentsOf: $0) }
}
func appendI16(_ d: inout Data, _ v: Int16) {
    var le = v.littleEndian
    withUnsafeBytes(of: &le) { d.append(contentsOf: $0) }
}

assetData.append(contentsOf: [0x4D, 0x5A, 0x41, 0x53]) // MZAS
appendU32(&assetData, UInt32(sprites.count))
var curOff = UInt32(8 + sprites.count * 12)
for s in sprites {
    appendU32(&assetData, curOff)
    appendU16(&assetData, UInt16(s.0))
    appendU16(&assetData, UInt16(s.1))
    appendU32(&assetData, UInt32(s.2.count))
    curOff += UInt32(s.2.count)
}
for s in sprites {
    assetData.append(contentsOf: s.2)
}
let assetPath = outDir + "/mazda_assets_v4.bin"
try! assetData.write(to: URL(fileURLWithPath: assetPath))
print("Wrote \(assetPath): \(assetData.count) bytes (\(sprites.count) sprites, lang=\(uiLang), ssid=\(btSsid))")

// ==================== 2. Build mazda_font_v4.bin ====================
var cpSet = Set<UInt32>()
for c in 0x0020...0x007E { cpSet.insert(UInt32(c)) }
for c in [0x00A0, 0x00B7, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026] { cpSet.insert(UInt32(c)) }
for c in 0x3000...0x301F { cpSet.insert(UInt32(c)) }
for c in 0x3041...0x3096 { cpSet.insert(UInt32(c)) }
for c in 0x30A1...0x30FA { cpSet.insert(UInt32(c)) }
for c in 0xFF01...0xFF5E { cpSet.insert(UInt32(c)) }

if includeCjk {
    let gbEnc = String.Encoding(rawValue: CFStringConvertEncodingToNSStringEncoding(CFStringEncoding(CFStringEncodings.GB_18030_2000.rawValue)))
    for row in 0xB0...0xD7 {
        for col in 0xA1...0xFE {
            if row == 0xD7 && col >= 0xFA { continue }
            let bytes: [UInt8] = [UInt8(row), UInt8(col)]
            if let s = String(bytes: bytes, encoding: gbEnc), let scalar = s.unicodeScalars.first {
                cpSet.insert(scalar.value)
            }
        }
    }
}

let sortedCPs = cpSet.sorted()
let sysFont = NSFont.systemFont(ofSize: 25.0, weight: .semibold)
let attrsBase: [NSAttributedString.Key: Any] = [.font: sysFont, .foregroundColor: NSColor.white]

let boxW = 40, boxH = 40, baselineY = 30
let grayCS = CGColorSpaceCreateDeviceGray()
var tmpBuf = [UInt8](repeating: 0, count: boxW * boxH)

struct GlyphRec {
    var cp: UInt32
    var xoff: Int16
    var yoff: Int16
    var w: UInt8
    var h: UInt8
    var advance: UInt8
    var packed4: [UInt8]
}

var glyphs: [GlyphRec] = []
glyphs.reserveCapacity(sortedCPs.count)

for cp in sortedCPs {
    guard let scalar = UnicodeScalar(cp) else { continue }
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: String(scalar), attributes: attrsBase))
    let adv = max(1, min(60, Int(round(CTLineGetTypographicBounds(line, nil, nil, nil)))))

    for i in 0..<tmpBuf.count { tmpBuf[i] = 0 }
    tmpBuf.withUnsafeMutableBytes { ptr in
        let ctx = CGContext(
            data: ptr.baseAddress, width: boxW, height: boxH, bitsPerComponent: 8, bytesPerRow: boxW,
            space: grayCS, bitmapInfo: CGImageAlphaInfo.none.rawValue
        )!
        ctx.setAllowsAntialiasing(true)
        ctx.setShouldAntialias(true)
        ctx.setAllowsFontSmoothing(true)
        ctx.setShouldSmoothFonts(true)
        ctx.translateBy(x: 0, y: CGFloat(boxH))
        ctx.scaleBy(x: 1, y: -1)
        ctx.textMatrix = CGAffineTransform(scaleX: 1, y: -1)
        ctx.textPosition = CGPoint(x: 4.0, y: CGFloat(baselineY))
        CTLineDraw(line, ctx)
    }

    var minX = boxW, minY = boxH, maxX = -1, maxY = -1
    for y in 0..<boxH {
        let rowOff = y * boxW
        for x in 0..<boxW {
            if tmpBuf[rowOff + x] >= 8 {
                if x < minX { minX = x }
                if x > maxX { maxX = x }
                if y < minY { minY = y }
                if y > maxY { maxY = y }
            }
        }
    }

    if maxX < minX {
        glyphs.append(GlyphRec(cp: cp, xoff: 0, yoff: 0, w: 0, h: 0, advance: UInt8(adv), packed4: []))
        continue
    }

    let gw = maxX - minX + 1
    let gh = maxY - minY + 1
    let npix = gw * gh
    var packed = [UInt8](repeating: 0, count: (npix + 1) / 2)
    var idx = 0
    for y in minY...maxY {
        let rowOff = y * boxW
        for x in minX...maxX {
            let v4 = UInt8(min(15, (Int(tmpBuf[rowOff + x]) + 8) >> 4))
            if (idx & 1) == 0 {
                packed[idx >> 1] = v4 << 4
            } else {
                packed[idx >> 1] |= v4
            }
            idx += 1
        }
    }

    glyphs.append(GlyphRec(
        cp: cp, xoff: Int16(minX - 4), yoff: Int16(minY - baselineY),
        w: UInt8(gw), h: UInt8(gh), advance: UInt8(adv), packed4: packed
    ))
}

var fontData = Data()
fontData.append(contentsOf: [0x4D, 0x5A, 0x46, 0x4E]) // MZFN
appendU32(&fontData, UInt32(glyphs.count))
appendU16(&fontData, 32)
appendU16(&fontData, 25)
var gOff = UInt32(12 + glyphs.count * 16)
for g in glyphs {
    appendU32(&fontData, g.cp)
    appendU32(&fontData, gOff)
    appendI16(&fontData, g.xoff)
    appendI16(&fontData, g.yoff)
    fontData.append(g.w)
    fontData.append(g.h)
    fontData.append(g.advance)
    fontData.append(0)
    gOff += UInt32(g.packed4.count)
}
for g in glyphs {
    fontData.append(contentsOf: g.packed4)
}

let fontPath = outDir + "/mazda_font_v4.bin"
try! fontData.write(to: URL(fileURLWithPath: fontPath))
print("Wrote \(fontPath): \(fontData.count) bytes (\(glyphs.count) glyphs)")
