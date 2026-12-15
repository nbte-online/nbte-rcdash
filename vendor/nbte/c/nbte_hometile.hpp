/* nbte_hometile.hpp - declare one home tile per plugin, then compose a menu on the HMI thread.
 *   NBTE_HOME_TILE("Apps", "Apps", 57010, 750, 700)
 * Resolve nbte_home_tile_v1 on each plugin handle. Rebuild the registry before unloading any plugin.
 * Declarations and strings must live for the whole registry lifetime. No HMI or file access here.
 */
#ifndef NBTE_HOMETILE_HPP
#define NBTE_HOMETILE_HPP

namespace nbte {

/* All resource and action ids belong to app. The title is UTF-8. */
struct HomeTileSpec {
    const char* app;
    const char* title;
    unsigned picture;
    unsigned pad;
    unsigned action;
};

typedef const HomeTileSpec* (*HomeTileQuery)();

#define NBTE_HOME_TILE(app, title, picture, pad, action)                                      \
    extern "C" __attribute__((visibility("default"))) const nbte::HomeTileSpec* nbte_home_tile_v1() { \
        static const nbte::HomeTileSpec tile = {app, title, picture, pad, action};            \
        return &tile;                                                                         \
    }

/* Slot identity stays fixed when its widget changes. Render and dispatch through widget. */
struct HomeSlot {
    const HomeTileSpec* tile;
    const HomeTileSpec* widget;
};

/* Capacity is a caller budget. Configuration uses exact byte counts without a trailing NUL. */
template <unsigned Capacity> class HomeMenu {
    HomeSlot slots[Capacity] = {};
    unsigned count = 0;

    static bool valid(const char* name) {
        if (!name || !*name) return false;
        for (; *name; ++name) {
            char c = *name;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) continue;
            if (c != '_' && c != '-' && c != '.') return false;
        }
        return true;
    }

    unsigned find(const char* name, unsigned length = ~0u) const {
        if (!name) return count;
        for (unsigned i = 0; i < count; ++i) {
            const char* key = slots[i].tile->app;
            unsigned j = 0;
            while (j < length && key[j] && key[j] == name[j]) ++j;
            if (!key[j] && (j == length || (length == ~0u && !name[j]))) return i;
        }
        return count;
    }

    static bool append(char*& out, unsigned& room, const char* text) {
        while (*text) {
            if (!room) return false;
            *out++ = *text++;
            --room;
        }
        return true;
    }

public:
    unsigned size() const { return count; }
    const HomeSlot* at(unsigned i) const { return i < count ? &slots[i] : nullptr; }

    /* Add in discovery order. Each app starts with its own widget. */
    bool add(const HomeTileSpec& spec) {
        if (count == Capacity || !valid(spec.app) || find(spec.app) != count) return false;
        if (!spec.title || !*spec.title || !spec.picture || !spec.pad || !spec.action) return false;
        slots[count++] = {&spec, &spec};
        return true;
    }
    bool add(HomeTileSpec&&) = delete;

    /* Assign the provider's original widget, even if its own slot was reassigned. */
    bool choose(const char* tile, const char* provider) {
        unsigned i = find(tile), j = find(provider);
        if (i == count || j == count) return false;
        slots[i].widget = slots[j].tile;
        return true;
    }

    /* Move a slot with its selection, preserving the relative order of the rest. */
    bool move(unsigned from, unsigned to) {
        if (from >= count || to >= count) return false;
        HomeSlot slot = slots[from];
        while (from < to) {
            slots[from] = slots[from + 1];
            ++from;
        }
        while (from > to) {
            slots[from] = slots[from - 1];
            --from;
        }
        slots[to] = slot;
        return true;
    }

    /* Return bytes written or zero on failure (discard any partial output). */
    unsigned save(char* out, unsigned capacity) const {
        unsigned room = capacity;
        if (!out || !append(out, room, "HT1\n")) return 0;
        for (unsigned i = 0; i < count; ++i) {
            if (!append(out, room, slots[i].tile->app) || !append(out, room, "=") ||
                !append(out, room, slots[i].widget->app) || !append(out, room, "\n")) return 0;
        }
        return capacity - room;
    }

    /* Require a complete permutation of installed apps. A stale or broken snapshot changes nothing. */
    bool restore(const char* data, unsigned length) {
        if (!data || length < 4 || data[0] != 'H' || data[1] != 'T' || data[2] != '1' || data[3] != '\n')
            return false;
        HomeMenu next;
        unsigned pos = 4;
        while (pos < length) {
            unsigned start = pos;
            while (pos < length && data[pos] != '=') ++pos;
            unsigned tile = find(data + start, pos - start);
            if (pos == length || tile == count || !next.add(*slots[tile].tile)) return false;
            start = ++pos;
            while (pos < length && data[pos] != '\n') ++pos;
            unsigned widget = find(data + start, pos - start);
            if (pos == length || widget == count) return false;
            next.slots[next.count - 1].widget = slots[widget].tile;
            ++pos;
        }
        if (next.count != count) return false;
        *this = next;
        return true;
    }
};

}  // namespace nbte
#endif
