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
 * The words are copied through /proc/self/as, never read in place: other HMI threads free heap pages while the scan
 * runs, and a page that is gone is a failed read there but a crash of the whole HMI in place.
 *
 *   static const unsigned kPadService[] = {0x2d7ba18, 0x2d7ba70, 0x2d7ba88};
 *   unsigned found[4];
 *   unsigned n = nbte::findObjects(kPadService, 3, found, 4);   // number found, addresses in `found`
 *
 * A scan of the whole HMI heap takes 1.1 to 1.5 seconds in the emulator: run it once, off the HMI thread. The
 * addresses are only valid while the object lives; check the vtable words again before each use (objectAlive).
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

static const unsigned kScanChunkWords = 4096;    // copied at a time: 16 KB
static const unsigned kScanPage = 4096;          // bytes skipped when a page cannot be read

/* What a scan needs in memory. One object, so the mapping that holds the copies is known and left out. */
struct ScanMemory {
    unsigned entries[kMapInfoMax * kMapInfoWords];
    unsigned chunk[kScanChunkWords];
};

/* Addresses in [begin, end) that start with `vtables` go to `found` (up to `cap`); returns the new count. */
inline unsigned scanRange(int fd, unsigned* chunk, unsigned begin, unsigned end, const unsigned* vtables,
                          unsigned count, unsigned* found, unsigned n, unsigned cap) {
    unsigned at = begin;
    while (n < cap && at < end && end - at >= count * 4) {
        unsigned size = end - at < kScanChunkWords * 4 ? end - at : kScanChunkWords * 4;
        int got = lseek(fd, (off_t)at, SEEK_SET) == (off_t)at ? (int)read(fd, chunk, size) : -1;
        unsigned words = got > 0 ? (unsigned)got / 4 : 0;
        if (words < count) {                             // freed since the map list was read
            at = (at / kScanPage + 1) * kScanPage;
            continue;
        }
        for (unsigned i = 0; i + count <= words && n < cap; i++)
            if (chunk[i] == vtables[0] && objectAlive(reinterpret_cast<unsigned>(chunk + i), vtables, count))
                found[n++] = at + i * 4;
        at += (words - count + 1) * 4;                   // an object may cross the end of a chunk
    }
    return n;
}

/* The objects of the own process that start with the `count` words of `vtables`; returns how many were found. */
inline unsigned findObjects(const unsigned* vtables, unsigned count, unsigned* found, unsigned cap) {
    static ScanMemory memory;
    unsigned* entries = memory.entries;
    int fd = open("/proc/self/as", O_RDONLY);
    if (fd < 0) return 0;
    int total = 0;
    int code = devctl(fd, kMapInfoCommand, entries, sizeof memory.entries, &total);
    if (code != 0 || total <= 0) {
        close(fd);
        return 0;
    }
    unsigned n = 0;
    unsigned own = reinterpret_cast<unsigned>(entries);
    for (unsigned i = 0; i < (unsigned)total && i < kMapInfoMax && n < cap; i++) {
        const unsigned* entry = entries + i * kMapInfoWords;
        unsigned begin = entry[0], size = entry[2], flags = entry[4];
        if (entry[1] || entry[3] || !scanMappingOk(flags)) continue;
        if (own >= begin && own - begin < size) continue;    // the map list itself holds the words searched for
        n = scanRange(fd, memory.chunk, begin, begin + size, vtables, count, found, n, cap);
    }
    close(fd);
    memset(memory.chunk, 0, sizeof memory.chunk);        // another plugin's scan must not find these copies
    return n;
}

#endif  // QNX_TARGET

}   // namespace nbte

#endif
