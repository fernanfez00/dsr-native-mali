// Diagnostic for the texture cache builder (live control "tpfscan"): reads the game's archives (dvdbnd*.bdt in game_dir) once and writes a short report: which of
// their files are DCX containers and how they are compressed, what is inside (TPF texture files, BND4 archives that hold some), how much texture data there is
// (the size the texture cache would need), and the first bytes of some TPF headers (no texture data: only the header, which says each texture's size and
// format). The report is what a converter that builds the whole cache without playing is written from.
#pragma once
#include <string>

namespace dsr {
// Starts the scan on its own thread (one at a time); returns false when one is running. The report: out_path (tpfscan.txt in the app folder).
bool StartTpfScan(const std::string& game_dir, const std::string& out_path);
}  // namespace dsr
