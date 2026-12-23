// audio_sources.h
// The list fdp_export writes beside a project of which audio files it decoded from
// which bank sample, and what each file's bytes were. fsb_splice reads it to tell an
// unchanged file (its shipped encoded audio can go back in the built bank) from an
// edited or new one (it keeps Designer's new encoding).
//
// File: <project dir>/lu_audio_sources.tsv, one line per decoded file, tab-separated:
//   md5 (hex, of the file as written)  bank  sample index  path under the project dir
//   source file name as the project refers to it
// Lines starting with '#' are comments.
#pragma once

#include "common/md5/md5.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace audio_tools {

inline constexpr const char* AUDIO_SOURCES_FILE = "lu_audio_sources.tsv";

struct AudioSource {
    std::string md5;       // hex
    std::string bank;
    uint32_t index = 0;
    std::string path;      // relative to the project dir, '/' separated
    std::string filename;  // as the project/FEV names it
};

// MD5 of a file, as lower-case hex; empty if it cannot be read.
inline std::string file_md5_hex(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    lu::assets::Md5 md5;
    std::vector<uint8_t> buf(1 << 16);
    while (f) {
        f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        auto n = static_cast<size_t>(f.gcount());
        if (n) md5.update(std::span<const uint8_t>(buf.data(), n));
    }
    auto d = md5.finish();
    std::string hex;
    char b[3];
    for (uint8_t x : d) {
        std::snprintf(b, sizeof b, "%02x", x);
        hex += b;
    }
    return hex;
}

inline void write_audio_sources(const std::filesystem::path& p, const std::vector<AudioSource>& list) {
    std::ofstream o(p, std::ios::binary);
    o << "# fdp_export: audio decoded from the shipped banks. fsb_splice puts the shipped audio\n"
         "# back for every file whose md5 still matches. md5\tbank\tindex\tpath\tfile\n";
    for (const auto& s : list)
        o << s.md5 << '\t' << s.bank << '\t' << s.index << '\t' << s.path << '\t' << s.filename << '\n';
    o.close();
    if (!o) throw std::runtime_error("cannot write " + p.string());
}

inline std::vector<AudioSource> read_audio_sources(const std::filesystem::path& p) {
    std::vector<AudioSource> list;
    std::ifstream in(p, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f;
        std::stringstream ss(line);
        std::string x;
        while (std::getline(ss, x, '\t')) f.push_back(x);
        if (f.size() != 5) continue;
        list.push_back({f[0], f[1], static_cast<uint32_t>(std::stoul(f[2])), f[3], f[4]});
    }
    return list;
}

} // namespace audio_tools
