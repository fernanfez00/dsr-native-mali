// Host tool for tools/button_icons/convert.py: lays out tightly packed BC3 mip levels in Tegra block-linear order
// with the renderer's own layout code (src/hle/nvn/layout.cpp), and reads them back.
//   swizzle pack   <w> <h> <format> <levels> <linear levels file> <out blob>
//   swizzle unpack <w> <h> <format> <levels> <blob> <linear levels file>
// The linear file holds every level's rows of blocks, level 0 first.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "hle/nvn/layout.h"

using namespace dsr::hle::nvn;

namespace dsr::hle::nvn {
// Only the block-compressed formats this tool is used with (BC1: 66, BC2 / BC3: 67 / 68).
FormatInfo GetFormatInfo(int format) {
    return format >= 64 && format <= 80 ? FormatInfo{4, 4, format == 66 ? 8 : 16} : FormatInfo{1, 1, 4};
}
}  // namespace dsr::hle::nvn

static std::vector<uint8_t> ReadAll(const char* path) {
    std::vector<uint8_t> d;
    FILE* f = fopen(path, "rb");
    if (!f) return d;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    fclose(f);
    return d;
}

int main(int argc, char** argv) {
    if (argc < 8) {
        fprintf(stderr, "usage: %s pack|unpack <w> <h> <format> <levels> <in> <out>\n", argv[0]);
        return 2;
    }
    const bool pack = !strcmp(argv[1], "pack");
    TextureState t;
    t.width = atoi(argv[2]);
    t.height = atoi(argv[3]);
    t.format = atoi(argv[4]);
    t.levels = atoi(argv[5]);
    const TextureLayout L = ComputeLayout(t);
    std::vector<uint8_t> in = ReadAll(argv[6]);
    size_t linear_total = 0;
    for (const LevelLayout& l : L.levels) linear_total += size_t(l.row_bytes) * l.rows;
    std::vector<uint8_t> out(pack ? L.total : linear_total);
    if (in.size() < (pack ? linear_total : L.total)) {
        fprintf(stderr, "input too small: %zu (want %zu)\n", in.size(), pack ? linear_total : L.total);
        return 1;
    }
    size_t lin = 0;
    for (const LevelLayout& l : L.levels) {
        if (pack) SwizzleLevel(out.data() + l.offset, in.data() + lin, l);
        else DeswizzleLevel(out.data() + lin, in.data() + l.offset, l);
        lin += size_t(l.row_bytes) * l.rows;
    }
    FILE* f = fopen(argv[7], "wb");
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    printf("%s: %zu bytes (%zu levels, block-linear total %zu)\n", argv[7], out.size(), L.levels.size(), L.total);
    return 0;
}
