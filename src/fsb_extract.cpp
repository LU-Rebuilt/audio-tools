// fsb_extract.cpp
// Extract audio samples from a LEGO Universe FSB (FMOD Sound Bank) file.
//
// Usage: fsb_extract <input.fsb> [output_dir]
//   input.fsb  — encrypted or plaintext FSB4 file
//   output_dir — directory to write samples into (default: current directory)
//
// Each sample is written as it is stored, as "<output_dir>/<sample_name>.<ext>". A name
// that an earlier sample of the bank has gets the sample's index: "<sample_name>_<index>".
// The extension follows the sample's FSB4 mode flags:
//   0x200      MPEG      → .mp2, or .mp3 when its frames are layer III
//   0x400000   IMA ADPCM → .adpcm
//   0x1000000  XMA       → .xma
//   0x2000000  GameCube ADPCM → .dsp
//   other                → .pcm
// The 1.10.64 client's banks hold MPEG and PCM only.
//
// MPEG samples are bare frames without a container. A sample with more than two channels
// holds several streams, frame by frame; fmod_extract decodes those.

#include "fmod/fsb/fsb_reader.h"
#include "write_file.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace lu::assets;

static const char* sample_extension(uint32_t mode, std::span<const uint8_t> data) {
    if (mode & 0x200) {
        FsbMpegInfo info;
        return fsb_mpeg_info(data, info) && info.layer == 3 ? ".mp3" : ".mp2";
    }
    if (mode & 0x400000)  return ".adpcm";
    if (mode & 0x1000000) return ".xma";
    if (mode & 0x2000000) return ".dsp";
    return ".pcm";
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr,
            "Usage: fsb_extract <input.fsb> [output_dir]\n"
            "  Extracts all audio samples from an FSB4 file.\n"
            "  LU FSBs are auto-decrypted with the built-in LU key.\n"
            "  Output: <output_dir>/<sample_name>.mp2 (or .mp3, .pcm etc.)\n");
        return 1;
    }

    const char* fsb_path = argv[1];
    fs::path out_dir = (argc >= 3) ? fs::path(argv[2]) : fs::current_path();

    // Read input
    std::vector<uint8_t> data;
    {
        std::ifstream f(fsb_path, std::ios::binary | std::ios::ate);
        if (!f) {
            fprintf(stderr, "Error: cannot open %s\n", fsb_path);
            return 1;
        }
        auto sz = f.tellg(); f.seekg(0);
        data.resize(static_cast<size_t>(sz));
        f.read(reinterpret_cast<char*>(data.data()), sz);
    }

    // Decrypt in-place (no-op if plaintext, returns false without modifying)
    bool was_encrypted = fsb_decrypt(data);
    if (was_encrypted)
        fprintf(stderr, "Decrypted FSB with LU key.\n");

    // Parse
    FsbFile fsb;
    try {
        fsb = fsb_parse(data);
    } catch (const std::exception& e) {
        fprintf(stderr, "FSB parse error: %s\n", e.what());
        return 1;
    }

    fprintf(stderr, "FSB: %u samples, data offset 0x%zx, data size %u bytes\n",
            fsb.num_samples, fsb.data_offset, fsb.data_size);

    fs::create_directories(out_dir);

    int written = 0;
    int skipped = 0;
    std::set<std::string> used;   // lower case: Windows and macOS file names ignore it

    for (size_t i = 0; i < fsb.samples.size(); ++i) {
        const auto& s = fsb.samples[i];
        // Characters a file name can't have
        std::string safe_name = s.name;
        for (char& c : safe_name) {
            if (c == '/' || c == '\\' || c == ':' || c == '*' ||
                c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
                c = '_';
        }
        if (safe_name.empty()) safe_name = "sample";

        try {
            const auto audio = fsb_sample_data(fsb, data, i);
            const char* ext = sample_extension(s.mode, audio);
            auto taken = [&](std::string n) {
                for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return !used.insert(n).second;
            };
            std::string name = safe_name + ext;
            if (taken(name)) {
                name = safe_name + "_" + std::to_string(i) + ext;
                while (taken(name)) name = "_" + name;
            }
            audio_tools::write_file(out_dir / name, audio.data(), audio.size());
            fprintf(stderr, "  [%3zu] %-30s %6u Hz  %u ch  %7zu bytes → %s\n", i, s.name.c_str(), s.default_freq,
                    s.num_channels, audio.size(), name.c_str());
            ++written;
        } catch (const std::exception& e) {
            fprintf(stderr, "Error: sample %zu '%s': %s\n", i, s.name.c_str(), e.what());
            ++skipped;
        }
    }

    fprintf(stderr, "\nExtracted %d samples", written);
    if (skipped) fprintf(stderr, " (%d skipped)", skipped);
    fprintf(stderr, " to %s\n", out_dir.string().c_str());
    return skipped > 0 ? 2 : 0;
}
