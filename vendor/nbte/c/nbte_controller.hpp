/* nbte_controller.hpp - iDrive controller keys (stick tilts, knob, Back...) as they reach the HMI, in a plugin.
 *
 * Why: a plugin screen gets the wheel (list rows) and the knob press (an action), but not the stick: a tilt up,
 * down or right does nothing in a stock list, and a tilt left leaves the screen. A full-screen app of our own
 * (Telegram) wants the tilts as arrows.
 *
 * What: HmiMain3D takes every input event from CHmiEventQueue::pop(bool) and pop(unsigned) of libhmicom.so,
 * called through its PLT. Their GOT slots are found at run time: the ELF header of the executable in memory
 * (0x100000) -> PT_DYNAMIC -> DT_JMPREL, the R_ARM_JUMP_SLOT whose symbol has that name. Each slot is pointed at
 * a stub that jumps to our wrapper, which calls the value the slot held before (libhmicom, or the stub of another
 * plugin) and, when the event is a CHmiControllerEvent (by RTTI name), passes its key code and pressed flag to the
 * handler. Events are only
 * observed: never changed, never swallowed. The GOT is in a writable segment (no RELRO): one aligned word store;
 * when it is not writable, the page is remapped from a RAM file as in nbte_tilestate.hpp. On other firmware
 * (no ELF header, no such symbol) nothing is changed. An HMI restart drops the patch. Details and key codes: the
 * SDK's docs/controller.md.
 *
 *   void onKey(unsigned key, unsigned pressed) { if (pressed && key == nbte::kKeyTiltUp) ... }
 *   nbte::controllerPatch(&onKey, log);   // 0 = patched, -1 = other firmware, -2 = write failed
 *   nbte::controllerUnpatch();            // in finalize: takes our wrapper out, whoever hooked after us
 *
 * In the emulator, call controllerPatch only once controllerReady() is true (see there); on a unit it always is.
 *
 * A third argument of controllerPatch is called before every pop, on the thread that pops: the place for work that has
 * to run on the HMI's own thread between two events. controllerWake() makes a waiting pop return, so that it runs soon.
 *
 * The handler runs on the HMI thread that pops the event: keep it short (write to a pipe). Every key comes twice,
 * pressed 1 then 0.
 */
#ifndef NBTE_CONTROLLER_HPP
#define NBTE_CONTROLLER_HPP

#include "nbte_tilestate.hpp"

namespace nbte {

enum {
    kKeyMenu = 1, kKeyBack = 2, kKeyOption = 3, kKeyPress = 8,
    kKeyTiltUp = 9, kKeyTiltDown = 10, kKeyTiltLeft = 11, kKeyTiltRight = 12, kKeyTurnA = 13, kKeyTurnB = 14
};

typedef void (*ControllerHandler)(unsigned key, unsigned pressed);
typedef void* (*ControllerPop)(void* queue, unsigned arg);
typedef void (*ControllerIdle)(void* queue);   // before every pop: the thread is about to wait for an event

static const unsigned kControllerImage = 0x100000;   // where the ID5/ID6 HmiMain3D (ET_EXEC) is loaded
static const char* const kControllerPops[2] = {"_ZN14CHmiEventQueue3popEb", "_ZN14CHmiEventQueue3popEj"};

/* ---- ELF32 walk over an image in memory (pure: a host test gives it a fake image) ---------------------------- */

struct ElfImage {
    const unsigned char* bytes;   // the image's first byte (its ELF header)
    unsigned load;                // the virtual address of that byte
};

inline unsigned elfWord(const ElfImage& e, unsigned addr) {
    unsigned word;
    memcpy(&word, e.bytes + (addr - e.load), 4);   // memcpy: QNX traps unaligned word loads
    return word;
}

/* The program header `i` field `field` (0 type, 2 vaddr, 4 filesz, 5 memsz, 6 flags). */
inline unsigned elfPhdr(const ElfImage& e, unsigned i, unsigned field) {
    return elfWord(e, e.load + elfWord(e, e.load + 28) + i * 32 + field * 4);
}

inline unsigned elfPhnum(const ElfImage& e) {
    unsigned short n;
    memcpy(&n, e.bytes + 44, 2);
    return n;
}

/* True for a little-endian 32-bit ELF with sane program headers inside its first page. */
inline bool elfValid(const ElfImage& e) {
    const unsigned char* h = e.bytes;
    if (memcmp(h, "\x7f" "ELF", 4) || h[4] != 1 || h[5] != 1) return false;
    unsigned short size;
    memcpy(&size, h + 42, 2);
    unsigned phnum = elfPhnum(e), phoff = elfWord(e, e.load + 28);
    return size == 32 && phnum && phnum <= 32 && phoff >= 52 && phoff + phnum * 32 <= 0x1000;
}

/* Bytes readable from `addr` to the end of the file part of its PT_LOAD segment; 0 when no segment holds it.
 * `writable` (optional) tells whether that segment is writable and not under PT_GNU_RELRO. */
inline unsigned elfRoom(const ElfImage& e, unsigned addr, bool* writable = 0) {
    unsigned room = 0, phnum = elfPhnum(e);
    bool write = false, relro = false;
    for (unsigned i = 0; i < phnum; i++) {
        unsigned type = elfPhdr(e, i, 0), start = elfPhdr(e, i, 2), size = elfPhdr(e, i, 4);
        if (addr < start || addr - start >= size) continue;
        if (type == 1) room = size - (addr - start), write = (elfPhdr(e, i, 6) & 2) != 0;
        if (type == 0x6474e552u) relro = true;
    }
    if (writable) *writable = write && !relro;
    return room;
}

/* The value of the dynamic tag `tag`, 0 when absent. */
inline unsigned elfDynamic(const ElfImage& e, unsigned tag) {
    for (unsigned i = 0; i < elfPhnum(e); i++) {
        if (elfPhdr(e, i, 0) != 2) continue;
        unsigned at = elfPhdr(e, i, 2), room = elfRoom(e, at);
        for (unsigned n = 0; n + 8 <= room && elfWord(e, at + n); n += 8)
            if (elfWord(e, at + n) == tag) return elfWord(e, at + n + 4);
    }
    return 0;
}

/* True when the NUL-terminated string at `addr` is `name`. */
inline bool elfNameIs(const ElfImage& e, unsigned addr, const char* name) {
    unsigned length = strlen(name) + 1;
    return elfRoom(e, addr) >= length && !memcmp(e.bytes + (addr - e.load), name, length);
}

/* The address of the GOT slot of the PLT import `name` (R_ARM_JUMP_SLOT in DT_JMPREL), 0 when there is none. */
inline unsigned elfJumpSlot(const ElfImage& e, const char* name) {
    if (!elfValid(e) || elfDynamic(e, 20) != 17) return 0;               // DT_PLTREL must be DT_REL
    unsigned rel = elfDynamic(e, 23), size = elfDynamic(e, 2);           // DT_JMPREL, DT_PLTRELSZ
    unsigned symtab = elfDynamic(e, 6), strtab = elfDynamic(e, 5);       // DT_SYMTAB, DT_STRTAB
    if (!rel || !symtab || !strtab || elfRoom(e, rel) < size) return 0;
    for (unsigned at = rel; at + 8 <= rel + size; at += 8) {
        unsigned info = elfWord(e, at + 4), sym = symtab + (info >> 8) * 16;
        if ((info & 0xff) != 22 || elfRoom(e, sym) < 16) continue;      // R_ARM_JUMP_SLOT
        if (!elfNameIs(e, strtab + elfWord(e, sym), name)) continue;
        unsigned slot = elfWord(e, at);
        return (slot & 3) == 0 && elfRoom(e, slot) >= 4 ? slot : 0;
    }
    return 0;
}

/* ---- the stubs ----------------------------------------------------------------------------------------------- */

/* What a slot is pointed at: two instructions' worth of memory that stays mapped when the plugin goes. A plugin that
 * hooks after us keeps calling our stub for ever, so an unloading plugin sends its stub on to `before`. */
struct ControllerStub {
    unsigned jump;                // ldr pc, [pc, #-4]: goes to `target`
    volatile unsigned target;     // our wrapper, or `before` once the plugin is unloaded
    unsigned before;              // what the slot held when this stub took it
    unsigned magic;
};

static const unsigned kControllerJump = 0xe51ff004u, kControllerMagic = 0x6e627465u;

inline const ControllerStub* controllerStubAt(unsigned address) {
    return reinterpret_cast<const ControllerStub*>(static_cast<unsigned long>(address));
}

/* The function under the stubs of all plugins: libhmicom's pop, or the emulator's preload. */
inline unsigned controllerUnder(unsigned value, const ControllerStub* (*at)(unsigned) = &controllerStubAt) {
    for (int i = 0; i < 64 && value && !(value & 3); i++) {
        const ControllerStub* stub = at(value);
        if (stub->jump != kControllerJump || stub->magic != kControllerMagic) break;
        value = stub->before;
    }
    return value;
}

/* What the HMI's GOT slot of pop(unsigned) holds now, under the stubs of plugins; 0 when the import is not found. */
inline unsigned controllerSlotValue() {
    ElfImage image = {reinterpret_cast<const unsigned char*>(kControllerImage), kControllerImage};
    unsigned slot = elfJumpSlot(image, kControllerPops[1]);
    return slot ? controllerUnder(*reinterpret_cast<volatile unsigned*>(slot)) : 0;
}

/* True in the emulator: there its controller preload stands in front of libhmicom's pop, so the HMI's slot holds
 * neither libhmicom's function nor a lazy-binding stub inside the HMI image. On a unit it holds libhmicom's. */
inline bool controllerInterposed(unsigned value) {
    void* hmicom = dlopen("/opt/hmi/ID5/lib/libhmicom.so", QM_RTLD_NOW);   // loaded already: the same library
    void* own = hmicom ? dlsym(hmicom, kControllerPops[1]) : 0;
    ElfImage image = {reinterpret_cast<const unsigned char*>(kControllerImage), kControllerImage};
    unsigned lib = static_cast<unsigned>(reinterpret_cast<unsigned long>(own));
    return own && value && value != lib && !elfRoom(image, value);
}

/* The emulator's preload turns its bench panel on (hardware flag +0x30, then the display enable that sets +0x3d)
 * only in a pop the HMI makes itself, after the first key. With our wrapper in between that pop never comes: the
 * HMI then takes keys but ignores every turn of the knob. So there the hook waits until the panel is on, read from
 * the display service at the addresses of the emulator's HmiMain3D (X20511I), checked by its vtable. */
inline bool controllerReady() {
    if (!controllerInterposed(controllerSlotValue())) return true;
    typedef unsigned char** (*DisplayCache)();
    unsigned char** cache = reinterpret_cast<DisplayCache>(0x00250f90u)();
    unsigned char* display = cache ? cache[2] : 0;
    return display && *reinterpret_cast<unsigned*>(display) == 0x02a99cb8u && display[0x30] && display[0x3d];
}

/* ---- the event and the wrapper: internal linkage, or plugins would share one state through the linker -------- */

namespace {

/* True when `event` is a CHmiControllerEvent (by its RTTI name); fills its key code and pressed flag. */
inline bool controllerEvent(const void* event, unsigned* key, unsigned* pressed) {
    if (!event) return false;
    void* const* vtable = *static_cast<void* const* const*>(event);
    const void* typeinfo = vtable ? vtable[-1] : 0;
    const char* name = typeinfo ? static_cast<const char* const*>(typeinfo)[1] : 0;
    if (!name || strcmp(name, "19CHmiControllerEvent")) return false;
    const unsigned char* bytes = static_cast<const unsigned char*>(event);
    memcpy(key, bytes + 0x18, 4);
    *pressed = bytes[0x1c];
    return true;
}

struct ControllerState {
    ControllerHandler handler;
    ControllerIdle idle;
    void* volatile queues[4];     // the queues popped so far (one per thread of the HMI), for controllerWake
    ControllerPop before[2];      // what each slot held before us
    unsigned slot[2];             // the GOT slots, 0 = not patched
    ControllerStub* stubs;        // two, on a page of their own that is never unmapped
    volatile int busy;            // calls inside our wrappers right now
};

inline ControllerState& controllerState() {
    static ControllerState state;
    return state;
}

/* Keeps `queue` for controllerWake. The HMI has a few queues and never deletes one. */
inline void controllerRemember(void* queue) {
    ControllerState& s = controllerState();
    for (unsigned i = 0; i < sizeof s.queues / sizeof s.queues[0]; i++)
        if (s.queues[i] == queue || __sync_bool_compare_and_swap(&s.queues[i], static_cast<void*>(0), queue)) return;
}

/* Takes the place of pop(bool) (N = 0) or pop(unsigned) (N = 1): same registers, so one signature for both. */
template <int N>
void* controllerPop(void* queue, unsigned arg) {
    ControllerState& s = controllerState();
    __sync_fetch_and_add(&s.busy, 1);
    controllerRemember(queue);
    ControllerIdle idle = s.idle;
    if (idle) idle(queue);
    void* event = s.before[N](queue, arg);
    unsigned key, pressed;
    ControllerHandler handler = s.handler;
    if (handler && controllerEvent(event, &key, &pressed)) handler(key, pressed);
    __sync_fetch_and_sub(&s.busy, 1);
    return event;
}

#ifdef QNX_TARGET

inline unsigned controllerOurs(int i) {
    return reinterpret_cast<unsigned>(i ? &controllerPop<1> : &controllerPop<0>);
}

/* A page with the two stubs, or 0. It is mapped from a RAM file already written, so no instruction is ever stored
 * through the mapping (that would need a cache flush); `target` and `before` are data. Shared, so that storing them
 * does not make a new copy of the page. */
inline ControllerStub* controllerStubs() {
    static ControllerStub page[kTileStatePage / sizeof(ControllerStub)];
    for (int i = 0; i < 2; i++) page[i].jump = kControllerJump, page[i].magic = kControllerMagic;
    const char* path = "/dev/shmem/nbte-controller.page";
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return 0;
    bool written = write(fd, page, sizeof page) == static_cast<ssize_t>(sizeof page);
    void* mapped = written ? mmap(0, kTileStatePage, QM_PROT_READ | QM_PROT_WRITE | QM_PROT_EXEC, QM_MAP_SHARED, fd, 0)
                           : reinterpret_cast<void*>(-1);
    close(fd);
    unlink(path);
    return mapped == reinterpret_cast<void*>(-1) ? 0 : static_cast<ControllerStub*>(mapped);
}

/* One aligned word store into the GOT, or the RAM-file remap when the segment is read-only. */
inline bool controllerStore(unsigned slot, unsigned value, bool writable) {
    if (writable) {
        *reinterpret_cast<volatile unsigned*>(slot) = value;
        return true;
    }
    return !remapCodeWords(slot & ~(kTileStatePage - 1), &slot, &value, 1, QM_PROT_READ | QM_PROT_WRITE);
}

/* Makes a pop that waits for an event return without one, as the HMI's own threads do. From any thread. `queue` is what
 * the idle function was given; without it the pops of all queues seen return. */
inline void controllerWake(void* queue = 0) {
    typedef void (*Wakeup)(void* queue);
    static Wakeup wakeup = 0;
    if (!wakeup) {
        void* hmicom = dlopen("/opt/hmi/ID5/lib/libhmicom.so", QM_RTLD_NOW);   // loaded already
        wakeup = hmicom ? reinterpret_cast<Wakeup>(dlsym(hmicom, "_ZN14CHmiEventQueue14externalWakeupEv")) : 0;
    }
    ControllerState& s = controllerState();
    if (!wakeup) return;
    if (queue) return wakeup(queue);
    for (unsigned i = 0; i < sizeof s.queues / sizeof s.queues[0]; i++)
        if (s.queues[i]) wakeup(s.queues[i]);
}

/* Routes controller keys to `handler` as well, and calls `idle` before every pop; either may be 0. See the header for
 * the return values. */
inline int controllerPatch(ControllerHandler handler, void (*log)(const char*), ControllerIdle idle = 0) {
    char line[160];
    ControllerState& s = controllerState();
    ElfImage image = {reinterpret_cast<const unsigned char*>(kControllerImage), kControllerImage};
    unsigned slot[2] = {elfJumpSlot(image, kControllerPops[0]), elfJumpSlot(image, kControllerPops[1])};
    if (!slot[0] || !slot[1]) {
        if (log) log("controller: no CHmiEventQueue::pop import in the HMI: other firmware");
        return -1;
    }
    if (!s.stubs) s.stubs = controllerStubs();
    if (!s.stubs) {
        snprintf(line, sizeof line, "controller: no page for the stubs, errno %d", qm_errno);
        if (log) log(line);
        return -2;
    }
    s.handler = handler;
    s.idle = idle;
    for (int i = 0; i < 2; i++) {
        if (s.slot[i]) continue;                                        // patched already (same load)
        unsigned now = *reinterpret_cast<volatile unsigned*>(slot[i]);
        s.before[i] = reinterpret_cast<ControllerPop>(now);
        s.stubs[i].before = now;
        s.stubs[i].target = controllerOurs(i);
        bool writable;
        elfRoom(image, slot[i], &writable);
        if (!controllerStore(slot[i], reinterpret_cast<unsigned>(&s.stubs[i]), writable)) {
            snprintf(line, sizeof line, "controller: writing slot %08x failed, errno %d", slot[i], qm_errno);
            if (log) log(line);
            return -2;
        }
        s.slot[i] = slot[i];
    }
    snprintf(line, sizeof line, "controller: keys go to our handler too (slots %08x %08x)", slot[0], slot[1]);
    if (log) log(line);
    return 0;
}

/* Takes our wrapper out, then waits (up to 0.2 s) for calls in flight. A slot that still holds our stub gets its old
 * value back; under the stub of a plugin that hooked later ours stays and passes every call on. The stubs are given
 * up, never unmapped: the next patch makes new ones. */
inline void controllerUnpatch() {
    ControllerState& s = controllerState();
    s.handler = 0;
    s.idle = 0;
    for (int i = 0; i < 2; i++) {
        if (!s.slot[i]) continue;
        unsigned before = s.stubs[i].before;
        s.stubs[i].target = before;
        if (*reinterpret_cast<volatile unsigned*>(s.slot[i]) == reinterpret_cast<unsigned>(&s.stubs[i])) {
            bool writable;
            ElfImage image = {reinterpret_cast<const unsigned char*>(kControllerImage), kControllerImage};
            elfRoom(image, s.slot[i], &writable);
            controllerStore(s.slot[i], before, writable);
        }
        s.slot[i] = 0;
    }
    s.stubs = 0;
    for (int i = 0; i < 20 && s.busy; i++) {
        controllerWake();                                               // a waiting pop would return into freed code
        usleep(10000);
    }
}

#endif  // QNX_TARGET

}  // namespace
}  // namespace nbte

#endif  // NBTE_CONTROLLER_HPP
