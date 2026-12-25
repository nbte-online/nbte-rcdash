/* nbte_firmware.hpp - check that HmiMain3D is the build a plugin's fixed addresses were taken from.
 *
 * Why: a plugin that calls HmiMain3D code or reads its objects by address (pad cards, state hooks) is only right on
 * the firmware those addresses came from. On another build the same call jumps into the middle of some other
 * function and the HMI crashes, often at start, before the owner can reach any switch. So a feature checks every
 * address it uses before its first call, and stays off when one word differs.
 *
 * How: a table of {address, word} pairs, taken from the firmware the feature was made on (the first instructions of
 * each called function, the slots read from each vtable). A word is read only when /proc/self/as lists a readable
 * mapping that holds it, so a smaller binary or another memory layout gives "other firmware", never a fault.
 *
 *   static const nbte::FirmwareWord kCards[] = {{0x0395b1c, 0xe92d4830u}, {0x2abb674, 0x00395580u}};
 *   unsigned bad = 0;
 *   if (!nbte::firmwareMatches(kCards, sizeof kCards / sizeof kCards[0], &bad)) log("other firmware at %08x", bad);
 *
 * The result does not change while the process lives: call it once and keep it.
 */
#ifndef NBTE_FIRMWARE_HPP
#define NBTE_FIRMWARE_HPP

#ifdef QNX_TARGET
#include "qnxmini.h"
#endif

namespace nbte {

struct FirmwareWord {
    unsigned address;   // where the word is in HmiMain3D's memory
    unsigned value;     // the word on the firmware the feature was made on
};

/* Index of the first entry whose word differs from what `read(address, &word)` gives (or that `read` cannot give),
 * or `count` when all match. `read` returns false for an address it cannot read. Kept apart for host tests. */
template <class Reader>
unsigned firmwareMismatch(const FirmwareWord* words, unsigned count, Reader read) {
    for (unsigned i = 0; i < count; i++) {
        unsigned word = 0;
        if ((words[i].address & 3) || !read(words[i].address, &word) || word != words[i].value) return i;
    }
    return count;
}

#ifdef QNX_TARGET

static const int kFirmwareMapInfo = 0x40300814;   // DCMD_PROC_MAPINFO, as nbte_hmiscan.hpp uses it
static const unsigned kFirmwareMapWords = 12;     // one procfs map entry: 48 bytes
static const unsigned kFirmwareMapMax = 4096;

/* The procfs map list, read once per check (static: a few thousand entries do not belong on a plugin stack). */
inline unsigned* firmwareMapEntries() {
    static unsigned entries[kFirmwareMapMax * kFirmwareMapWords];
    return entries;
}

/* Reads words of the own process, but only from mappings that /proc/self/as lists as readable. */
class MappedReader {
public:
    MappedReader() : m_entries(firmwareMapEntries()), m_count(0) {
        int fd = open("/proc/self/as", O_RDONLY);
        if (fd < 0) return;
        int total = 0;
        if (devctl(fd, kFirmwareMapInfo, m_entries, kFirmwareMapMax * kFirmwareMapWords * 4, &total) == 0 && total > 0)
            m_count = (unsigned)total < kFirmwareMapMax ? (unsigned)total : kFirmwareMapMax;
        close(fd);
    }
    bool operator()(unsigned address, unsigned* word) const {
        for (unsigned i = 0; i < m_count; i++) {
            const unsigned* entry = m_entries + i * kFirmwareMapWords;
            unsigned begin = entry[0], size = entry[2], flags = entry[4];
            if (entry[1] || entry[3] || !(flags & QM_PROT_READ)) continue;
            if (size >= 4 && address >= begin && address - begin <= size - 4) {
                *word = *reinterpret_cast<const unsigned*>(address);
                return true;
            }
        }
        return false;
    }

private:
    unsigned* m_entries;
    unsigned m_count;
};

/* True when every word of `words` is as listed; otherwise false, with the first address that differs in `*bad`. */
inline bool firmwareMatches(const FirmwareWord* words, unsigned count, unsigned* bad) {
    MappedReader reader;
    unsigned i = firmwareMismatch(words, count, reader);
    if (i == count) return true;
    if (bad) *bad = words[i].address;
    return false;
}

#endif  // QNX_TARGET

}   // namespace nbte

#endif  // NBTE_FIRMWARE_HPP
