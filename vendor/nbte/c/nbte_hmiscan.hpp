/* nbte_hmiscan.hpp - find a live C++ object of HmiMain3D by its vtable pointers (plugins run inside HmiMain3D).
 *
 * Why: some HMI services (CRhmiPadService, the service behind plugin pads) are reached by no global pointer a plugin
 * can read. Their objects sit on the heap; the first words of an object with several bases are its vtable pointers,
 * a sequence that no other data has. So the writable mappings of the own process are scanned for that sequence.
 *
 * How: the map list comes from procfs (devctl DCMD_PROC_MAPINFO on /proc/self/as, code read from the firmware's
 * pidin); each entry is 48 bytes: vaddr (64 bit), size (64 bit), flags (the PROT_* bits), then fields not used here.
 * Only mappings that are readable and writable and not executable are read, so no device or code page is touched.
 *
 *   static const unsigned kPadService[] = {0x2d7ba18, 0x2d7ba70, 0x2d7ba88};
 *   unsigned found[4];
 *   unsigned n = nbte::findObjects(kPadService, 3, found, 4);   // number found, addresses in `found`
 *
 * A scan of the whole HMI heap takes a few hundred milliseconds: run it once, not per frame. The addresses are only
 * valid while the object lives; check the vtable words again before each use (objectAlive).
 */
#ifndef NBTE_HMISCAN_HPP
#define NBTE_HMISCAN_HPP

#include "qnxmini.h"

namespace nbte {

static const int kMapInfoCommand = 0x40300814;    // DCMD_PROC_MAPINFO, as built into the firmware's pidin
static const unsigned kMapInfoWords = 12;         // one procfs map entry: 48 bytes
static const unsigned kMapInfoMax = 4096;         // entries read at most (the HMI has about a thousand)

/* True when the mapping flags of a map entry name plain data: read and write, no execute. */
inline bool scanMappingOk(unsigned flags) {
    return (flags & QM_PROT_READ) && (flags & QM_PROT_WRITE) && !(flags & QM_PROT_EXEC);
}

/* True when `object` still starts with the `count` words of `vtables`. */
inline bool objectAlive(unsigned object, const unsigned* vtables, unsigned count) {
    if (!object || (object & 3)) return false;
    const unsigned* words = reinterpret_cast<const unsigned*>(object);
    for (unsigned i = 0; i < count; i++)
        if (words[i] != vtables[i]) return false;
    return true;
}

#ifdef QNX_TARGET

/* Addresses in [begin, end) that start with `vtables` go to `found` (up to `cap`); returns the new count. */
inline unsigned scanRange(unsigned begin, unsigned end, const unsigned* vtables, unsigned count, unsigned* found,
                          unsigned n, unsigned cap) {
    const unsigned* word = reinterpret_cast<const unsigned*>(begin);
    const unsigned* last = reinterpret_cast<const unsigned*>(end) - count;
    for (; word <= last && n < cap; word++)
        if (*word == vtables[0] && objectAlive(reinterpret_cast<unsigned>(word), vtables, count))
            found[n++] = reinterpret_cast<unsigned>(word);
    return n;
}

/* The objects of the own process that start with the `count` words of `vtables`; returns how many were found. */
inline unsigned findObjects(const unsigned* vtables, unsigned count, unsigned* found, unsigned cap) {
    static unsigned entries[kMapInfoMax * kMapInfoWords];
    int fd = open("/proc/self/as", O_RDONLY);
    if (fd < 0) return 0;
    int total = 0;
    int code = devctl(fd, kMapInfoCommand, entries, sizeof entries, &total);
    close(fd);
    if (code != 0 || total <= 0) return 0;
    unsigned n = 0;
    unsigned own = reinterpret_cast<unsigned>(entries);
    for (unsigned i = 0; i < (unsigned)total && i < kMapInfoMax && n < cap; i++) {
        const unsigned* entry = entries + i * kMapInfoWords;
        unsigned begin = entry[0], size = entry[2], flags = entry[4];
        if (entry[1] || entry[3] || !scanMappingOk(flags)) continue;
        if (own >= begin && own - begin < size) continue;    // the map list itself holds the words searched for
        n = scanRange(begin, begin + size, vtables, count, found, n, cap);
    }
    return n;
}

#endif  // QNX_TARGET

}   // namespace nbte

#endif
