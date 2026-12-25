// rcdash_app.cpp - libRCDash.so: "RaceChrono Display" screen in iDrive (My Vehicle) for NBT Evo.
//
// Shows what RaceChrono measures (delta, lap, best, last, sector, speed). The data comes from the rcdash-qnx server
// next to this library (ESP32 over the car Wi-Fi, UDP 50010, see rcdash.c), which writes the ready screen text to
// /dev/shmem/rcdash/screen.txt. Opening the screen starts the server if it is not running (detached, own process
// group, keeps running when the screen is left); a posted Runnable re-reads the text 4x a second. While the screen
// is not in use the same Runnable only looks for a review request every 2 s (nbte_dev.hpp).
//
// ids shared with RCDash.xml:
//   hmiState 300  main: link line (raDataModel 76), buttons Live data (hmiAction 14 -> 320), Restart (raAction 41),
//                 How to (hmiAction 13 -> 310), version label (raDataModel 78)
//   hmiState 320  live data: delta, lap, best, last, sector / speed (raDataModel 71..75)
//   hmiState 310  how-to text (static labels)
//   focusEvent 60 shows hmiState 300 (the dev hook: state file "open")
// Log: /dev/shmem/rcdash-app.log
#include "qnxmini.h"
#include "bmw_pluginapp.hpp"
#include "nbte_dev.hpp"
#include "nbte_apps.hpp"

#define RCD_APP_VERSION "1.3.1"

namespace {

const unsigned kMainState = 300;
const unsigned kActRestart = 41;
const unsigned kLineModel0 = 71, kLineCount = 6, kVersionModel = 78;
const char* const kStateDir = "/dev/shmem/rcdash";
const char* const kLogPath = "/dev/shmem/rcdash-app.log";
const unsigned kOpenScreenEvent = 60;            // <focusEvent> whose target is kMainState
const unsigned kPollMs = 250;
const unsigned kIdlePollMs = 2000;               // screen not in use: only the review request is looked at
const unsigned kMaxPolls = 4 * 3600 * 4;         // keep refreshing for 4 hours after the screen was last focused

bmw::PluginApp* g_app;
bmw::PluginApp* g_live;
void* g_vtbl[2 + bmw::kVtblSlots];
char g_server[256];
char g_conf[256];
bool g_polling;
unsigned g_polls = kMaxPolls;                    // idle until the screen is focused
char g_shown[1024];

void alog(const char* fmt, ...) {
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    int fd = open(kLogPath, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
}

int readText(const char* path, char* buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

void statePath(char* dst, size_t n, const char* name) { snprintf(dst, n, "%s/%s", kStateDir, name); }

// push the lines to the models; skip when nothing changed (4 Hz polling, most reads are identical)
void showLines(bmw::PluginApp* app, const char* text) {
    if (!strcmp(text, g_shown)) return;
    snprintf(g_shown, sizeof g_shown, "%s", text);
    const char* p = text;
    for (unsigned i = 0; i < kLineCount; i++) {
        char line[128];
        size_t j = 0;
        while (*p && *p != '\n' && j + 1 < sizeof line) line[j++] = *p++;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        line[j] = 0;
        app->updateModel(kLineModel0 + i, j ? line : " ");
    }
}

// Older installs kept the optional config beside the executable, sometimes on a different filesystem.
void selectConfig(const char* dir) {
    char old[256], buf[1024];
    const char* tmp = "/var/opt/rcdash/rcdash.tmp";
    snprintf(g_conf, sizeof g_conf, "/var/opt/rcdash/rcdash.conf");
    mkdir("/var/opt/rcdash", 0775);
    if (access(g_conf, F_OK) == 0) return;
    snprintf(old, sizeof old, "%s/rcdash.conf", dir);
    int src = open(old, O_RDONLY);
    if (src < 0) return;
    int dst = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    int n = -1;
    if (dst >= 0) {
        while ((n = (int)read(src, buf, sizeof buf)) > 0)
            if (write(dst, buf, (size_t)n) != n) break;
        if (close(dst) != 0) n = -1;
    }
    close(src);
    if (n != 0 || rename(tmp, g_conf) != 0) {
        unlink(tmp);
        snprintf(g_conf, sizeof g_conf, "%s", old);
        alog("cannot migrate %s", old);
    }
}

bool findServer() {
    static const char* const dirs[] = {"/var/opt/hmi/data/ID5/Plugins/RCDash", "/opt/hmi/ID5/data/rw/Plugins/RCDash",
                                       "/opt/hmi/ID5/data/ro/Plugins/RCDash", "/fs/sda0/opt/hmi/ID5/data/rw/Plugins/RCDash", 0};
    for (int i = 0; dirs[i]; i++) {
        snprintf(g_server, sizeof g_server, "%s/rcdash-qnx", dirs[i]);
        if (access(g_server, F_OK) == 0) {
            selectConfig(dirs[i]);
            return true;
        }
    }
    g_server[0] = 0;
    return false;
}

int serverPid() {                                // pid of a live server, 0 if none
    char path[128], buf[32];
    statePath(path, sizeof path, "rcdash.pid");
    if (readText(path, buf, sizeof buf) <= 0) return 0;
    int pid = (int)strtol(buf, 0, 10);
    return pid > 0 && kill(pid, 0) == 0 ? pid : 0;
}

void showStatus(bmw::PluginApp* app) {
    char path[128], text[1024];
    if (!g_server[0] && !findServer()) { showLines(app, "Delta  --\n\n\n\n\nrcdash-qnx missing - reinstall RCDash\n"); return; }
    statePath(path, sizeof path, "screen.txt");
    int n = readText(path, text, sizeof text);
    if (!serverPid()) {
        // keep the last lap lines, replace the link line with the reason
        char out[1024];
        int lines = 0, i = 0;
        if (n > 0)
            for (; text[i] && lines < (int)kLineCount - 1; i++)
                if (text[i] == '\n') lines++;
        snprintf(out, sizeof out, "%.*s%sReceiver stopped - press Restart\n", i, n > 0 ? text : "", lines == (int)kLineCount - 1 ? "" : "\n\n\n\n\n");
        showLines(app, out);
        return;
    }
    showLines(app, n > 0 ? text : "Delta  --\n\n\n\n\nStarting...\n");
}

// ---- polling (bmw::Runnable stand-in: vtable D1, D0, run) ------------------------------------------------------
struct PollRunnable { void** vptr; };
PollRunnable g_poll;
void* g_pollVtbl[5];
void runnableNoop(void*) {}

/* Screen reviews in the emulator (nbte_dev.hpp): the state file "open" shows the app's screen. */
void openOnRequest(bmw::PluginApp* app) {
    char path[128];
    statePath(path, sizeof path, "open");
    if (!nbte::requested(path)) return;
    alog("open: focusEvent %u", kOpenScreenEvent);
    app->triggerEvent(kOpenScreenEvent);
}

void pollRun(void*) {
    bmw::PluginApp* app = g_live;
    if (!app) { g_polling = false; return; }
    openOnRequest(app);
    bool inUse = g_polls < kMaxPolls;
    if (inUse) { showStatus(app); ++g_polls; }
    app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), inUse ? kPollMs : kIdlePollMs);
}

void keepPolling(bmw::PluginApp* app) {
    if (g_polling) return;                       // one Runnable in flight at a time (it is a single static object)
    if (!g_pollVtbl[4]) {
        g_pollVtbl[2] = reinterpret_cast<void*>(&runnableNoop);
        g_pollVtbl[3] = reinterpret_cast<void*>(&runnableNoop);
        g_pollVtbl[4] = reinterpret_cast<void*>(&pollRun);
        g_poll.vptr = g_pollVtbl + 2;
    }
    g_polling = true;
    app->post(reinterpret_cast<bmw::Runnable*>(&g_poll), kPollMs);
}

void startPolling(bmw::PluginApp* app) {         // the screen is in use: refresh it 4x a second from now on
    g_polls = 0;
    keepPolling(app);
}

// Start the server directly (no shell; system() fails inside HmiMain3D): stdio on /dev/null, own process group,
// default signal dispositions and an empty mask, so it outlives the screen and ignores HMI's signal setup.
int spawnServer(const char* cmd) {
    int nullfd = open("/dev/null", O_RDWR);
    if (nullfd < 0) { alog("open /dev/null failed, errno %d", qm_errno); return -1; }
    int fdmap[3] = {nullfd, nullfd, nullfd};
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    inh.pgroup = QM_SPAWN_NEWPGROUP;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    char arg0[] = "rcdash-qnx";
    char arg1[16];
    char arg2[] = "--conf";
    snprintf(arg1, sizeof arg1, "%s", cmd);
    char* argv[] = {arg0, arg1, arg2, g_conf, 0};
    if (strcmp(cmd, "serve")) argv[2] = 0;       // stop / status take no config
    char env0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
    char env1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib";
    char* envp[] = {env0, env1, 0};
    int pid = spawn(g_server, 3, fdmap, &inh, argv, envp);
    int err = qm_errno;
    close(nullfd);
    alog("spawn(%s %s) -> %d", g_server, cmd, pid);
    if (pid <= 0) alog("spawn errno %d", err);
    return pid;
}

void reapLater(int pid) {                        // the stop command exits quickly; reap it so no zombie stays
    if (pid <= 0) return;
    for (int i = 0; i < 40; i++) {
        int status = 0;
        int r = waitpid(pid, &status, QM_WNOHANG);
        if (r == pid || r < 0) return;
        usleep(100000);
    }
}

void ensureServer() {
    if (!g_server[0] && !findServer()) return;
    if (serverPid()) return;
    mkdir(kStateDir, 0777);
    spawnServer("serve");
}

// ---- handlers -----------------------------------------------------------------------------------------------
bool onRestart(void*, const bmw::Parcel&) {
    if (!g_live) return true;
    if (serverPid()) reapLater(spawnServer("stop"));
    g_shown[0] = 0;
    ensureServer();
    showStatus(g_live);
    startPolling(g_live);
    return true;
}
bool onMainFocus(void*, const bmw::Parcel&) {
    if (g_live) { ensureServer(); g_shown[0] = 0; showStatus(g_live); startPolling(g_live); }
    return true;
}

void addAction(bmw::PluginApp* self, unsigned id, bool (*stub)(void*, const bmw::Parcel&)) {
    bmw::ActionDelegate d;
    d.object = self;
    d.stub = stub;
    self->addHandler(id, d);
}

bool appOnInit(bmw::PluginApp* self) {
    g_live = self;
    g_polling = false;                           // a hot reload keeps the statics, not the posted poll
    addAction(self, kActRestart, &onRestart);
    bmw::ActionDelegate f;
    f.object = self;
    f.stub = &onMainFocus;
    self->addHandler(kMainState, bmw::kHandlerFocus, f);
    bool ok = self->onInit();
    findServer();
    self->updateModel(kVersionModel, "RCDash " RCD_APP_VERSION " - ESP32 Wi-Fi");
    showLines(self, g_server[0] ? "Delta  --\n\n\n\n\nOpen to start the receiver\n" : "Delta  --\n\n\n\n\nrcdash-qnx missing - reinstall RCDash\n");
    keepPolling(self);
    alog("onInit -> %d, server %s", (int)ok, g_server[0] ? g_server : "(missing)");
    return ok;
}

void appOnError(bmw::PluginApp*, unsigned code, const bmw::BasicString<char>& text) {
    const char* s = text.raw();
    alog("onError %u: %s", code, s ? s : "(null)");
}

void appOnFinalize(bmw::PluginApp* self) {
    alog("onFinalize");
    g_live = 0;
    self->onFinalize();
}

bmw::PluginApp* createApp(bmw::IDispatcher& dispatcher, const char* name, const bmw::Bundle& params,
                          const bmw::Bundle& config) {
    alog("create(%s) RCDash " RCD_APP_VERSION, name ? name : "(null)");
    if (g_app) return 0;
    void* mem = ::operator new(bmw::kPluginAppStorage);
    memset(mem, 0, bmw::kPluginAppStorage);
    bmw::PluginApp* app = new (mem) bmw::PluginApp(dispatcher, bmw::BasicString<char>(name ? name : "RCDash"), 1, 0,
                                                   bmw::RHMI_INTERFACE_VERSION_1, params, config);
    void** base = *reinterpret_cast<void***>(app);
    memcpy(g_vtbl, base - 2, sizeof g_vtbl);
    g_vtbl[2 + bmw::kSlotOnInit] = reinterpret_cast<void*>(&appOnInit);
    g_vtbl[2 + bmw::kSlotOnError] = reinterpret_cast<void*>(&appOnError);
    g_vtbl[2 + bmw::kSlotOnFinalize] = reinterpret_cast<void*>(&appOnFinalize);
    *reinterpret_cast<void***>(app) = g_vtbl + 2;
    g_app = app;
    return app;
}

void destroyApp(void* app) {
    alog("destroy(%p)", app);
    if (!app) return;
    g_live = 0;
    void** vt = *reinterpret_cast<void***>(app);
    reinterpret_cast<void (*)(void*)>(vt[1])(app);   // deleting destructor
    if (app == g_app) g_app = 0;
}

} // namespace

NBTE_OPEN_SCREEN(g_live, kOpenScreenEvent)

extern "C" __attribute__((visibility("default"))) PluginAppInfo pluginAppInfo = {
    1, 0, "RaceChrono Display", "bmwssh", 1, &createApp, &destroyApp
};
