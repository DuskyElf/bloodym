#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>
#include <stdatomic.h>
#include <stdint.h>
#include <unistd.h>

static atomic_int glass_seen = 1;
static atomic_int glass_deep = 0;
static atomic_int glass_wake_fd = -1;
static __weak CAMetalLayer *tracked_layer = nil;
static CGSize saved_size = { 0.0, 0.0 };
static BOOL layer_parking = NO;
static BOOL layer_cleared = NO;

static void (*orig_set_count)(id, SEL, NSUInteger);
static void (*orig_set_size)(id, SEL, CGSize);
static id (*orig_next_drawable)(id, SEL);

static void ring_wake(void) {
    int fd = atomic_load(&glass_wake_fd);
    if (fd < 0) return;
    uint8_t one = 1;
    (void)write(fd, &one, 1);
}

static void save_size(CGSize size) {
    if (size.width > 1.0 && size.height > 1.0) saved_size = size;
}

static BOOL is_tracked(CAMetalLayer *layer) {
    CAMetalLayer *cur = tracked_layer;
    return cur != nil && cur == layer;
}

static BOOL clear_once(CAMetalLayer *layer, id<MTLCommandQueue> queue) {
    id<CAMetalDrawable> d = orig_next_drawable(layer, @selector(nextDrawable));
    if (!d) return NO;
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = d.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0.039, 0.027, 0.031, 1.0);
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    if (!cmd) return NO;
    id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!enc) return NO;
    [enc endEncoding];
    [cmd presentDrawable:d];
    [cmd commit];
    return YES;
}

static void flush_front(CAMetalLayer *layer) {
    if (layer_cleared || !orig_next_drawable) return;
    id<MTLCommandQueue> queue = [layer.device newCommandQueue];
    if (!queue) return;
    if (clear_once(layer, queue) && clear_once(layer, queue)) layer_cleared = YES;
}

static void park_layer(BOOL clear_front) {
    CAMetalLayer *layer = tracked_layer;
    if (!layer || !orig_set_size) return;
    save_size(layer.drawableSize);
    layer_parking = YES;
    orig_set_size(layer, @selector(setDrawableSize:), CGSizeMake(1.0, 1.0));
    layer_parking = NO;
    if (clear_front) flush_front(layer);
}

static void restore_layer(void) {
    CAMetalLayer *layer = tracked_layer;
    layer_cleared = NO;
    if (!layer || !orig_set_size) return;
    if (saved_size.width > 1.0 && saved_size.height > 1.0) {
        orig_set_size(layer, @selector(setDrawableSize:), saved_size);
    }
}

static int window_visible(NSWindow *w) {
    if (!w.isVisible || w.isMiniaturized) return 0;
    return (w.occlusionState & NSWindowOcclusionStateVisible) ? 1 : 0;
}

static int any_visible(void) {
    if (NSApp.isHidden) return 0;
    for (NSWindow *w in NSApp.windows) {
        if (window_visible(w)) return 1;
    }
    return 0;
}

static int any_miniaturized(void) {
    for (NSWindow *w in NSApp.windows) {
        if (w.isMiniaturized) return 1;
    }
    return 0;
}

static int is_deep_hidden(int seen) {
    if (NSApp.isHidden) return 1;
    return (!seen && any_miniaturized()) ? 1 : 0;
}

static void apply_visibility(int seen, int deep) {
    atomic_store(&glass_deep, deep);
    if (seen) {
        restore_layer();
        atomic_store(&glass_seen, 1);
    } else {
        atomic_store(&glass_seen, 0);
        park_layer(deep != 0);
    }
}

static void look_again(void) {
    if (!NSApp.isHidden && NSApp.windows.count == 0) return;
    int seen = any_visible();
    int deep = is_deep_hidden(seen);
    int prev_seen = atomic_load(&glass_seen);
    int prev_deep = atomic_load(&glass_deep);
    apply_visibility(seen, deep);
    if (seen != prev_seen || deep != prev_deep) ring_wake();
}

static void set_two(CAMetalLayer *layer, SEL name, NSUInteger count) {
    if (!tracked_layer) {
        tracked_layer = layer;
        save_size(layer.drawableSize);
    }
    orig_set_count(layer, name, MIN(count, 2));
}

static void track_size(CAMetalLayer *layer, SEL name, CGSize size) {
    if (!tracked_layer) tracked_layer = layer;
    if (!is_tracked(layer) || layer_parking) {
        orig_set_size(layer, name, size);
        return;
    }
    save_size(size);
    if (atomic_load(&glass_seen)) orig_set_size(layer, name, size);
}

static id gated_next_drawable(CAMetalLayer *layer, SEL name) {
    if (is_tracked(layer) && !atomic_load(&glass_seen)) return nil;
    return orig_next_drawable(layer, name);
}

static void swizzle_metal(SEL sel, IMP next, IMP *orig) {
    Method m = class_getInstanceMethod(CAMetalLayer.class, sel);
    if (!m || *orig) return;
    *orig = method_getImplementation(m);
    method_setImplementation(m, next);
}

static void spare_buffers(void) {
    swizzle_metal(@selector(setMaximumDrawableCount:), (IMP)set_two, (IMP *)&orig_set_count);
    swizzle_metal(@selector(setDrawableSize:), (IMP)track_size, (IMP *)&orig_set_size);
    swizzle_metal(@selector(nextDrawable), (IMP)gated_next_drawable, (IMP *)&orig_next_drawable);
}

static void watch_note(NSNotificationName name) {
    [NSNotificationCenter.defaultCenter addObserverForName:name
                                                   object:nil
                                                    queue:NSOperationQueue.mainQueue
                                               usingBlock:^(NSNotification *note) {
                                                   (void)note;
                                                   look_again();
                                               }];
}

void bym_glass_settle(void) {
    @autoreleasepool {
        spare_buffers();
        watch_note(NSWindowDidChangeOcclusionStateNotification);
        watch_note(NSWindowDidMiniaturizeNotification);
        watch_note(NSWindowDidDeminiaturizeNotification);
        watch_note(NSApplicationDidHideNotification);
        watch_note(NSApplicationDidUnhideNotification);
    }
}

void bym_glass_wake(int32_t fd) { atomic_store(&glass_wake_fd, fd); }

void bym_glass_keep_title_bar(void) {}

int bym_glass_seen(void) { return atomic_load(&glass_seen); }

int bym_glass_deep_hidden(void) { return atomic_load(&glass_deep); }
