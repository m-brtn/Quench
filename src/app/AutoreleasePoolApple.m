// An autorelease pool around a callback of the app (Main.cpp), on Apple platforms. Objective-C code hands out objects
// that are released when the pool around the call is drained (autoreleased ones). A program with a loop of its own has
// to have such a pool around every turn of the loop: SDL's loop of main callbacks has none on macOS (on iOS the
// callbacks run inside the run loop's), so what a frame autoreleased outside a pool of its own was never released.
// Found on the native Metal backend with Metal's validation layer (MTL_DEBUG_LAYER=1), whose encoders autorelease an
// array or a buffer in most calls: 97 objects and 5.2 KB of heap a frame in the demo's materials section, 0.6 MB a
// second at 120 frames (2026-12-03).

#if !__has_feature(objc_arc)
#error "compile with ARC (-fobjc-arc, set by quench_configure_target)"
#endif

void quench_app_with_autorelease_pool(void (*run)(void*), void* context) {
    @autoreleasepool {
        run(context);
    }
}
