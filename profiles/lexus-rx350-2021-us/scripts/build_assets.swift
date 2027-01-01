import Foundation
import CoreGraphics
import CoreText
import ImageIO
import AppKit

// Generates RX350 800x480 on-device binary assets for AX1800M MIPS32 dongle:
//   1. build/assets/rx350_assets.bin — Pre-rendered RGBA sprites + fixed UI labels
//   2. build/assets/rx350_font.bin   — Antialiased 4-bit glyph atlas (ASCII + Kana + GB2312 L1 CJK)
//
// Optional CLI flags:
//   --ssid "Lexus-wireless"          Bluetooth / Wi-Fi label shown under the brand emblem
//   --logo "assets/lexus_emblem.png" Brand emblem image (PNG/SVG)
//   --crop-ratio 0.60                Top-fraction crop (0.60 strips wordmark in lexus_emblem.png; use 1.0 for standalone icon)
//   --lang zh                        On-car menu UI language: "zh" (default) or "en"
//   --no-cjk                         Omit GB2312 CJK glyphs from font atlas (saves ~500 KiB JFFS2 space; CJK device names render as '?')
//   --out "build/assets"             Output directory

var btSsid = "Lexus-wireless"
var logoRelPath = "assets/lexus_emblem.png"
var cropRatio = 0.60
var uiLang = "zh"
var includeCjk = true
var outRelDir = "build/assets"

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
    case "--crop-ratio":
        let raw = requireArg(a, at: argIdx)
        guard let v = Double(raw), v > 0.0, v <= 1.0 else { fatalError("Invalid --crop-ratio '\(raw)'") }
        cropRatio = v; argIdx += 2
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
let logoPath = logoRelPath.hasPrefix("/") ? logoRelPath : (baseDir + "/" + logoRelPath)
let emblemFull = loadCGImage(logoPath)

func renderBrandEmblem(targetW: Int, targetH: Int) -> [UInt8] {
    let srcW = emblemFull.width
    let srcH = emblemFull.height
    let cropH = max(1, min(srcH, Int(Double(srcH) * cropRatio)))
    guard let topHalf = emblemFull.cropping(to: CGRect(x: 0, y: 0, width: srcW, height: cropH)) else {
        fatalError("Failed to crop emblem image")
    }

    let cs = CGColorSpaceCreateDeviceRGB()
    var raw = [UInt8](repeating: 0, count: srcW * cropH * 4)
    raw.withUnsafeMutableBytes { ptr in
        let ctx = CGContext(
            data: ptr.baseAddress, width: srcW, height: cropH, bitsPerComponent: 8, bytesPerRow: srcW * 4,
            space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        )!
        ctx.draw(topHalf, in: CGRect(x: 0, y: 0, width: srcW, height: cropH))
    }

    var minX = srcW, minY = cropH, maxX = -1, maxY = -1
    for y in 0..<cropH {
        let row = y * srcW * 4
        for x in 0..<srcW {
            if raw[row + x * 4 + 3] > 12 {
                if x < minX { minX = x }
                if x > maxX { maxX = x }
                if y < minY { minY = y }
                if y > maxY { maxY = y }
            }
        }
    }
    let bw = max(1, maxX - minX + 1)
    let bh = max(1, maxY - minY + 1)

    guard let tight = topHalf.cropping(to: CGRect(x: minX, y: minY, width: bw, height: bh)) else {
        fatalError("Failed to tight-crop emblem image")
    }

    let scale = min(Double(targetW - 4) / Double(bw), Double(targetH - 4) / Double(bh))
    let dw = Double(bw) * scale
    let dh = Double(bh) * scale
    let dx = (Double(targetW) - dw) * 0.5
    let dy = (Double(targetH) - dh) * 0.5

    var scaled = [UInt8](repeating: 0, count: targetW * targetH * 4)
    scaled.withUnsafeMutableBytes { ptr in
        let ctx = CGContext(
            data: ptr.baseAddress, width: targetW, height: targetH, bitsPerComponent: 8, bytesPerRow: targetW * 4,
            space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        )!
        ctx.interpolationQuality = .high
        ctx.setAllowsAntialiasing(true)
        ctx.setShouldAntialias(true)
        ctx.draw(tight, in: CGRect(x: dx, y: dy, width: dw, height: dh))
    }

    // Apple dark-mode brushed platinum silver gradient (#F5F5F7 -> #D1D1D6 -> #8E8E93)
    var out = [UInt8](repeating: 0, count: targetW * targetH * 4)
    for y in 0..<targetH {
        let t = Double(y) / Double(max(1, targetH - 1))
        let gr: Double, gg: Double, gb: Double
        if t < 0.55 {
            let k = t / 0.55
            gr = 245.0 + (209.0 - 245.0) * k
            gg = 245.0 + (209.0 - 245.0) * k
            gb = 247.0 + (214.0 - 247.0) * k
        } else {
            let k = (t - 0.55) / 0.45
            gr = 209.0 + (142.0 - 209.0) * k
            gg = 209.0 + (142.0 - 209.0) * k
            gb = 214.0 + (147.0 - 214.0) * k
        }

        for x in 0..<targetW {
            let off = (y * targetW + x) * 4
            let a = scaled[off + 3]
            if a == 0 { continue }
            let af = Double(a) / 255.0
            let origLum = (0.299 * Double(scaled[off]) + 0.587 * Double(scaled[off + 1]) + 0.114 * Double(scaled[off + 2])) / max(1.0, Double(a))
            let shade = 0.88 + 0.16 * origLum
            let r = min(255.0, gr * shade)
            let g = min(255.0, gg * shade)
            let b = min(255.0, gb * shade)
            out[off + 0] = UInt8(min(255, max(0, Int(round(r * af)))))
            out[off + 1] = UInt8(min(255, max(0, Int(round(g * af)))))
            out[off + 2] = UInt8(min(255, max(0, Int(round(b * af)))))
            out[off + 3] = a
        }
    }
    return out
}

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

func drawBluetoothTag(w: Int, h: Int, glyphAlpha: CGFloat, textAlpha: CGFloat, weight: NSFont.Weight) -> [UInt8] {
    return renderRGBA(w: w, h: h) { ctx in
        let font = NSFont.systemFont(ofSize: 14.0, weight: weight)
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font,
            .foregroundColor: NSColor(calibratedWhite: 1.0, alpha: textAlpha),
            .kern: 0.18
        ]
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: btSsid, attributes: attrs))
        var asc: CGFloat = 0, desc: CGFloat = 0, lead: CGFloat = 0
        let tw = CGFloat(CTLineGetTypographicBounds(line, &asc, &desc, &lead))
        let totalW = 12.0 + 6.5 + tw
        let startX = (CGFloat(w) - totalW) / 2.0
        let cy = CGFloat(h) / 2.0

        let sx: CGFloat = 12.0 / 14.0
        let sy: CGFloat = 14.0 / 20.0
        let oy = cy - 7.0
        ctx.saveGState()
        ctx.setStrokeColor(red: 1, green: 1, blue: 1, alpha: glyphAlpha)
        ctx.setLineWidth(1.45)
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
        ctx.textPosition = CGPoint(x: startX + 18.5, y: cy + (asc - desc) * 0.48)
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
        ctx.setLineWidth(2.1)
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

// Sprite IDs (match enum AssetId in src/rx350_render.h)
var sprites: [(Int, Int, [UInt8])] = []
sprites.append((174, 126, renderBrandEmblem(targetW: 174, targetH: 126)))
sprites.append((180, 24, drawBluetoothTag(w: 180, h: 24, glyphAlpha: 0.42, textAlpha: 0.46, weight: .regular)))
sprites.append((180, 24, drawBluetoothTag(w: 180, h: 24, glyphAlpha: 0.85, textAlpha: 0.90, weight: .medium)))
sprites.append((44, 44, renderRGBA(w: 44, h: 44) { drawFlipped($0, cpIcon, rect: CGRect(x: 0, y: 0, width: 44, height: 44)) }))
sprites.append((38, 38, renderRGBA(w: 38, h: 38) { drawFlipped($0, cpIcon, rect: CGRect(x: 0, y: 0, width: 38, height: 38)) }))
sprites.append((42, 42, renderRGBA(w: 42, h: 42) { drawFlipped($0, aaIcon, rect: CGRect(x: 0, y: 0, width: 42, height: 42)) }))
sprites.append((36, 36, renderRGBA(w: 36, h: 36) { drawFlipped($0, aaIcon, rect: CGRect(x: 0, y: 0, width: 36, height: 36)) }))
sprites.append((36, 36, renderPlusSprite(size: 36)))
sprites.append((32, 32, renderPlusSprite(size: 32)))
let lblAddNew  = (uiLang == "en") ? "Connect Other Device" : "连接其他设备"
let lblPairing = (uiLang == "en") ? "Waiting for Pairing"  : "等待新设备配对"
let lblTimeout = (uiLang == "en") ? "Not Found"            : "未找到设备"
let lblDelete  = (uiLang == "en") ? "Tap to Remove"        : "再点移除"

sprites.append(renderTextSprite(lblAddNew, size: 20.5, weight: .medium, tracking: -0.25))
sprites.append(renderTextSprite(lblPairing, size: 21.0, weight: .semibold, tracking: -0.25))
sprites.append(renderTextSprite(lblTimeout, size: 14.5, weight: .regular, tracking: 0.0))
sprites.append(renderTextSprite("CarPlay", size: 26.0, weight: .semibold, tracking: -0.6))
sprites.append(renderTextSprite("Android Auto", size: 26.0, weight: .semibold, tracking: -0.6))
sprites.append((54, 54, renderRGBA(w: 54, h: 54) { drawFlipped($0, cpIcon, rect: CGRect(x: 0, y: 0, width: 54, height: 54)) }))
sprites.append((50, 50, renderRGBA(w: 50, h: 50) { drawFlipped($0, aaIcon, rect: CGRect(x: 0, y: 0, width: 50, height: 50)) }))
sprites.append(renderTextSprite(lblDelete, size: 15.5, weight: .medium, tracking: 0.0, color: NSColor(calibratedRed: 1.0, green: 69.0/255.0, blue: 58.0/255.0, alpha: 1.0)))
sprites.append((4, 4, [UInt8](repeating: 0, count: 64))) // slot 17 reserved (RX2 uses direct Lexus logo tap)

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

assetData.append(contentsOf: [0x52, 0x58, 0x41, 0x53]) // RXAS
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
let assetPath = outDir + "/rx350_assets.bin"
try! assetData.write(to: URL(fileURLWithPath: assetPath))
print("Wrote \(assetPath): \(assetData.count) bytes (\(sprites.count) sprites, lang=\(uiLang), ssid=\(btSsid))")

// Build rx350_font.bin (4-bit antialiased SF Pro + PingFang SC atlas)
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
let sysFont = NSFont.systemFont(ofSize: 21.5, weight: .semibold)
let attrsBase: [NSAttributedString.Key: Any] = [.font: sysFont, .foregroundColor: NSColor.white]

let boxW = 36, boxH = 36, baselineY = 26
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
    let adv = max(1, min(50, Int(round(CTLineGetTypographicBounds(line, nil, nil, nil)))))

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

    let gw = maxX - minX + 1, gh = maxY - minY + 1
    var packed = [UInt8](repeating: 0, count: (gw * gh + 1) / 2)
    var idx = 0
    for y in minY...maxY {
        let rowOff = y * boxW
        for x in minX...maxX {
            let v4 = UInt8(min(15, (Int(tmpBuf[rowOff + x]) + 8) >> 4))
            if (idx & 1) == 0 { packed[idx >> 1] = v4 << 4 } else { packed[idx >> 1] |= v4 }
            idx += 1
        }
    }

    glyphs.append(GlyphRec(cp: cp, xoff: Int16(minX - 4), yoff: Int16(minY - baselineY),
                           w: UInt8(gw), h: UInt8(gh), advance: UInt8(adv), packed4: packed))
}

var fontData = Data()
fontData.append(contentsOf: [0x52, 0x58, 0x46, 0x4E]) // RXFN
appendU32(&fontData, UInt32(glyphs.count))
appendU16(&fontData, 28)
appendU16(&fontData, 22)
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
for g in glyphs { fontData.append(contentsOf: g.packed4) }

let fontPath = outDir + "/rx350_font.bin"
try! fontData.write(to: URL(fileURLWithPath: fontPath))
print("Wrote \(fontPath): \(fontData.count) bytes (\(glyphs.count) glyphs)")
