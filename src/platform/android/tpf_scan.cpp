#include "platform/android/tpf_scan.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "common/log.h"

namespace dsr {
namespace {

constexpr const char* kTag = "tpfscan";
constexpr size_t kChunk = 8u << 20;
constexpr size_t kPeek = 16u << 10;  // the start of each container is inflated this far to see what it holds

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

std::string Hex(const uint8_t* p, size_t n) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n; i++) {
        snprintf(b, sizeof b, "%02x", p[i]);
        s += b;
        if (i % 16 == 15 && i + 1 < n) s += "\n      ";
        else if (i + 1 < n) s += ' ';
    }
    return s;
}

std::string Magic(const uint8_t* p, size_t n) {
    if (n < 4) return "short";
    std::string m;
    for (int i = 0; i < 4; i++) m += (p[i] >= 32 && p[i] < 127) ? char(p[i]) : '.';
    return m;
}

struct Sample {
    uint64_t file_off = 0;
    std::string file, method;
    uint32_t usize = 0, csize = 0;
    std::string head;  // hex of the container's header and the start of its payload
};

struct Report {
    std::map<std::string, uint64_t> kinds;       // "method magic" -> files
    std::map<std::string, uint64_t> kind_bytes;  // "method magic" -> uncompressed bytes
    uint64_t dcx = 0, bad_dcx = 0, tpf = 0, tpf_bytes = 0, bnd4 = 0, bnd4_with_tpf = 0, inflate_fail = 0;
    std::vector<Sample> tpf_first, tpf_large, bnd_first, other_first;
    std::vector<std::string> dcx_headers;  // the first few DCX headers, whole
    std::vector<std::string> files;        // what is in the game folder
    std::vector<std::string> notes;
};

// Inflates the start of a zlib stream: up to max bytes of output
size_t InflateStart(const uint8_t* in, size_t in_len, uint8_t* out, size_t max) {
    z_stream z;
    memset(&z, 0, sizeof z);
    if (inflateInit(&z) != Z_OK) return 0;
    z.next_in = const_cast<uint8_t*>(in);
    z.avail_in = uInt(in_len);
    z.next_out = out;
    z.avail_out = uInt(max);
    int r = inflate(&z, Z_SYNC_FLUSH);
    size_t got = max - z.avail_out;
    inflateEnd(&z);
    return (r == Z_OK || r == Z_STREAM_END || r == Z_BUF_ERROR) ? got : 0;
}

void AddSample(std::vector<Sample>& v, size_t cap, Sample s) {
    if (v.size() < cap) v.push_back(std::move(s));
}

void ScanFile(const std::string& path, const std::string& name, Report& rep, uint64_t& scanned, std::atomic<bool>& stop) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        rep.notes.push_back("cannot open " + name);
        return;
    }
    struct stat sb;
    fstat(fd, &sb);
    std::vector<uint8_t> buf(kChunk + 64);
    uint64_t off = 0;
    uint64_t found_here = 0;
    auto last_log = std::chrono::steady_clock::now();
    {
        uint8_t head[64];
        if (pread(fd, head, sizeof head, 0) == ssize_t(sizeof head)) rep.notes.push_back(name + " starts: " + Hex(head, 32));
    }
    while (off < uint64_t(sb.st_size) && !stop.load()) {
        ssize_t n = pread(fd, buf.data(), kChunk + 64, off);
        if (n <= 0) break;
        const size_t limit = size_t(n) > 64 && off + uint64_t(n) < uint64_t(sb.st_size) ? size_t(n) - 64 : size_t(n);
        for (size_t i = 0; i + 4 <= limit; i++) {
            if (buf[i] != 'D' || buf[i + 1] != 'C' || buf[i + 2] != 'X' || buf[i + 3] != 0) continue;
            const uint64_t at = off + i;
            uint8_t h[0x80];
            if (pread(fd, h, sizeof h, off_t(at)) < 0x50) continue;
            if (memcmp(h + 0x18, "DCS", 3) != 0 || memcmp(h + 0x24, "DCP", 3) != 0) {
                rep.bad_dcx++;
                continue;
            }
            rep.dcx++;
            found_here++;
            const uint32_t usize = Be32(h + 0x1C), csize = Be32(h + 0x20);
            std::string method(reinterpret_cast<const char*>(h + 0x28), 4);
            if (rep.dcx_headers.size() < 3) rep.dcx_headers.push_back(name + " @" + std::to_string(at) + ":\n      " + Hex(h, 0x60));
            size_t data_off = 0x4C;
            for (size_t k = 0x30; k + 8 <= 0x70; k++)
                if (memcmp(h + k, "DCA", 3) == 0 && h[k + 3] == 0) {
                    data_off = k + Be32(h + k + 4);
                    break;
                }
            std::string key = method + " ";
            uint8_t out[kPeek];
            size_t got = 0;
            if (method == "DFLT") {
                std::vector<uint8_t> in(std::min<size_t>(kPeek, csize ? csize : kPeek));
                ssize_t rn = pread(fd, in.data(), in.size(), off_t(at + data_off));
                if (rn > 0) got = InflateStart(in.data(), size_t(rn), out, sizeof out);
                if (!got) rep.inflate_fail++;
            }
            const std::string magic = got ? Magic(out, got) : "unread";
            key += magic;
            rep.kinds[key]++;
            rep.kind_bytes[key] += usize;
            Sample s;
            s.file = name;
            s.file_off = at;
            s.method = method;
            s.usize = usize;
            s.csize = csize;
            if (got) s.head = Hex(out, std::min<size_t>(got, magic == "BND4" ? 0xA0 : 0xC0));
            if (magic == "TPF.") {
                rep.tpf++;
                rep.tpf_bytes += usize;
                AddSample(rep.tpf_first, 8, s);
                // the largest ones (headers of big, many-level textures)
                if (rep.tpf_large.size() < 4) rep.tpf_large.push_back(s);
                else {
                    auto mn = std::min_element(rep.tpf_large.begin(), rep.tpf_large.end(), [](const Sample& a, const Sample& b) { return a.usize < b.usize; });
                    if (usize > mn->usize) *mn = s;
                }
            } else if (magic == "BND4") {
                rep.bnd4++;
                bool has = false;
                for (size_t k = 0; k + 8 <= got && !has; k++)
                    if (out[k] == '.' && out[k + 1] == 0 && (out[k + 2] | 0x20) == 't' && out[k + 3] == 0 && (out[k + 4] | 0x20) == 'p' && out[k + 5] == 0 && (out[k + 6] | 0x20) == 'f' && out[k + 7] == 0) has = true;
                if (has) rep.bnd4_with_tpf++;
                AddSample(has ? rep.bnd_first : rep.other_first, 6, s);
            } else {
                AddSample(rep.other_first, 6, s);
            }
        }
        scanned += uint64_t(limit);
        off += limit;
        auto now = std::chrono::steady_clock::now();
        if (now - last_log > std::chrono::seconds(20)) {
            last_log = now;
            LOGI(kTag, "%s: %.0f of %.0f MB, %llu containers so far (%llu TPF, %llu BND4)", name.c_str(), off / 1048576.0, double(sb.st_size) / 1048576.0,
                 (unsigned long long)rep.dcx, (unsigned long long)rep.tpf, (unsigned long long)rep.bnd4);
        }
    }
    if (!found_here) rep.notes.push_back(name + ": no DCX container found (encrypted or another layout)");
    close(fd);
}

void Write(const std::string& path, const Report& r, uint64_t scanned, double secs, bool done) {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return;
    fprintf(f, "tpfscan %s: %.0f MB read in %.0f s\n", done ? "finished" : "partial", scanned / 1048576.0, secs);
    fprintf(f, "DCX containers: %llu (%llu with another header), inflate failures: %llu\n", (unsigned long long)r.dcx, (unsigned long long)r.bad_dcx, (unsigned long long)r.inflate_fail);
    fprintf(f, "TPF files: %llu, %.0f MB uncompressed; BND4 archives: %llu (%llu name a .tpf)\n", (unsigned long long)r.tpf, r.tpf_bytes / 1048576.0, (unsigned long long)r.bnd4,
            (unsigned long long)r.bnd4_with_tpf);
    fprintf(f, "\nBy compression and what is inside (files, MB uncompressed):\n");
    for (const auto& kv : r.kinds) fprintf(f, "  %-14s %8llu  %9.0f\n", kv.first.c_str(), (unsigned long long)kv.second, r.kind_bytes.at(kv.first) / 1048576.0);
    fprintf(f, "\nGame folder:\n");
    for (const auto& s : r.files) fprintf(f, "  %s\n", s.c_str());
    fprintf(f, "\nNotes:\n");
    for (const auto& s : r.notes) fprintf(f, "  %s\n", s.c_str());
    fprintf(f, "\nFirst DCX headers:\n");
    for (const auto& s : r.dcx_headers) fprintf(f, "  %s\n", s.c_str());
    auto dump = [&](const char* title, const std::vector<Sample>& v) {
        fprintf(f, "\n%s:\n", title);
        for (const auto& s : v)
            fprintf(f, "  %s @%llu %s, %u -> %u bytes\n      %s\n", s.file.c_str(), (unsigned long long)s.file_off, s.method.c_str(), s.csize, s.usize, s.head.c_str());
    };
    dump("First TPF files (header bytes)", r.tpf_first);
    dump("Largest TPF files (header bytes)", r.tpf_large);
    dump("BND4 archives that name a .tpf (header bytes)", r.bnd_first);
    dump("Other containers", r.other_first);
    fclose(f);
}

std::atomic<bool> g_running{false};
std::atomic<bool> g_stop{false};

}  // namespace

bool HasArchives(const std::string& dir) {
    if (dir.empty()) return false;
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    bool has = false;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() > 10 && n.compare(0, 6, "dvdbnd") == 0 && n.compare(n.size() - 4, 4, ".bdt") == 0) has = true;
    }
    closedir(d);
    return has;
}

bool StartTpfScan(std::function<std::string()> game_dir_fn, const std::string& out_path) {
    if (g_running.exchange(true)) return false;
    std::thread([game_dir_fn, out_path] {
        std::string game_dir;
        for (int i = 0; i < 600; i++) {
            game_dir = game_dir_fn();
            if (HasArchives(game_dir)) break;
            if (i == 0) LOGI(kTag, "texture archive scan: waiting for the game folder (dvdbnd*.bdt)");
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        const auto t0 = std::chrono::steady_clock::now();
        Report rep;
        uint64_t scanned = 0;
        std::vector<std::string> bdts;
        if (DIR* d = opendir(game_dir.c_str())) {
            while (dirent* e = readdir(d)) {
                std::string n = e->d_name;
                if (n == "." || n == "..") continue;
                struct stat sb;
                std::string p = game_dir + "/" + n;
                char line[256];
                if (stat(p.c_str(), &sb) == 0) {
                    snprintf(line, sizeof line, "%s%s  %.1f MB", n.c_str(), S_ISDIR(sb.st_mode) ? "/" : "", double(sb.st_size) / 1048576.0);
                    if (rep.files.size() < 60) rep.files.push_back(line);
                }
                if (n.size() > 10 && n.compare(0, 6, "dvdbnd") == 0 && n.compare(n.size() - 4, 4, ".bdt") == 0) bdts.push_back(n);
            }
            closedir(d);
        } else {
            rep.notes.push_back("cannot open the game folder " + game_dir);
        }
        std::sort(bdts.begin(), bdts.end());
        LOGI(kTag, "texture archive scan: %zu archives in %s; the report goes to %s", bdts.size(), game_dir.c_str(), out_path.c_str());
        g_stop = false;
        for (const std::string& n : bdts) {
            ScanFile(game_dir + "/" + n, n, rep, scanned, g_stop);
            Write(out_path, rep, scanned, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), false);
        }
        Write(out_path, rep, scanned, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), true);
        LOGI(kTag, "texture archive scan finished: %llu containers, %llu TPF files (%.0f MB), %llu BND4; report: %s", (unsigned long long)rep.dcx, (unsigned long long)rep.tpf,
             rep.tpf_bytes / 1048576.0, (unsigned long long)rep.bnd4, out_path.c_str());
        g_running = false;
    }).detach();
    return true;
}

}  // namespace dsr
