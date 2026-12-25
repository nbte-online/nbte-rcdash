// nbte_hudsend.hpp - run the hudsend that lies next to a plugin's binary (sdk/native/hudsend) from the HMI plugin:
// messages for the instrument cluster and the HUD without blocking the app thread.
//
//   static nbte::HudSend g_send;                              one child at a time; busy() while it runs
//   char* messages[] = {first, second};                       "INST:FKT:HEX" words (nbte.nav, nbte_kilist.h)
//   if (!g_send.start(messages, 2, 0, &done)) ...             false: busy, too many messages, or it did not start
//   void done(const char* result) { ... }                     on the app thread: "OK", "finished", "timeout", ...
//
// host: 0, or "FBLOCK@NODE" (NBTE_KILIST_HOST) when hudsend has to host the FBlock itself. HmiMain3D reaps its children
// itself, so the usual result is "finished": the child is gone and its exit code with it. A plugin that needs the
// answer reads it another way (a file, nbus). Call stop() in finalize. Examples: sdk/examples/hud, clusterlist.
#ifndef NBTE_HUDSEND_HPP
#define NBTE_HUDSEND_HPP

#include "nbte_plugin.hpp"

namespace nbte {

class HudSend {
public:
    static const int kMaxMessages = 16;

    bool busy() const { return m_pid > 0; }

    bool start(char* const* messages, int count, const char* host, void (*done)(const char*)) {
        char dash[] = "-H", hostWord[24];
        char* args[kMaxMessages + 4] = {};
        int next = 1;
        if (busy() || count > kMaxMessages) return false;
        if (host) {
            snprintf(hostWord, sizeof hostWord, "%s", host);
            args[next++] = dash;
            args[next++] = hostWord;
        }
        for (int i = 0; i < count; i++) args[next++] = messages[i];
        m_done = done;
        m_pid = launch(args);
        if (m_pid <= 0) return false;
        current() = this;
        m_poll.start(app(), kPollMs, &poll);
        return true;
    }

    // The plugin goes away: no more calls to done. The child ends by itself.
    void stop() { m_poll.stop(); m_pid = 0; }

private:
    static const unsigned kPollMs = 100;

    // The timer calls a plain function, so the running object is remembered here: one HudSend per plugin.
    static HudSend*& current() { static HudSend* object; return object; }

    static int launch(char** args) {
        const char* roots[] = {"/var/opt/hmi/data/ID5/Plugins", "/opt/hmi/ID5/data/rw/Plugins",
                               "/fs/sda0/opt/hmi/ID5/data/rw/Plugins"};
        char path[160];
        for (const char* root : roots) {
            snprintf(path, sizeof path, "%s/%s/hudsend", root, plugin().name);
            if (access(path, F_OK) == 0) return launchFile(path, args);
        }
        return -1;
    }

    static int launchFile(char* path, char** args) {
        int sink = open("/dev/null", O_RDWR);
        if (sink < 0) return -1;
        int streams[] = {sink, sink, sink};
        qm_inheritance child = {};
        child.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
        child.pgroup = QM_SPAWN_NEWPGROUP;
        child.sigdefault[0] = child.sigdefault[1] = ~0ul;
        char libs[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib", stack[96];
        args[0] = path;
        char* environment[] = {libs, 0, 0};
        const char* sock = getenv("SOCK");            // the same network stack as the HMI
        if (sock && *sock) {
            snprintf(stack, sizeof stack, "SOCK=%s", sock);
            environment[1] = stack;
        }
        int pid = spawn(path, 3, streams, &child, args, environment);
        close(sink);
        return pid;
    }

    static void poll() {
        HudSend* self = current();
        int status = 0;
        int result = waitpid(self->m_pid, &status, QM_WNOHANG);
        if (result == 0 || (result < 0 && qm_errno == 4)) {     // EINTR
            self->m_poll.start(app(), kPollMs, &poll);
            return;
        }
        const char* text = (result < 0 && qm_errno == 10) ? "finished" : "wait failed";     // ECHILD: reaped by the HMI
        if (result > 0) {
            const char* labels[] = {"OK", "error answer", "setup failed", "timeout"};
            unsigned code = (status >> 8) & 0xff;
            text = (status & 0x7f) ? "interrupted" : code < 4 ? labels[code] : "unknown exit";
        }
        self->m_pid = 0;
        if (self->m_done) self->m_done(text);
    }

    int m_pid;                                        // 0 when nothing runs
    void (*m_done)(const char*);
    Timer m_poll;
};

} // namespace nbte

#endif
