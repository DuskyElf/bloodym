#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <stdint.h>

static int32_t valid_args(const uint8_t *src, int32_t src_len, int32_t side, const uint8_t *dst) {
    return src != NULL && dst != NULL && src_len > 0 && side > 0 && side <= 2048;
}

static CGImageRef decode_image(const uint8_t *src, int32_t len) {
    CFDataRef data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, src, len, kCFAllocatorNull);
    if (!data) return NULL;
    CGImageSourceRef source = CGImageSourceCreateWithData(data, NULL);
    CFRelease(data);
    if (!source) return NULL;
    CGImageRef img = CGImageSourceCreateImageAtIndex(source, 0, NULL);
    CFRelease(source);
    return img;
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
    if (CGImageGetWidth(img) == 0 || CGImageGetHeight(img) == 0) return 0;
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

int32_t bym_paint_decode(const uint8_t *src, int32_t src_len, int32_t side, uint8_t *dst) {
    if (!valid_args(src, src_len, side, dst)) return 0;
    CGImageRef img = decode_image(src, src_len);
    if (!img) return 0;
    int32_t ok = draw_square(img, side, dst);
    CGImageRelease(img);
    return ok;
}
