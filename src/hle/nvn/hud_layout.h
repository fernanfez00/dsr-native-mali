#pragma once
// The player's HUD layout (settings.txt hud_pos_tl / _tr / _bl / _br / _bc, edited from the settings menu's
// "Edit HUD"): each zone of the game's HUD can be moved and resized, like the touch controls.
//
// The game lays its HUD out for a 1280x720 screen. A 2D HUD draw belongs to the zone its vertices' centre falls in:
//   tl  top left      (life / stamina bars)       pivot: the top left corner
//   tr  top right                                 pivot: the top right corner
//   bl  bottom left   (equipped items)            pivot: the bottom left corner
//   br  bottom right  (souls)                     pivot: the bottom right corner
//   bc  bottom centre (boss bar)                  pivot: the bottom centre
// A zone's value is `dx,dy,size`: dx / dy = how far it moved from where the game puts it, in 1280x720 layout
// units (positive = right / down); size = 1 as the game draws it. The zone grows and shrinks around its pivot, so a
// bigger corner zone stays in its corner. Draws that fall in no zone (centre of the screen: prompts, messages,
// menus) stay where the game puts them.
//
// Written by the settings code (any thread), read by the renderer for every HUD draw: plain atomics, no locks.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dsr::hud {

constexpr int kGroups = 5;
constexpr float kSizeMin = 0.5f, kSizeMax = 2.0f;

struct GroupDef {
    const char* key;  // settings.txt: hud_pos_<key>
    float px, py;     // pivot, in 1280x720 layout units
};
inline constexpr GroupDef kDefs[kGroups] = {
    {"tl", 0.0f, 0.0f}, {"tr", 1280.0f, 0.0f}, {"bl", 0.0f, 720.0f}, {"br", 1280.0f, 720.0f}, {"bc", 640.0f, 720.0f},
};

/** The zone a point of the 1280x720 layout is in, or -1 (not a zone the player can move). */
inline int GroupAt(float cx, float cy) {
    if (cy < 240.0f) return cx < 640.0f ? 0 : 1;
    if (cy >= 580.0f && cx >= 427.0f && cx < 853.0f) return 4;  // before the corners: the boss bar's strip
    if (cy >= 400.0f) {
        if (cx < 427.0f) return 2;
        if (cx >= 853.0f) return 3;
    }
    return -1;
}

struct Xf {
    float dx, dy, size;
};

namespace detail {
struct State {
    std::atomic<float> dx[kGroups], dy[kGroups], size[kGroups];
    std::atomic<bool> active{false};  // any zone differs from the game's layout
    State() {
        for (int i = 0; i < kGroups; i++) {
            dx[i].store(0.0f);
            dy[i].store(0.0f);
            size[i].store(1.0f);
        }
    }
};
inline State& S() {
    static State s;
    return s;
}
inline void Refresh() {
    State& s = S();
    bool any = false;
    for (int i = 0; i < kGroups; i++)
        any |= std::fabs(s.dx[i].load()) > 0.01f || std::fabs(s.dy[i].load()) > 0.01f ||
               std::fabs(s.size[i].load() - 1.0f) > 0.001f;
    s.active.store(any);
}
}  // namespace detail

/** Whether any zone has been moved or resized (the renderer skips the HUD work while none has). */
inline bool Active() { return detail::S().active.load(std::memory_order_relaxed); }

inline Xf Get(int g) {
    detail::State& s = detail::S();
    return {s.dx[g].load(std::memory_order_relaxed), s.dy[g].load(std::memory_order_relaxed),
            s.size[g].load(std::memory_order_relaxed)};
}

/** Sets one zone from its settings.txt text ("dx,dy,size"; empty = the game's own layout). False if the key or the
 *  text is not understood (the zone is left as it was). `key` is the part after hud_pos_. */
inline bool Set(const char* key, const char* value) {
    int g = -1;
    for (int i = 0; i < kGroups; i++)
        if (!strcmp(key, kDefs[i].key)) g = i;
    if (g < 0) return false;
    float dx = 0.0f, dy = 0.0f, size = 1.0f;
    if (value && *value) {
        if (sscanf(value, "%f,%f,%f", &dx, &dy, &size) < 2) return false;  // the size may be left out
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(size)) return false;
    }
    detail::State& s = detail::S();
    s.dx[g].store(std::clamp(dx, -1280.0f, 1280.0f));
    s.dy[g].store(std::clamp(dy, -720.0f, 720.0f));
    s.size[g].store(std::clamp(size, kSizeMin, kSizeMax));
    detail::Refresh();
    return true;
}

/** Sets a zone from a settings key like "hud_pos_tl" (false if it is not one). */
inline bool SetFromSetting(const char* setting, const char* value) {
    static constexpr char kPrefix[] = "hud_pos_";
    if (strncmp(setting, kPrefix, sizeof(kPrefix) - 1) != 0) return false;
    return Set(setting + sizeof(kPrefix) - 1, value);
}

}  // namespace dsr::hud
