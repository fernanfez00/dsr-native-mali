#pragma once
// Built-in cheats (settings menu, Cheats tab): switches and one-off actions on the player's own data, found in
// the game's code for each known build (1.0.0 5a797a3a, 1.0.3 6569410c and df3766a2). Applied once a game frame
// on the game's main thread (Tick, from the frame limiter). Unknown builds: Supported() is false, nothing happens.
//
// Where things are (the same in the three builds unless noted):
//   WorldChrMan (a global) + 0x60 -> the player (PlayerIns, the game's entity 10000; main+0x11cc30 in 1.0.3)
//   player + 0x388 / 0x38c HP / max HP, + 0x398 / 0x39c stamina / max ("HP : [%d / %d]" debug view)
//   player + 0x4b3 bit 0: "No Goods Consume" (items are not used up), + 0x508 -> PlayerGameData
//   PlayerGameData + 0x84 humanity (clamped 0..99 by the game), + 0x94 souls ("Player Game Data" debug view)
//   PlayerGameData + 0x2a0 (1.0.0: + 0x260) EquipGameData: inventory entries of 0x1c bytes (type, id, quantity,
//     ..., durability at + 0x14), the array at + 0x158 below the key-item split (+ 0x148), + 0x160 from it,
//     the last index at + 0x188 (main+0x251ba4 in 1.0.3 reads an equipped item's durability that way)
//   ChrDbg flags (a global block of bytes, the debug menu's "Player No Dead", "All No Arrow Consume", ...):
//     + 0 player no dead, + 4 no arrow consume, + 5 no spell-use consume

#include <string>

namespace dsr::cheats::builtin {

enum Toggle { kInfiniteHp, kInfiniteStamina, kItemsKept, kInfiniteSpells, kNoDurabilityLoss, kHumanity99, kKeepSouls,
              kToggles };
// settings.txt keys of the switches (cheat_inf_hp, ...), in Toggle order.
extern const char* const kKeys[kToggles];

// Picks the addresses for the running game's build (after the main module is loaded). False: unknown build.
bool Init();
bool Supported();
void Set(int toggle, bool on);
bool Get(int toggle);
// One-off actions, done at the next game frame: consumables and materials owned to 99, souls added, humanity set.
void ItemsTo99();
void AddSouls(int souls);
void SetHumanity(int humanity);
// Once a game frame, on the game's main thread.
void Tick();

}  // namespace dsr::cheats::builtin
