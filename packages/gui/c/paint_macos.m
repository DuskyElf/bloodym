#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <stdint.h>
#include <string.h>

static int32_t valid_args(const uint8_t *src, int32_t src_len, int32_t side, const uint8_t *dst) {
    return src != NULL && dst != NULL && src_len > 0 && side > 0 && side <= 2048;
}

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int32_t is_jpeg(const uint8_t *src, size_t len) {
    return len >= 2u && src[0] == 0xffu && src[1] == 0xd8u;
}

static int32_t is_png(const uint8_t *src, size_t len) {
    static const uint8_t sig[8] = { 0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au };
    return len >= 8u && memcmp(src, sig, 8u) == 0;
}

static int32_t is_webp(const uint8_t *src, size_t len) {
    return len >= 12u && memcmp(src, "RIFF", 4u) == 0 && memcmp(src + 8u, "WEBP", 4u) == 0;
}

static int32_t complete_jpeg(const uint8_t *src, size_t len) {
    size_t end = len;
    while (end > 2u && src[end - 1u] == 0x00u) end--;
    return end >= 4u && src[end - 2u] == 0xffu && src[end - 1u] == 0xd9u;
}

static int32_t complete_png(const uint8_t *src, size_t len) {
    size_t pos = 8u;
    while (pos + 12u <= len) {
        uint32_t n = read_be32(src + pos);
        if ((uint64_t)n > (uint64_t)(len - pos - 12u)) return 0;
        if (memcmp(src + pos + 4u, "IEND", 4u) == 0) return n == 0u;
        pos += 12u + (size_t)n;
    }
    return 0;
}

static int32_t complete_webp(const uint8_t *src, size_t len) {
    uint32_t n = (uint32_t)src[4] | ((uint32_t)src[5] << 8) | ((uint32_t)src[6] << 16) | ((uint32_t)src[7] << 24);
    return (uint64_t)n + 8u <= (uint64_t)len;
}

static int32_t complete_framing(const uint8_t *src, size_t len) {
    if (is_jpeg(src, len)) return complete_jpeg(src, len);
    if (is_png(src, len)) return complete_png(src, len);
    if (is_webp(src, len)) return complete_webp(src, len);
    return 1;
}

static int32_t dims_fit(int64_t w, int64_t h) {
    if (w <= 0 || h <= 0) return 0;
    return w <= 4096 && h <= 4096;
}

static int32_t read_dim(CFDictionaryRef props, CFStringRef key, int64_t *out) {
    CFTypeRef val = CFDictionaryGetValue(props, key);
    if (!val || CFGetTypeID(val) != CFNumberGetTypeID()) return 0;
    return CFNumberGetValue((CFNumberRef)val, kCFNumberSInt64Type, out) ? 1 : 0;
}

static int32_t source_ready(CGImageSourceRef source) {
    return CGImageSourceGetCount(source) > 0u && CGImageSourceGetStatusAtIndex(source, 0u) == kCGImageStatusComplete;
}

static int32_t bounds_ok(CGImageSourceRef source) {
    if (!source_ready(source)) return 0;
    CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(source, 0u, NULL);
    if (!props) return 0;
    int64_t w = 0;
    int64_t h = 0;
    int32_t ok = read_dim(props, kCGImagePropertyPixelWidth, &w) && read_dim(props, kCGImagePropertyPixelHeight, &h);
    CFRelease(props);
    return ok ? dims_fit(w, h) : 0;
}

static CGImageSourceRef open_source(const uint8_t *src, int32_t len) {
    CFDataRef data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, src, len, kCFAllocatorNull);
    if (!data) return NULL;
    CGImageSourceRef source = CGImageSourceCreateWithData(data, NULL);
    CFRelease(data);
    return source;
}

static CGRect fit_square(CGImageRef img, int32_t side) {
    CGFloat w = (CGFloat)CGImageGetWidth(img);
    CGFloat h = (CGFloat)CGImageGetHeight(img);
    CGFloat low = w < h ? w : h;
    CGFloat s = low > 0.0 ? (CGFloat)side / low : 1.0;
    CGFloat dw = w * s;
    CGFloat dh = h * s;
    return CGRectMake(((CGFloat)side - dw) * 0.5, ((CGFloat)side - dh) * 0.5, dw, dh);
}

static int32_t draw_square(CGImageRef img, int32_t side, uint8_t *dst) {
    if (!dims_fit((int64_t)CGImageGetWidth(img), (int64_t)CGImageGetHeight(img))) return 0;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!cs) return 0;
    uint32_t info = (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(dst, (size_t)side, (size_t)side, 8, (size_t)side * 4u, cs, info);
    CGColorSpaceRelease(cs);
    if (!ctx) return 0;
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, fit_square(img, side), img);
    CGContextRelease(ctx);
    return 1;
}

static uint8_t unpremul_chan(uint8_t c, uint8_t a) {
    uint32_t v = ((uint32_t)c * 255u + (uint32_t)a / 2u) / (uint32_t)a;
    return (uint8_t)(v > 255u ? 255u : v);
}

static void unpremultiply_rgba(uint8_t *dst, size_t pixels) {
    for (size_t i = 0u; i < pixels; i++) {
        uint8_t *p = dst + i * 4u;
        uint8_t a = p[3];
        if (a == 0u || a == 255u) continue;
        p[0] = unpremul_chan(p[0], a);
        p[1] = unpremul_chan(p[1], a);
        p[2] = unpremul_chan(p[2], a);
    }
}

static int32_t decode_source(CGImageSourceRef source, int32_t side, uint8_t *dst) {
    if (!bounds_ok(source)) return 0;
    CGImageRef img = CGImageSourceCreateImageAtIndex(source, 0u, NULL);
    if (!img) return 0;
    int32_t ok = draw_square(img, side, dst);
    CGImageRelease(img);
    if (!ok || CGImageSourceGetStatusAtIndex(source, 0u) != kCGImageStatusComplete) return 0;
    unpremultiply_rgba(dst, (size_t)side * (size_t)side);
    return 1;
}

int32_t bym_paint_decode(const uint8_t *src, int32_t src_len, int32_t side, uint8_t *dst) {
    if (!valid_args(src, src_len, side, dst) || !complete_framing(src, (size_t)src_len)) return 0;
    CGImageSourceRef source = open_source(src, src_len);
    if (!source) return 0;
    int32_t ok = decode_source(source, side, dst);
    CFRelease(source);
    return ok;
}
