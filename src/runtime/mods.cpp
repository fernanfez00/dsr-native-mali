#include "runtime/mods.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

#include "common/log.h"
#include "loader/nso.h"
#include "runtime/runtime.h"

namespace dsr::mods {
namespace {
constexpr const char* kTag = "mods";

std::string Lower(std::string s) {
    for (char& c : s) c = char(tolower(static_cast<unsigned char>(c)));
    return s;
}

bool IsDir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::vector<std::string> SubDirs(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            if (IsDir(dir + "/" + e->d_name)) out.emplace_back(e->d_name);
        }
        closedir(d);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
    return out;
}

std::vector<std::string> Split(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == '|') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    for (std::string& x : out) {
        while (!x.empty() && isspace(static_cast<unsigned char>(x.back()))) x.pop_back();
        size_t b = 0;
        while (b < x.size() && isspace(static_cast<unsigned char>(x[b]))) b++;
        x = x.substr(b);
    }
    return out;
}

void Find(const std::string& dir, const std::string& id, int depth, std::vector<Mod>* out) {
    if (IsDir(dir + "/romfs") || IsDir(dir + "/exefs")) {
        out->push_back(Mod{id, dir, true});
        return;
    }
    if (depth >= 3) return;
    for (const std::string& s : SubDirs(dir)) Find(dir + "/" + s, id + "/" + s, depth + 1, out);
}

// Normalised game path: no leading '/', '/' separators, no "." or empty parts.
std::string Norm(const std::string& rel) {
    std::string out;
    std::string part;
    auto flush = [&] {
        if (!part.empty() && part != ".") {
            if (!out.empty()) out += '/';
            out += part;
        }
        part.clear();
    };
    for (char c : rel) {
        if (c == '/' || c == '\\') flush();
        else part += c;
    }
    flush();
    return out;
}

struct RomEntry {
    std::string host;
    int mod = 0;  // index into g_mods
};

std::mutex g_m;
std::vector<Mod> g_mods;                               // enabled, first wins
std::unordered_map<std::string, RomEntry> g_files;     // game path -> file or folder from a mod
std::unordered_map<std::string, std::string> g_lower;  // lower-case game path -> game path (case-insensitive fallback)
std::set<std::string> g_logged;

void Index(const std::string& dir, const std::string& rel, int mod, size_t* files) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
        const std::string host = dir + "/" + e->d_name;
        const std::string r = rel.empty() ? std::string(e->d_name) : rel + "/" + e->d_name;
        struct stat st;
        if (stat(host.c_str(), &st) != 0) continue;
        // Mods are indexed last-priority first: a higher one overwrites.
        g_files[r] = RomEntry{host, mod};
        g_lower[Lower(r)] = r;
        if (S_ISDIR(st.st_mode)) Index(host, r, mod, files);
        else ++*files;
    }
    closedir(d);
}

bool ReadAll(const std::string& path, std::vector<uint8_t>* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[1 << 16];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->insert(out->end(), buf, buf + n);
    fclose(f);
    return true;
}

std::string StripZeros(std::string s) {
    while (!s.empty() && s.back() == '0') s.pop_back();
    return s;
}

bool IsHex(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

// Writes a patch into the loaded main module: code and read-only data through WriteReadOnly, writable data
// directly. False if it falls outside the image.
bool Write(const BytePatch& p) {
    Runtime& rt = GetRuntime();
    if (p.bytes.empty()) return true;
    if (p.offset >= rt.main.size() || p.bytes.size() > rt.main.size() - p.offset) return false;
    if (rt.main.WriteReadOnly(p.offset, p.bytes.data(), p.bytes.size())) return true;
    if (p.offset < uint64_t(rt.main_nso.data.mem_offset)) return false;  // read-only part that could not be changed
    memcpy(reinterpret_cast<void*>(rt.main.base() + p.offset), p.bytes.data(), p.bytes.size());
    return true;
}
}  // namespace

std::vector<Mod> Scan(const std::string& root, const std::string& order, const std::string& off) {
    std::vector<Mod> found;
    if (root.empty()) return found;
    for (const std::string& s : SubDirs(root)) Find(root + "/" + s, s, 1, &found);
    const std::vector<std::string> ord = Split(order), offs = Split(off);
    std::vector<Mod> out;
    for (const std::string& id : ord)
        for (auto it = found.begin(); it != found.end(); ++it)
            if (it->id == id) {
                out.push_back(*it);
                found.erase(it);
                break;
            }
    out.insert(out.end(), found.begin(), found.end());
    for (Mod& m : out) m.enabled = std::find(offs.begin(), offs.end(), m.id) == offs.end();
    return out;
}

void Start(const std::string& root, const std::string& order, const std::string& off) {
    std::lock_guard<std::mutex> lk(g_m);
    g_mods.clear();
    g_files.clear();
    g_lower.clear();
    if (root.empty()) return;
    mkdir(root.c_str(), 0775);
    const std::vector<Mod> all = Scan(root, order, off);
    for (const Mod& m : all)
        if (m.enabled) g_mods.push_back(m);
    if (all.empty()) {
        LOGI(kTag, "no mods (put them in %s/<mod name>/romfs and exefs)", root.c_str());
        return;
    }
    std::vector<size_t> counts(g_mods.size(), 0);
    for (int i = int(g_mods.size()) - 1; i >= 0; --i) Index(g_mods[i].dir + "/romfs", "", i, &counts[i]);
    LOGI(kTag, "%zu mod(s) found, %zu on (first wins):", all.size(), g_mods.size());
    for (const Mod& m : all) {
        size_t n = 0;
        for (size_t i = 0; i < g_mods.size(); ++i)
            if (g_mods[i].id == m.id) n = counts[i];
        LOGI(kTag, "  %s: %s%s%s", m.id.c_str(), m.enabled ? "on" : "off",
             m.enabled ? (", " + std::to_string(n) + " game file(s)").c_str() : "",
             IsDir(m.dir + "/exefs") ? ", code patches folder" : "");
    }
}

bool FindRom(const std::string& rel, std::string* host) {
    std::lock_guard<std::mutex> lk(g_m);
    if (g_files.empty()) return false;
    const std::string r = Norm(rel);
    auto it = g_files.find(r);
    if (it == g_files.end()) {
        auto l = g_lower.find(Lower(r));
        if (l == g_lower.end()) return false;
        it = g_files.find(l->second);
        if (it == g_files.end()) return false;
    }
    *host = it->second.host;
    if (g_logged.size() < 200 && g_logged.insert(it->first).second)
        LOGI(kTag, "%s from mod %s", it->first.c_str(), g_mods[it->second.mod].id.c_str());
    return true;
}

std::vector<std::string> RomDirs(const std::string& rel) {
    std::lock_guard<std::mutex> lk(g_m);
    std::vector<std::string> out;
    const std::string r = Norm(rel);
    for (const Mod& m : g_mods) {
        const std::string d = r.empty() ? m.dir + "/romfs" : m.dir + "/romfs/" + r;
        if (IsDir(d)) out.push_back(d);
    }
    return out;
}

bool BuildIdMatches(const std::string& name, const std::string& build_id_hex) {
    const std::string a = StripZeros(Lower(name)), b = StripZeros(Lower(build_id_hex));
    if (!IsHex(a) || a.size() < 16 || b.size() < 16) return false;
    return a.compare(0, std::min(a.size(), b.size()), b, 0, std::min(a.size(), b.size())) == 0;
}

bool ParseIps(const std::vector<uint8_t>& f, std::vector<BytePatch>* out, std::string* err) {
    bool ips32;
    size_t p;
    if (f.size() >= 5 && !memcmp(f.data(), "IPS32", 5)) {
        ips32 = true;
        p = 5;
    } else if (f.size() >= 5 && !memcmp(f.data(), "PATCH", 5)) {
        ips32 = false;
        p = 5;
    } else {
        *err = "not an IPS file";
        return false;
    }
    const size_t off_len = ips32 ? 4 : 3;
    for (;;) {
        if (ips32 && p + 4 <= f.size() && !memcmp(&f[p], "EEOF", 4)) return true;
        if (!ips32 && p + 3 <= f.size() && !memcmp(&f[p], "EOF", 3)) return true;
        if (p + off_len + 2 > f.size()) {
            *err = "IPS file ends early";
            return false;
        }
        uint64_t off = 0;
        for (size_t i = 0; i < off_len; ++i) off = (off << 8) | f[p + i];
        p += off_len;
        size_t len = size_t(f[p]) << 8 | f[p + 1];
        p += 2;
        BytePatch bp;
        if (len == 0) {  // run: count, value
            if (p + 3 > f.size()) {
                *err = "IPS file ends early";
                return false;
            }
            const size_t count = size_t(f[p]) << 8 | f[p + 1];
            bp.bytes.assign(count, f[p + 2]);
            p += 3;
        } else {
            if (p + len > f.size()) {
                *err = "IPS file ends early";
                return false;
            }
            bp.bytes.assign(f.begin() + long(p), f.begin() + long(p + len));
            p += len;
        }
        if (off < 0x100) {
            *err = "IPS patch inside the NSO header";
            return false;
        }
        bp.offset = off - 0x100;
        out->push_back(std::move(bp));
    }
}

bool ParsePchtxt(const std::string& text, const std::string& build_id_hex, std::vector<BytePatch>* out,
                 std::string* err) {
    std::istringstream in(text);
    std::string line;
    bool for_us = false, enabled = true;
    int64_t shift = 0;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (const size_t c = line.find("//"); c != std::string::npos && line.find('"') > c) line.resize(c);
        while (!line.empty() && isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        size_t b = 0;
        while (b < line.size() && isspace(static_cast<unsigned char>(line[b]))) b++;
        line = line.substr(b);
        if (line.empty()) continue;
        if (line[0] == '@') {
            const std::string l = Lower(line);
            if (l.rfind("@nsobid-", 0) == 0) {
                for_us = BuildIdMatches(line.substr(8), build_id_hex);
            } else if (l.rfind("@flag offset_shift", 0) == 0) {
                shift = strtoll(line.c_str() + 18, nullptr, 0);
            } else if (l == "@enabled") {
                enabled = true;
            } else if (l == "@disabled") {
                enabled = false;
            } else if (l == "@stop") {
                break;
            }
            continue;
        }
        if (!for_us || !enabled) continue;
        std::istringstream ls(line);
        std::string off_s, val;
        ls >> off_s;
        std::getline(ls, val);
        b = 0;
        while (b < val.size() && isspace(static_cast<unsigned char>(val[b]))) b++;
        val = val.substr(b);
        if (!IsHex(off_s) || val.empty()) continue;  // other syntax: ignored
        BytePatch bp;
        const int64_t o = int64_t(strtoull(off_s.c_str(), nullptr, 16)) + shift - 0x100;
        if (o < 0) {
            *err = "line " + std::to_string(line_no) + ": offset inside the NSO header";
            return false;
        }
        bp.offset = uint64_t(o);
        if (val[0] == '"') {
            const size_t e = val.rfind('"');
            if (e == 0) {
                *err = "line " + std::to_string(line_no) + ": unterminated string";
                return false;
            }
            for (size_t i = 1; i < e; ++i) {
                char c = val[i];
                if (c == '\\' && i + 1 < e) {
                    c = val[++i];
                    if (c == 'n') c = '\n';
                    else if (c == 't') c = '\t';
                    else if (c == '0') c = '\0';
                }
                bp.bytes.push_back(uint8_t(c));
            }
        } else {
            std::string hex;
            for (char c : val)
                if (!isspace(static_cast<unsigned char>(c))) hex += c;
            if (!IsHex(hex) || hex.size() % 2) {
                *err = "line " + std::to_string(line_no) + ": not hex bytes";
                return false;
            }
            for (size_t i = 0; i < hex.size(); i += 2) bp.bytes.push_back(uint8_t(strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
        }
        out->push_back(std::move(bp));
    }
    return true;
}

void ApplyExefs(const std::string& build_id_hex) {
    std::vector<Mod> mods;
    {
        std::lock_guard<std::mutex> lk(g_m);
        mods = g_mods;
    }
    for (auto m = mods.rbegin(); m != mods.rend(); ++m) {
        const std::string dir = m->dir + "/exefs";
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        std::vector<std::string> names;
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') names.emplace_back(e->d_name);
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const std::string& name : names) {
            const size_t dot = name.rfind('.');
            if (dot == std::string::npos) continue;
            const std::string stem = name.substr(0, dot), ext = Lower(name.substr(dot + 1));
            std::vector<BytePatch> patches;
            std::string err;
            if (ext == "ips") {
                if (!BuildIdMatches(stem, build_id_hex)) {
                    LOGI(kTag, "%s: exefs/%s is for another game build: not applied", m->id.c_str(), name.c_str());
                    continue;
                }
                std::vector<uint8_t> f;
                if (!ReadAll(dir + "/" + name, &f) || !ParseIps(f, &patches, &err)) {
                    LOGW(kTag, "%s: exefs/%s: %s", m->id.c_str(), name.c_str(), err.empty() ? "unreadable" : err.c_str());
                    continue;
                }
            } else if (ext == "pchtxt") {
                std::vector<uint8_t> f;
                if (!ReadAll(dir + "/" + name, &f) ||
                    !ParsePchtxt(std::string(f.begin(), f.end()), build_id_hex, &patches, &err)) {
                    LOGW(kTag, "%s: exefs/%s: %s", m->id.c_str(), name.c_str(), err.empty() ? "unreadable" : err.c_str());
                    continue;
                }
                if (patches.empty()) {
                    LOGI(kTag, "%s: exefs/%s has no patches for this game build", m->id.c_str(), name.c_str());
                    continue;
                }
            } else {
                continue;
            }
            size_t ok = 0, bytes = 0;
            for (const BytePatch& p : patches)
                if (Write(p)) {
                    ok++;
                    bytes += p.bytes.size();
                }
            LOGI(kTag, "%s: exefs/%s: %zu of %zu patches applied (%zu bytes)", m->id.c_str(), name.c_str(), ok,
                 patches.size(), bytes);
        }
    }
}

}  // namespace dsr::mods
