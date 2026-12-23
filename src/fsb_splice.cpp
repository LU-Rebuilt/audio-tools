// fsb_splice.cpp
// Put the shipped encoded audio back into banks FMOD Designer built from a project
// fdp_export wrote, so only sounds you added or edited are re-encoded.
//
// Usage: fsb_splice [--key KEY] <project_dir> <original_fsb_dir> <built_dir> <out_dir>
//   project_dir       the fdp_export output: the .fdp, its audio and lu_audio_sources.tsv
//   original_fsb_dir  the game's folder the project was exported from: its .fsb and .fev files
//   built_dir         where Designer wrote the new .fsb and .fev files (its -b directory)
//   out_dir           where the finished files go (may be built_dir)
//   --key KEY         encrypt the output with KEY (default: the built bank's own key;
//                     an unencrypted built bank stays unencrypted)
//
// For each sample of each built bank, the source file it was built from is found in
// lu_audio_sources.tsv by bank and sample name (two files of one bank with the same
// name are matched in Designer's bank order, the path's byte order). If that file's
// MD5 is still the one fdp_export wrote, the sample gets the shipped sample's encoded
// audio, length, loop points, mode, frequency and channels back (fsb_replace_samples);
// its name, position and the project's settings for it stay as Designer built them.
// Edited, added and placeholder files keep Designer's encoding, as does a sample
// whose loop setting the project changed.
//
// The FEV is copied along. Its bank checksum is the MD5 of the sample names and its sample
// indices are the built bank's order, and neither moves. Effect curve points that Designer
// rounded when the project was saved get their digits back (fev_restore_rounded_points).

#include "audio_sources.h"
#include "fmod/fev/fev_reader.h"
#include "fmod/fev/fev_restore.h"
#include "fmod/fev/fev_writer.h"
#include "fmod/fsb/fsb_reader.h"
#include "fmod/fsb/fsb_writer.h"
#include "write_file.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace lu::assets;

static std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + p.string());
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

static std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Designer orders a bank's samples by source path, '\' read as '/', byte order.
static std::string sort_key(std::string s) {
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}

int main(int argc, char** argv) {
    std::string key;
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--key" && i + 1 < argc) key = argv[++i];
        else pos.push_back(a);
    }
    if (pos.size() != 4) {
        fprintf(stderr, "Usage: fsb_splice [--key KEY] <project_dir> <original_fsb_dir> <built_dir> <out_dir>\n");
        return 2;
    }
    const fs::path project = pos[0], orig_dir = pos[1], built_dir = pos[2], out_dir = pos[3];

    try {
        const auto sources = audio_tools::read_audio_sources(project / audio_tools::AUDIO_SOURCES_FILE);
        if (sources.empty()) {
            fprintf(stderr, "%s: no %s (export the project with this audio-tools' fdp_export)\n",
                    project.string().c_str(), audio_tools::AUDIO_SOURCES_FILE);
            return 1;
        }
        std::map<std::string, std::vector<const audio_tools::AudioSource*>> by_bank;
        for (const auto& s : sources) by_bank[lower(s.bank)].push_back(&s);

        std::map<std::string, fs::path> originals, original_fevs;
        for (const auto& e : fs::directory_iterator(orig_dir)) {
            const std::string ext = lower(e.path().extension().string());
            if (ext == ".fsb") originals[lower(e.path().stem().string())] = e.path();
            if (ext == ".fev") original_fevs[lower(e.path().stem().string())] = e.path();
        }

        fs::create_directories(out_dir);
        int banks = 0, kept_total = 0, new_total = 0;
        for (const auto& e : fs::directory_iterator(built_dir)) {
            if (lower(e.path().extension().string()) == ".fev") {
                auto bytes = read_file(e.path());
                size_t restored = 0;
                if (auto it = original_fevs.find(lower(e.path().stem().string())); it != original_fevs.end()) {
                    const auto was = read_file(it->second);
                    FevFile fev = fev_parse(bytes);
                    // Only when it can be written back exactly as it is.
                    if (fev_write(fev) == bytes && (restored = fev_restore_rounded_points(fev, fev_parse(was))) > 0)
                        bytes = fev_write(fev);
                    printf("%s: %s", e.path().filename().string().c_str(),
                           bytes == was ? "identical to the game's" : "differs from the game's, as the project was changed");
                } else {
                    printf("%s: no .fev of that name in %s to compare with", e.path().filename().string().c_str(),
                           orig_dir.string().c_str());
                }
                if (restored) printf(" (%zu curve point(s) got the digits back that Designer rounded)", restored);
                printf("\n");
                audio_tools::write_file(out_dir / e.path().filename(), bytes.data(), bytes.size());
                continue;
            }
            if (lower(e.path().extension().string()) != ".fsb") continue;
            const std::string bank = lower(e.path().stem().string());
            auto built_bytes = read_file(e.path());
            const std::string built_key(fsb_decrypt_any(built_bytes));
            const FsbFile built = fsb_parse(built_bytes);

            std::vector<std::optional<FsbSampleReplacement>> replace(built.samples.size());
            int kept = 0;
            auto oit = originals.find(bank);
            auto bit = by_bank.find(bank);
            if (oit != originals.end() && bit != by_bank.end()) {
                auto orig_bytes = read_file(oit->second);
                fsb_decrypt_any(orig_bytes);
                const FsbFile orig = fsb_parse(orig_bytes);

                // Sources of this bank grouped by the sample name they build, each group
                // in Designer's order; built samples of one name take them in turn.
                std::map<std::string, std::vector<const audio_tools::AudioSource*>> by_name;
                for (const auto* s : bit->second) by_name[lower(fsb_sample_name(s->filename).substr(0, 29))].push_back(s);
                for (auto& [n, v] : by_name)
                    std::stable_sort(v.begin(), v.end(), [](auto* a, auto* b) {
                        return sort_key(a->filename) < sort_key(b->filename);
                    });
                std::map<std::string, size_t> taken;

                for (size_t i = 0; i < built.samples.size(); ++i) {
                    const auto& h = built.samples[i];
                    auto nit = by_name.find(lower(h.name));
                    if (nit == by_name.end()) continue;
                    size_t& t = taken[nit->first];
                    if (t >= nit->second.size()) continue;
                    const auto* src = nit->second[t++];
                    if (!fsb_sample_built_from(h, src->filename)) continue;
                    if (audio_tools::file_md5_hex(project / src->path) != src->md5) continue;   // edited
                    if (src->index >= orig.samples.size() || !fsb_sample_built_from(orig.samples[src->index], src->filename))
                        continue;
                    const auto& oh = orig.samples[src->index];
                    auto d = fsb_sample_data(orig, orig_bytes, src->index);
                    // Built from an unchanged project, all of this comes out as shipped (20,098
                    // samples of 1.10.64 and 1.11). Otherwise the project's settings were changed.
                    FsbMpegInfo was, now;
                    fsb_mpeg_info(d, was);
                    fsb_mpeg_info(fsb_sample_data(built, built_bytes, i), now);
                    if (oh.mode != h.mode || oh.default_freq != h.default_freq || oh.num_channels != h.num_channels ||
                        oh.length_samples != h.length_samples || oh.compressed_size != h.compressed_size ||
                        was.layer != now.layer || oh.extra_header_data.size() != h.extra_header_data.size()) {
                        printf("  %s: '%s' keeps its new encoding (the project's codec, quality, sample rate or loop "
                               "setting for it was changed)\n",
                               e.path().filename().string().c_str(), h.name.c_str());
                        continue;
                    }
                    replace[i] = FsbSampleReplacement{oh, {d.begin(), d.end()}};
                    ++kept;
                }
            }

            auto out = fsb_replace_samples(built, built_bytes, replace);
            const std::string k = key.empty() ? built_key : key;
            if (!k.empty()) out = fsb_encrypt(out, k);
            audio_tools::write_file(out_dir / e.path().filename(), out.data(), out.size());
            const int fresh = static_cast<int>(built.samples.size()) - kept;
            printf("%s: %d sample(s) with the shipped audio, %d with Designer's\n",
                   e.path().filename().string().c_str(), kept, fresh);
            ++banks;
            kept_total += kept;
            new_total += fresh;
        }
        printf("%d bank(s): %d sample(s) kept their shipped audio, %d re-encoded\n", banks, kept_total, new_total);
    } catch (const std::exception& ex) {
        fprintf(stderr, "fsb_splice: %s\n", ex.what());
        return 1;
    }
    return 0;
}
