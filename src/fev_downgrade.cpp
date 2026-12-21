// fev_downgrade.cpp
// Convert FMOD Designer 4.36+ event files (FEV version 0x00450000, the RIFF
// container) to the version 0x00400000 FEV1 that LEGO Universe 1.10.64's FMOD Ex
// 4.32.06 loads. The FSB sound banks need no change.
//
// Usage: fev_downgrade [--language N] [--allow-lossy] <in.fev> <out.fev>
//        fev_downgrade [--language N] [--allow-lossy] --dir <in_dir> <out_dir>
//   --language N   language whose bank checksums are kept (default 0)
//   --allow-lossy  drop settings 0x00400000 cannot express instead of failing;
//                  each dropped setting is printed
//   --dir          convert every .fev under in_dir (keeping the folder layout);
//                  files already at 0x00400000 are copied unchanged
//
// The conversion is lu::assets::fev_downgrade_to_v40; see lu-assets
// src/fmod/fev/README.md for what changes between the versions.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "fmod/fev/fev_convert.h"
#include "fmod/fev/fev_reader.h"
#include "fmod/fev/fev_writer.h"

namespace fs = std::filesystem;
using namespace lu::assets;

static std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

static void write_file(const fs::path& p, const std::vector<uint8_t>& d) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot write " + p.string());
    f.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
}

// Returns false on failure (message already printed).
static bool convert(const fs::path& in, const fs::path& out, const FevDowngradeOptions& opt) {
    try {
        auto data = read_file(in);
        FevFile fev = fev_parse(data);
        if (!fev.is_riff && fev.version == FEV_VERSION_LU_1_10_64) {
            write_file(out, data);
            printf("%s: already 0x00400000, copied\n", in.string().c_str());
            return true;
        }
        FevDowngradeReport rep;
        FevFile v40 = fev_downgrade_to_v40(fev, opt, &rep);
        write_file(out, fev_write(v40));
        printf("%s: 0x%08x -> 0x00400000\n", in.string().c_str(), fev.version);
        for (const auto& n : rep.notes) printf("  note: %s\n", n.c_str());
        for (const auto& l : rep.lossy) printf("  DROPPED: %s\n", l.c_str());
        return true;
    } catch (const std::exception& e) {
        fprintf(stderr, "%s: %s\n", in.string().c_str(), e.what());
        return false;
    }
}

int main(int argc, char* argv[]) {
    FevDowngradeOptions opt;
    bool dir = false;
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--allow-lossy") opt.allow_lossy = true;
        else if (a == "--dir") dir = true;
        else if (a == "--language" && i + 1 < argc) opt.language = static_cast<uint32_t>(std::stoul(argv[++i]));
        else pos.push_back(a);
    }
    if (pos.size() != 2) {
        fprintf(stderr,
                "Usage: fev_downgrade [--language N] [--allow-lossy] <in.fev> <out.fev>\n"
                "       fev_downgrade [--language N] [--allow-lossy] --dir <in_dir> <out_dir>\n");
        return 2;
    }
    if (!dir) return convert(pos[0], pos[1], opt) ? 0 : 1;

    int failed = 0, done = 0;
    fs::path root(pos[0]), out_root(pos[1]);
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (!e.is_regular_file()) continue;
        std::string ext = e.path().extension().string();
        for (char& c : ext) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        if (ext != ".fev") continue;
        ++done;
        if (!convert(e.path(), out_root / fs::relative(e.path(), root), opt)) ++failed;
    }
    printf("%d file(s), %d failed\n", done, failed);
    return failed ? 1 : 0;
}
