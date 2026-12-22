// Support code for sanitizer (Debug) builds. Compiles to nothing otherwise.

#if defined(KILN_SANITIZE) && defined(__linux__)

// SDL dlopen()s system libraries at runtime (Wayland, xkbcommon, GL/Vulkan drivers while probing, ...)
// and dlclose()s some of them again, even before shutdown. Pointers kept only in an unloaded library's
// static data vanish from LeakSanitizer's view, so the memory they referenced is reported as leaked from
// "<unknown module>": false positives that can't be suppressed by name.
//
// SDL is linked statically, so this definition replaces dlclose for SDL (and anything else in the
// executable). Libraries simply stay loaded until exit, which is harmless in a debug build.
// See HANDBOOK F-005.
extern "C" int dlclose(void* /*handle*/)
{
    return 0;
}

// Known leaks in system libraries, picked up automatically by LeakSanitizer. Keep each entry narrow.
extern "C" const char* __lsan_default_suppressions()
{
    // libwayland-client allocates a proxy for an object announced by the compositor (e.g. a clipboard
    // data offer on KDE) that SDL never destroys. One allocation, ~96 bytes, not ours.
    //
    // NVIDIA's Linux driver (seen on CachyOS with 620.85.02; not the Windows driver) leaves a few small allocations
    // at exit: 549 bytes, the same in every run. Its libraries have no symbols, so they can only be named as a
    // whole. Leaked Vulkan objects are still reported by the
    // validation layers and the GPU memory check (HANDBOOK F-056).
    //
    // libdbus (loaded by SDL) sometimes leaves a received message at exit.
    return "leak:wl_proxy_create_for_id\n"
           "leak:libnvidia-glcore.so\n"
           "leak:libnvidia-glsi.so\n"
           "leak:_dbus_message_loader_queue_messages\n";
}

#endif
