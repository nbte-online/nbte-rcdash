// nbte_plugin.hpp - the part every HMI plugin repeats, in one header: the plugin entry point (pluginAppInfo, create /
// destroy, the PluginApp with our onInit / onFinalize), a log file, action and screen handlers, timers.
//
//   #include "nbte_plugin.hpp"
//   static bool start(bmw::PluginApp* app) { app->updateModel(41, "Hello from my app"); return true; }
//   NBTE_PLUGIN("Hello", start, 0)              // name = the plugin folder, the binary and Hello.xml / .manifest
//
// The app thread: HmiMain3D calls start() and every handler and timer on its own thread, the only thread that may
// call updateModel / setProperty. A handler must return quickly; slow work goes to a daemon (see examples/).
//
//   nbte::log("value %d", v)                    appends a line to /dev/shmem/<name>-app.log
//   nbte::onAction(app, 21, fn)                 raAction 21 (a button press): bool fn(const bmw::Parcel&)
//   nbte::onScreen(app, 10, bmw::kHandlerShown, fn)  hmiState 10 shown / hidden (kHandlerFocus: focus): void fn(bool)
//   static nbte::Timer tick; tick.start(app, 500, fn)  fn() once after 500 ms on the app thread; start again in fn
//                                                    to repeat; tick.stop() makes the pending call a no-op
//   nbte::showPng(app, 51, png, size)           PNG bytes -> raImageModel 51; keep png alive until the next call
//   nbte::app()                                 the live PluginApp between start() and finalize, else 0
//
// One plugin per library and one translation unit including this header with NBTE_PLUGIN (the other files of the
// plugin may include it for the helpers). Examples: sdk/examples/. ABI facts: bmw_pluginapp.hpp.
#ifndef NBTE_PLUGIN_HPP
#define NBTE_PLUGIN_HPP

#include "qnxmini.h"
#include "bmw_pluginapp.hpp"

namespace nbte {

// State shared by the helpers: inline functions with static locals are one object per library.
struct PluginState {
    const char* name;
    bool (*start)(bmw::PluginApp*);
    void (*finalize)(bmw::PluginApp*);
    bmw::PluginApp* made;                         // built by create(), until destroy()
    bmw::PluginApp* live;                         // between onInit and onFinalize
    void* vtbl[2 + bmw::kVtblSlots];
};
inline PluginState& plugin() { static PluginState state; return state; }
inline bmw::PluginApp* app() { return plugin().live; }

inline void log(const char* format, ...) {
    char line[320], path[96];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line - 1, format, args);
    va_end(args);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    snprintf(path, sizeof path, "/dev/shmem/%s-app.log", plugin().name ? plugin().name : "nbte");
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
}

// The delegate's object pointer carries the caller's function, so one stub serves every handler.
typedef bool (*ActionFn)(const bmw::Parcel& args);
typedef void (*ScreenFn)(bool on);
inline bool actionStub(void* fn, const bmw::Parcel& args) { return reinterpret_cast<ActionFn>(fn)(args); }
inline bool screenStub(void* fn, const bmw::Parcel& args) {
    bool on = false;
    args.readBool(on);
    reinterpret_cast<ScreenFn>(fn)(on);
    return true;
}
inline void onAction(bmw::PluginApp* app, unsigned actionId, ActionFn fn) {
    bmw::ActionDelegate d;
    d.object = reinterpret_cast<void*>(fn);
    d.stub = &actionStub;
    app->addHandler(actionId, d);
}
inline void onScreen(bmw::PluginApp* app, unsigned stateId, unsigned type, ScreenFn fn) {
    bmw::ActionDelegate d;
    d.object = reinterpret_cast<void*>(fn);
    d.stub = &screenStub;
    app->addHandler(stateId, type, d);
}

// bmw::Image has no known size or destructor in the ABI: build it in place in a heap block of kImageStorage, as
// apps/heroswap does. The block stays (256 bytes per update), and the Image only points at png: the caller keeps
// the bytes until the next update of the same model.
inline void showPng(bmw::PluginApp* app, unsigned modelId, const unsigned char* png, unsigned size) {
    static const unsigned char kEmpty[1] = {0};
    void* memory = ::operator new(bmw::kImageStorage);
    memset(memory, 0, bmw::kImageStorage);
    bmw::Image* image = new (memory) bmw::Image(png ? png : kEmpty, png ? size : 0u);
    app->updateModel(modelId, *image);
}

// A bmw::Runnable stand-in (vtable: ~D1, ~D0, run). The framework never deletes it: keep it static.
class Timer {
public:
    void start(bmw::PluginApp* app, unsigned delayMs, void (*fn)()) {
        m_vtbl[0] = m_vtbl[1] = 0;
        m_vtbl[2] = reinterpret_cast<void*>(&noop);
        m_vtbl[3] = reinterpret_cast<void*>(&noop);
        m_vtbl[4] = reinterpret_cast<void*>(&run);
        m_vptr = m_vtbl + 2;
        m_fn = fn;
        m_generation++;
        m_pending = m_generation;
        app->post(reinterpret_cast<bmw::Runnable*>(this), delayMs);
    }
    void stop() { m_pending = 0; }
private:
    static void noop(void*) {}
    static void run(void* self) {
        Timer* t = static_cast<Timer*>(self);
        if (t->m_pending != t->m_generation || !app()) return;   // stopped, restarted, or the app is gone
        t->m_pending = 0;
        t->m_fn();
    }
    void** m_vptr;                                // first member: the object is a Runnable to the framework
    void* m_vtbl[5];
    void (*m_fn)();
    unsigned m_generation, m_pending;
};

inline bool onInitHook(bmw::PluginApp* self) {
    plugin().live = self;
    bool ok = self->onInit();
    if (ok && plugin().start) ok = plugin().start(self);
    log("onInit -> %d", (int)ok);
    return ok;
}
inline void onErrorHook(bmw::PluginApp*, unsigned code, const bmw::BasicString<char>& text) {
    const char* s = text.raw();
    log("onError %u: %s", code, s ? s : "(null)");
}
inline void onFinalizeHook(bmw::PluginApp* self) {
    log("onFinalize");
    if (plugin().finalize) plugin().finalize(self);
    plugin().live = 0;
    self->onFinalize();
}

inline bmw::PluginApp* create(bmw::IDispatcher& dispatcher, const char* name, const bmw::Bundle& params,
                              const bmw::Bundle& config) {
    PluginState& s = plugin();
    log("create(%s)", name ? name : "(null)");
    if (s.made) return 0;
    void* memory = ::operator new(bmw::kPluginAppStorage);
    memset(memory, 0, bmw::kPluginAppStorage);
    bmw::PluginApp* app = new (memory) bmw::PluginApp(dispatcher, bmw::BasicString<char>(name ? name : s.name), 1, 0,
                                                      bmw::RHMI_INTERFACE_VERSION_1, params, config);
    void** base = *reinterpret_cast<void***>(app);  // our copy of the framework vtable, three slots replaced
    memcpy(s.vtbl, base - 2, sizeof s.vtbl);
    s.vtbl[2 + bmw::kSlotOnInit] = reinterpret_cast<void*>(&onInitHook);
    s.vtbl[2 + bmw::kSlotOnError] = reinterpret_cast<void*>(&onErrorHook);
    s.vtbl[2 + bmw::kSlotOnFinalize] = reinterpret_cast<void*>(&onFinalizeHook);
    *reinterpret_cast<void***>(app) = s.vtbl + 2;
    s.made = app;
    return app;
}

inline void destroy(void* app) {
    log("destroy(%p)", app);
    if (!app) return;
    plugin().live = 0;
    void** vt = *reinterpret_cast<void***>(app);
    reinterpret_cast<void (*)(void*)>(vt[1])(app);   // deleting destructor
    if (app == plugin().made) plugin().made = 0;
}

} // namespace nbte

// NAME: the plugin's name (string literal); START: bool (*)(bmw::PluginApp*) after the framework's onInit, or 0;
// FINALIZE: void (*)(bmw::PluginApp*) before the framework's onFinalize, or 0.
#define NBTE_PLUGIN(NAME, START, FINALIZE)                                                                     \
    static bmw::PluginApp* nbte_create(bmw::IDispatcher& d, const char* n, const bmw::Bundle& p,               \
                                       const bmw::Bundle& c) {                                                 \
        nbte::plugin().name = NAME;                                                                            \
        nbte::plugin().start = START;                                                                          \
        nbte::plugin().finalize = FINALIZE;                                                                    \
        return nbte::create(d, n, p, c);                                                                       \
    }                                                                                                          \
    extern "C" __attribute__((visibility("default"))) PluginAppInfo pluginAppInfo = {                          \
        1, 0, NAME, "bmwssh", 1, &nbte_create, &nbte::destroy};

#endif
