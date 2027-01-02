import Foundation
import CoreGraphics
import CoreText
import ImageIO
import AppKit

// Generates Jolion 1920x720 on-device binary assets for AX1800M MIPS32 dongle:
//   1. build/assets/jolion_assets.bin — Pre-rendered RGBA sprites + fixed UI labels
//   2. build/assets/jolion_font.bin   — Antialiased 4-bit glyph atlas (ASCII + Latin punctuation + Kana)
//
// Optional CLI flags:
//   --ssid "Haval-wireless"         Bluetooth / Wi-Fi label shown under the brand emblem
//   --logo "assets/haval_emblem.png" Brand emblem image (PNG/SVG)
//   --crop-ratio 1.0                Top-fraction crop (1.0 = use the whole image, e.g. a pure wordmark; <1.0 strips a caption below an emblem)
//   --out "build/assets"            Output directory

var btSsid = "Haval-wireless"
var logoRelPath = "assets/haval_emblem.png"
var cropRatio = 1.0
var outRelDir = "build/assets"

var argIdx = 1
while argIdx < CommandLine.arguments.count {
    let a = CommandLine.arguments[argIdx]
    if a == "--ssid", argIdx + 1 < CommandLine.arguments.count {
        btSsid = CommandLine.arguments[argIdx + 1]
        argIdx += 2
    } else if a == "--logo", argIdx + 1 < CommandLine.arguments.count {
        logoRelPath = CommandLine.arguments[argIdx + 1]
        argIdx += 2
    } else if a == "--crop-ratio", argIdx + 1 < CommandLine.arguments.count {
        cropRatio = Double(CommandLine.arguments[argIdx + 1]) ?? 1.0
        argIdx += 2
    } else if a == "--out", argIdx + 1 < CommandLine.arguments.count {
        outRelDir = CommandLine.arguments[argIdx + 1]
        argIdx += 2
    } else {
        argIdx += 1
    }
}

// Scale from the 800x480 reference design (Lexus RX350 profile) to 1920x720.
let K: CGFloat = 1.45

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
        let font = NSFont.systemFont(ofSize: 14.0 * K, weight: weight)
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font,
            .foregroundColor: NSColor(calibratedWhite: 1.0, alpha: textAlpha),
            .kern: 0.18 * K
        ]
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: btSsid, attributes: attrs))
        var asc: CGFloat = 0, desc: CGFloat = 0, lead: CGFloat = 0
        let tw = CGFloat(CTLineGetTypographicBounds(line, &asc, &desc, &lead))
        let totalW = (12.0 + 6.5) * K + tw
        let startX = (CGFloat(w) - totalW) / 2.0
        let cy = CGFloat(h) / 2.0

        let sx: CGFloat = 12.0 * K / 14.0
        let sy: CGFloat = 14.0 * K / 20.0
        let oy = cy - 7.0 * K
        ctx.saveGState()
        ctx.setStrokeColor(red: 1, green: 1, blue: 1, alpha: glyphAlpha)
        ctx.setLineWidth(1.45 * K)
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
        ctx.textPosition = CGPoint(x: startX + 18.5 * K, y: cy + (asc - desc) * 0.48)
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
        ctx.setLineWidth(2.1 * K)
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

// Sprite IDs (match enum AssetId in src/jolion_render.h)
var sprites: [(Int, Int, [UInt8])] = []
func iconSprite(_ img: CGImage, _ n: Int) -> (Int, Int, [UInt8]) {
    return (n, n, renderRGBA(w: n, h: n) { drawFlipped($0, img, rect: CGRect(x: 0, y: 0, width: n, height: n)) })
}
sprites.append((240, 174, renderBrandEmblem(targetW: 240, targetH: 174)))
sprites.append((261, 35, drawBluetoothTag(w: 261, h: 35, glyphAlpha: 0.42, textAlpha: 0.46, weight: .regular)))
sprites.append((261, 35, drawBluetoothTag(w: 261, h: 35, glyphAlpha: 0.85, textAlpha: 0.90, weight: .medium)))
sprites.append(iconSprite(cpIcon, 64)) // AS_CP_44
sprites.append(iconSprite(cpIcon, 55)) // AS_CP_38
sprites.append(iconSprite(aaIcon, 61)) // AS_AA_42
sprites.append(iconSprite(aaIcon, 52)) // AS_AA_36
sprites.append((52, 52, renderPlusSprite(size: 52)))
sprites.append((46, 46, renderPlusSprite(size: 46)))
sprites.append(renderTextSprite("Connect Other Device", size: 20.5 * K, weight: .medium, tracking: -0.25 * K))
sprites.append(renderTextSprite("Waiting for Pairing", size: 21.0 * K, weight: .semibold, tracking: -0.25 * K))
sprites.append(renderTextSprite("Not Found", size: 14.5 * K, weight: .regular, tracking: 0.0))
sprites.append(renderTextSprite("CarPlay", size: 26.0 * K, weight: .semibold, tracking: -0.6 * K))
sprites.append(renderTextSprite("Android Auto", size: 26.0 * K, weight: .semibold, tracking: -0.6 * K))
sprites.append(iconSprite(cpIcon, 78)) // AS_CP_54
sprites.append(iconSprite(aaIcon, 73)) // AS_AA_50
sprites.append(renderTextSprite("Tap to Remove", size: 15.5 * K, weight: .medium, tracking: 0.0, color: NSColor(calibratedRed: 1.0, green: 69.0/255.0, blue: 58.0/255.0, alpha: 1.0)))
sprites.append((4, 4, [UInt8](repeating: 0, count: 64))) // slot 17 reserved (the brand emblem is itself the OEM-return tap target)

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
let assetPath = outDir + "/jolion_assets.bin"
try! assetData.write(to: URL(fileURLWithPath: assetPath))
print("Wrote \(assetPath): \(assetData.count) bytes (\(sprites.count) sprites)")

// Build jolion_font.bin (4-bit antialiased system-font atlas: ASCII, Latin punctuation, CJK punctuation, Kana, fullwidth forms)
var cpSet = Set<UInt32>()
for c in 0x0020...0x007E { cpSet.insert(UInt32(c)) }
for c in [0x00A0, 0x00B7, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026] { cpSet.insert(UInt32(c)) }
for c in 0x3000...0x301F { cpSet.insert(UInt32(c)) }
for c in 0x3041...0x3096 { cpSet.insert(UInt32(c)) }
for c in 0x30A1...0x30FC { cpSet.insert(UInt32(c)) }
for c in 0xFF01...0xFF5E { cpSet.insert(UInt32(c)) }

let sortedCPs = cpSet.sorted()
let sysFont = NSFont.systemFont(ofSize: 21.5 * K, weight: .semibold)
let attrsBase: [NSAttributedString.Key: Any] = [.font: sysFont, .foregroundColor: NSColor.white]

let boxW = 52, boxH = 52, baselineY = 38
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
    let adv = max(1, min(72, Int(round(CTLineGetTypographicBounds(line, nil, nil, nil)))))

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
        ctx.textPosition = CGPoint(x: 6.0, y: CGFloat(baselineY))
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

    glyphs.append(GlyphRec(cp: cp, xoff: Int16(minX - 6), yoff: Int16(minY - baselineY),
                           w: UInt8(gw), h: UInt8(gh), advance: UInt8(adv), packed4: packed))
}

var fontData = Data()
fontData.append(contentsOf: [0x52, 0x58, 0x46, 0x4E]) // RXFN
appendU32(&fontData, UInt32(glyphs.count))
appendU16(&fontData, 41) // line_height
appendU16(&fontData, 32) // ascent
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

let fontPath = outDir + "/jolion_font.bin"
try! fontData.write(to: URL(fileURLWithPath: fontPath))
print("Wrote \(fontPath): \(fontData.count) bytes (\(glyphs.count) glyphs)")
