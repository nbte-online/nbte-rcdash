// nbte_appview.hpp - the plugin half of an app's own full-screen view (the program half: nbte_appview.h, NBT-218).
//
// The plugin's state is an ordinary hmiState with a title; the program draws everything below the HMI's title bar.
// This header keeps the run file the program follows and starts the program; it never draws and never blocks:
// a shown, focus or hidden call is one small file write (and a spawn() when the program is not running).
//
//   static nbte::AppView view = {"/dev/shmem/myapp", "myapp-view", "MyApp"};
//   nbte::onScreen(app, kState, bmw::kHandlerShown, &onShown);   // void onShown(bool on) { view.shown(on); }
//   nbte::onScreen(app, kState, bmw::kHandlerFocus, &onFocus);   // void onFocus(bool on) { view.focus(on); }
//   finalize: view.shown(false)
//
// Files in DIR: "view" (the run file: "focus 1" / "focus 0", gone = the program ends), "view.pid" (the program's).
// The state should hold something that takes the controller (a list), so the knob and Back stay the HMI's.
#ifndef NBTE_APPVIEW_HPP
#define NBTE_APPVIEW_HPP

#include "qnxmini.h"

namespace nbte {

struct AppView {
    const char* dir;               // /dev/shmem/<app>: made when missing
    const char* exe;               // the program's file name in the plugin's folder
    const char* plugin;            // the plugin's folder name (Plugins/<plugin>)
    char exePath[200];
    bool isShown;

    void path(char* dst, size_t n, const char* name) const { snprintf(dst, n, "%s/%s", dir, name); }

    void writeRun(int focusOn) {
        char run[128], line[16];
        path(run, sizeof run, "view");
        int n = snprintf(line, sizeof line, "focus %d\n", focusOn);
        int fd = open(run, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return;
        write(fd, line, (size_t)n);
        close(fd);
    }

    // The program next to the plugin binary; false when the package has none.
    bool find() {
        static const char* const roots[] = {"/var/opt/hmi/data/ID5/Plugins", "/opt/hmi/ID5/data/rw/Plugins",
                                            "/opt/hmi/ID5/data/ro/Plugins", 0};
        if (exePath[0]) return true;
        for (int i = 0; roots[i]; i++) {
            snprintf(exePath, sizeof exePath, "%s/%s/%s", roots[i], plugin, exe);
            if (access(exePath, F_OK) == 0) return true;
        }
        exePath[0] = 0;
        return false;
    }

    int pid() const {
        char file[128], buf[16];
        path(file, sizeof file, "view.pid");
        int fd = open(file, O_RDONLY);
        if (fd < 0) return 0;
        int n = (int)read(fd, buf, sizeof buf - 1);
        close(fd);
        buf[n > 0 ? n : 0] = 0;
        int p = (int)strtol(buf, 0, 10);
        return p > 0 && kill(p, 0) == 0 ? p : 0;
    }

    // Starts the program directly (no shell: system() fails inside HmiMain3D): stdio on /dev/null, own process
    // group, default signals; BDFS_SCREEN_LIB is passed on (the emulator's Screen stand-in).
    int start() {
        if (pid() || !find()) return 0;
        int nullfd = open("/dev/null", O_RDWR);
        if (nullfd < 0) return -1;
        int fdmap[3] = {nullfd, nullfd, nullfd};
        struct qm_inheritance inh;
        memset(&inh, 0, sizeof inh);
        inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
        inh.pgroup = QM_SPAWN_NEWPGROUP;
        inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
        char* argv[] = {const_cast<char*>(exe), 0};
        char env0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
        char env1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/opt/hmi/lib";
        static char env2[220];
        char* envp[] = {env0, env1, 0, 0};
        const char* screenLib = getenv("BDFS_SCREEN_LIB");
        if (screenLib && strlen(screenLib) < sizeof env2 - 17) {
            snprintf(env2, sizeof env2, "BDFS_SCREEN_LIB=%s", screenLib);
            envp[2] = env2;
        }
        int p = spawn(exePath, 3, fdmap, &inh, argv, envp);
        close(nullfd);
        return p;
    }

    // The state shown (the program starts, the view on) or hidden (the run file goes, the program ends).
    int shown(bool on) {
        isShown = on;
        if (!on) {
            char run[128];
            path(run, sizeof run, "view");
            unlink(run);
            return 0;
        }
        mkdir(dir, 0777);
        writeRun(1);
        return start();
    }

    // The state's focus: a popup, a notification or a child state takes it; the view hides meanwhile.
    void focus(bool on) {
        if (isShown) writeRun(on ? 1 : 0);
    }
};

} // namespace nbte

#endif
