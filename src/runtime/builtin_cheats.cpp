#include "runtime/builtin_cheats.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <unordered_map>

#include "common/log.h"
#include "hle/os/heap.h"
#include "runtime/runtime.h"

namespace dsr::cheats::builtin {
namespace {
constexpr const char* kTag = "cheats";

struct Build {
    const char* id;
    uint64_t wcm_got, wcm_var;     // WorldChrMan: the GOT slot the game loads it through, and the variable
    uint64_t dbg_got, dbg_var;     // ChrDbg flags: the same
    uint64_t egd_code;             // `ldr x8, [x20, #0x508]; add x0, x8, #egd` before an EquipGameData call
    uint32_t egd_word, egd;        // that add's instruction word, and the offset
};
constexpr Build kBuilds[] = {
    {"6569410c", 0x226e648, 0x22c3638, 0x2277030, 0x22c3668, 0x2fabd4, 0x910a8100, 0x2a0},
    {"df3766a2", 0x2272638, 0x22c7638, 0x227b020, 0x22c7668, 0x2fabd4, 0x910a8100, 0x2a0},
    {"5a797a3a", 0x227aa30, 0x22cf620, 0x22833f0, 0x22cf658, 0x305b30, 0x91098100, 0x260},
};
constexpr uint32_t kLdrPlayerGameData = 0xf9428688;  // ldr x8, [x20, #0x508]

const Build* g_b = nullptr;
uintptr_t g_base = 0;
std::atomic<uint32_t> g_on{0};
std::atomic<bool> g_items99{false};
std::atomic<int> g_add_souls{0};
std::atomic<int> g_set_humanity{-1};
uint32_t g_applied = 0;  // toggles whose game state was set (to undo when turned off)

template <typename T>
T* At(uint8_t* p, size_t off) {
    return reinterpret_cast<T*>(p + off);
}
bool Valid(const void* p, size_t size) {
    return p && hle::os::GuestHeapContains(p) &&
           hle::os::GuestHeapContains(static_cast<const uint8_t*>(p) + size - 1);
}
uint8_t* Ptr(uint8_t* p, size_t off) {
    if (!Valid(p, off + 8)) return nullptr;
    uint8_t* q = *At<uint8_t*>(p, off);
    return Valid(q, 0x10) ? q : nullptr;
}
uint8_t* Global(uint64_t var) { return *reinterpret_cast<uint8_t**>(g_base + var); }
uint8_t* Flags() { return reinterpret_cast<uint8_t*>(g_base + g_b->dbg_var); }

// Inventory entries (see the header): calls f(entry, index, key_item) for each one that looks like an item.
template <typename F>
void ForEachItem(uint8_t* pgd, F f) {
    uint8_t* egd = pgd + g_b->egd;
    if (!Valid(egd, 0x190)) return;
    const int32_t split = *At<int32_t>(egd, 0x148), last = *At<int32_t>(egd, 0x188);
    if (last < 0 || last > 8192 || split < 0) return;
    uint8_t* arr[2] = {*At<uint8_t*>(egd, 0x158), *At<uint8_t*>(egd, 0x160)};
    for (int32_t i = 0; i <= last; i++) {
        const bool key = i >= split;
        uint8_t* a = arr[key ? 1 : 0];
        if (!a) continue;
        uint8_t* e = a + size_t(i) * 0x1c;
        if (!Valid(e, 0x1c)) continue;
        const uint32_t type = *At<uint32_t>(e, 0);
        const int32_t id = *At<int32_t>(e, 4), qty = *At<int32_t>(e, 8);
        if ((type != 0 && type != 0x10000000 && type != 0x20000000 && type != 0x40000000) || id < 0 || qty < 1 ||
            qty > 9999)
            continue;
        f(e, i, key);
    }
}

struct Worn {
    int32_t id;
    int32_t best;
};
std::unordered_map<int32_t, Worn> g_worn;  // inventory index -> item and its highest durability seen
uint8_t* g_last_player = nullptr;
int32_t g_alive_souls = -1, g_alive_humanity = -1;
bool g_was_dead = false;
}  // namespace

const char* const kKeys[kToggles] = {"cheat_inf_hp",     "cheat_inf_stamina", "cheat_items_kept", "cheat_inf_spells",
                                     "cheat_durability", "cheat_humanity99",  "cheat_keep_souls"};

bool Init() {
    const Runtime& rt = GetRuntime();
    g_b = nullptr;
    for (const Build& b : kBuilds)
        if (rt.main_nso.build_id_hex.rfind(b.id, 0) == 0) {
            g_base = rt.main.base();
            const auto word = [&](uint64_t a) {
                return rt.main.Contains(g_base + a) ? *reinterpret_cast<const uint32_t*>(g_base + a) : 0u;
            };
            const auto got = [&](uint64_t a) { return *reinterpret_cast<const uint64_t*>(g_base + a); };
            if (got(b.wcm_got) != g_base + b.wcm_var || got(b.dbg_got) != g_base + b.dbg_var ||
                word(b.egd_code) != kLdrPlayerGameData || word(b.egd_code + 4) != b.egd_word) {
                LOGW(kTag, "built-in cheats: the game's code is not as expected (build %s): off", b.id);
                return false;
            }
            g_b = &b;
            LOGI(kTag, "built-in cheats available (build %s)", b.id);
            return true;
        }
    LOGI(kTag, "built-in cheats: not available for this game build");
    return false;
}

bool Supported() { return g_b != nullptr; }

void Set(int t, bool on) {
    if (t < 0 || t >= kToggles) return;
    const uint32_t bit = 1u << t;
    const uint32_t old = on ? g_on.fetch_or(bit) : g_on.fetch_and(~bit);
    if (bool(old & bit) != on && g_b) LOGI(kTag, "built-in cheat %s %s", kKeys[t], on ? "on" : "off");
}
bool Get(int t) { return t >= 0 && t < kToggles && (g_on.load() >> t & 1); }
void ItemsTo99() { g_items99 = true; }
void AddSouls(int souls) { g_add_souls += souls; }
void SetHumanity(int humanity) { g_set_humanity = std::clamp(humanity, 0, 99); }

void Tick() {
    if (!g_b) return;
    const uint32_t on = g_on.load(std::memory_order_relaxed);
    uint8_t* flags = Flags();
    // Global debug flags: set while on, cleared once when turned off.
    auto flag = [&](int t, size_t off) {
        const bool want = on >> t & 1;
        if (want) flags[off] = 1;
        else if (g_applied >> t & 1) flags[off] = 0;
    };
    flag(kInfiniteHp, 0);       // player no dead
    flag(kItemsKept, 4);        // no arrow consume
    flag(kInfiniteSpells, 5);   // no spell-use consume

    uint8_t* wcm = Global(g_b->wcm_var);
    uint8_t* player = wcm && Valid(wcm, 0x68) ? Ptr(wcm, 0x60) : nullptr;
    if (player && !Valid(player, 0x510)) player = nullptr;
    uint8_t* pgd = player ? Ptr(player, 0x508) : nullptr;
    if (pgd && !Valid(pgd, 0x2c0)) pgd = nullptr;
    if (player != g_last_player) {
        g_last_player = player;
        g_worn.clear();
    }
    if (player) {
        int32_t& hp = *At<int32_t>(player, 0x388);
        const int32_t max_hp = *At<int32_t>(player, 0x38c);
        if ((on >> kInfiniteHp & 1) && hp > 0 && max_hp > 0 && max_hp < 100000) hp = max_hp;
        int32_t& sp = *At<int32_t>(player, 0x398);
        const int32_t max_sp = *At<int32_t>(player, 0x39c);
        if ((on >> kInfiniteStamina & 1) && max_sp > 0 && max_sp < 10000) sp = max_sp;
        uint8_t& goods = *At<uint8_t>(player, 0x4b3);
        if (on >> kItemsKept & 1) goods |= 1;
        else if (g_applied >> kItemsKept & 1) goods &= uint8_t(~1);
    }
    if (pgd) {
        int32_t& humanity = *At<int32_t>(pgd, 0x84);
        int32_t& souls = *At<int32_t>(pgd, 0x94);
        if (on >> kHumanity99 & 1) humanity = 99;
        if (const int h = g_set_humanity.exchange(-1); h >= 0) {
            humanity = h;
            LOGI(kTag, "built-in cheat: humanity set to %d", h);
        }
        if (const int add = g_add_souls.exchange(0)) {
            souls = int32_t(std::min<int64_t>(int64_t(souls) + add, 999999999));
            LOGI(kTag, "built-in cheat: %d souls added (%d now)", add, souls);
        }
        // No soul loss on death: what the player had while alive comes back once alive again after a death.
        const bool dead = player && *At<int32_t>(player, 0x388) <= 0;
        if (on >> kKeepSouls & 1) {
            if (dead) {
                g_was_dead = true;
            } else if (player) {
                if (g_was_dead && g_alive_souls >= 0 && (souls < g_alive_souls || humanity < g_alive_humanity)) {
                    LOGI(kTag, "built-in cheat: souls (%d) and humanity (%d) given back after a death", g_alive_souls,
                         g_alive_humanity);
                    souls = std::max(souls, g_alive_souls);
                    humanity = std::max(humanity, g_alive_humanity);
                }
                g_was_dead = false;
                g_alive_souls = souls;
                g_alive_humanity = humanity;
            }
        } else {
            g_was_dead = false;
            g_alive_souls = g_alive_humanity = -1;
        }
        if (g_items99.exchange(false)) {
            int n = 0;
            ForEachItem(pgd, [&](uint8_t* e, int32_t, bool key) {
                const int32_t id = *At<int32_t>(e, 4);
                // Consumables and materials: goods below the key items, past the soapstones, signs and Estus
                // (ids under 216) and before keys and spells (2000 and up).
                if (key || *At<uint32_t>(e, 0) != 0x40000000 || id < 216 || id >= 2000) return;
                int32_t& qty = *At<int32_t>(e, 8);
                if (qty < 99) {
                    qty = 99;
                    n++;
                }
            });
            LOGI(kTag, "built-in cheat: %d kinds of consumables and materials set to 99", n);
        }
        if (on >> kNoDurabilityLoss & 1) {
            ForEachItem(pgd, [&](uint8_t* e, int32_t i, bool) {
                const uint32_t type = *At<uint32_t>(e, 0);
                if (type == 0x40000000) return;  // goods have no durability
                const int32_t id = *At<int32_t>(e, 4);
                int32_t& dur = *At<int32_t>(e, 0x14);
                auto it = g_worn.find(i);
                if (it == g_worn.end() || it->second.id != id) {
                    g_worn[i] = Worn{id, dur};
                } else if (dur < it->second.best) {
                    dur = it->second.best;  // worn: back to the highest seen (a repair raises it)
                } else {
                    it->second.best = dur;
                }
            });
        } else {
            g_worn.clear();
        }
    }
    g_applied = on;
}

}  // namespace dsr::cheats::builtin
