// fdp_export.cpp
// Turn a LEGO Universe .fev (and its .fsb banks) into an FMOD Designer 4.32 project
// that Designer can open, edit and build.
//
// Usage: fdp_export [options] <in.fev> <out_dir>
//   --fsb-dir DIR    where the banks' .fsb files are (default: the .fev's folder)
//   --language N     for newer (RIFF) files: language whose bank checksums are kept
//   --allow-lossy    for newer (RIFF) files: drop settings Designer 4.32 cannot hold
//   --silent-audio   write near-silent placeholders of the lengths the FEV needs
//                    instead of decoding the FSB audio (for build round-trip tests)
//
// Audio: each waveform is decoded from its FSB sample (MPEG via ffmpeg, PCM directly)
// and written in the format its file name says (.wav, .aif/.aiff, .ogg, .mp3), cut
// or padded to exactly the length the FEV records, so Designer computes the same
// length. Needs ffmpeg on PATH.
//
// Music files (interactive music segments) are decoded whole.
//
// Writes <out_dir>/<project>.fdp, and every audio file the project uses (waveforms
// and music files) at its original path under <out_dir>. Settings Designer 4.32
// cannot build as the FEV has them are printed as CHANGED.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <span>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "fmod/fdp/fdp_music.h"
#include "fmod/fdp/fdp_writer.h"
#include "fmod/fev/fev_convert.h"
#include "fmod/fev/fev_reader.h"
#include "fmod/fsb/fsb_reader.h"

namespace fs = std::filesystem;
using namespace lu::assets;

static std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

static std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

// 16-bit PCM WAV placeholder of `frames` frames: near-silence that still differs from
// every other placeholder. FMOD identifies audio files by their content, so Designer
// reads this whatever the file's extension says. Designer stores files whose encoded
// audio is identical once, so placeholders must not encode alike (a one-sample
// difference vanishes in MP2): the first 4608 frames hold quiet noise (about -42 dBFS)
// seeded by `tag`, the FSB sample the file stands for.
static void write_silent_wav(const fs::path& p, uint32_t frames, uint32_t rate, uint16_t channels,
                             uint32_t tag) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    uint32_t data_bytes = frames * channels * 2;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4); u32(36 + data_bytes); f.write("WAVE", 4);
    f.write("fmt ", 4); u32(16); u16(1); u16(channels); u32(rate); u32(rate * channels * 2);
    u16(static_cast<uint16_t>(channels * 2)); u16(16);
    f.write("data", 4); u32(data_bytes);
    std::vector<int16_t> pcm(static_cast<size_t>(frames) * channels, 0);
    uint32_t x = tag | 1u;
    size_t noisy = std::min<size_t>(pcm.size(), static_cast<size_t>(4608) * channels);
    for (size_t i = 0; i < noisy; ++i) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;   // xorshift32
        pcm[i] = static_cast<int16_t>(static_cast<int32_t>(x % 513u) - 256);
    }
    f.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size() * 2));
}

static std::string shell_quote(const std::string& s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    return o + "'";
}

// Decode an FSB sample into `dest` (format from its extension), exactly `frames` long.
static bool write_decoded(const fs::path& dest, std::span<const uint8_t> data, const FsbSampleHeader& h,
                          uint32_t frames, const fs::path& tmp_dir) {
    fs::create_directories(dest.parent_path());
    uint16_t ch = h.num_channels ? h.num_channels : 1;
    uint32_t rate = h.default_freq ? h.default_freq : 44100;
    fs::path src = tmp_dir / "sample.bin";
    std::string input;
    if (h.mode & 0x200) {  // MPEG frames
        std::ofstream(src, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                   static_cast<std::streamsize>(data.size()));
        input = "-f mp3 -i " + shell_quote(src.string());
    } else if (h.mode & 0x10) {  // 16-bit PCM
        std::ofstream(src, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                   static_cast<std::streamsize>(data.size()));
        input = "-f s16le -ar " + std::to_string(rate) + " -ac " + std::to_string(ch) + " -i " +
                shell_quote(src.string());
    } else {
        return false;
    }
    std::string ext = lower(dest.extension().string());
    std::string codec;
    std::string fmt;
    if (ext == ".wav") { codec = "pcm_s16le"; fmt = "wav"; }
    else if (ext == ".aif" || ext == ".aiff") { codec = "pcm_s16be"; fmt = "aiff"; }
    else if (ext == ".ogg") { codec = "libvorbis -q:a 6"; fmt = "ogg"; }
    else if (ext == ".mp3") { codec = "libmp3lame -b:a 192k"; fmt = "mp3"; }
    else { codec = "pcm_s16le"; fmt = "wav"; }
    std::string cmd = "ffmpeg -y -hide_banner -loglevel error " + input + " -ar " + std::to_string(rate) +
                      " -ac " + std::to_string(ch) + " -af apad=whole_len=" + std::to_string(frames) +
                      ",atrim=end_sample=" + std::to_string(frames) + " -c:a " + codec + " -f " + fmt + " " +
                      shell_quote(dest.string());
    return std::system(cmd.c_str()) == 0;
}

int main(int argc, char* argv[]) {
    FevDowngradeOptions dopt;
    bool silent = false;
    fs::path fsb_dir;
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--silent-audio") silent = true;
        else if (a == "--allow-lossy") dopt.allow_lossy = true;
        else if (a == "--language" && i + 1 < argc) dopt.language = static_cast<uint32_t>(std::stoul(argv[++i]));
        else if (a == "--fsb-dir" && i + 1 < argc) fsb_dir = argv[++i];
        else pos.push_back(a);
    }
    if (pos.size() != 2) {
        fprintf(stderr, "Usage: fdp_export [--fsb-dir DIR] [--language N] [--allow-lossy] [--silent-audio] <in.fev> <out_dir>\n");
        return 2;
    }
    fs::path fev_path = pos[0], out_dir = pos[1];
    if (fsb_dir.empty()) fsb_dir = fev_path.parent_path();

    try {
        FevFile fev = fev_parse(read_file(fev_path));
        if (fev.is_riff) {
            FevDowngradeReport rep;
            fev = fev_downgrade_to_v40(fev, dopt, &rep);
            for (const auto& l : rep.lossy) printf("  DROPPED: %s\n", l.c_str());
        }

        // The banks' FSBs.
        std::map<std::string, fs::path> fsbs;
        if (fs::is_directory(fsb_dir)) {
            for (const auto& e : fs::directory_iterator(fsb_dir)) {
                if (lower(e.path().extension().string()) == ".fsb") fsbs[lower(e.path().stem().string())] = e.path();
            }
        }
        FdpWriteOptions opt;
        std::map<std::string, FsbFile> parsed;
        std::map<std::string, std::vector<uint8_t>> decrypted;
        for (const auto& b : fev.banks) {
            auto it = fsbs.find(lower(b.name));
            if (it == fsbs.end()) {
                printf("  note: no FSB for bank '%s'; Designer defaults used for its samples\n", b.name.c_str());
                continue;
            }
            auto data = read_file(it->second);
            fsb_decrypt_any(data);
            FsbFile fsb = fsb_parse(data);
            opt.bank_samples[b.name] = fsb.samples;
            // The bank's codec and quality, from its samples: the most common one is the
            // bank's setting, any other sample gets its own <quality>.
            std::map<std::pair<std::string, int>, int> votes;
            std::vector<std::pair<std::string, int>> per(fsb.samples.size());
            for (size_t i = 0; i < fsb.samples.size(); ++i) {
                const auto& h = fsb.samples[i];
                std::pair<std::string, int> fq{"PCM", 50};
                if (h.mode & 0x200) {
                    FsbMpegInfo mi;
                    if (fsb_mpeg_info(fsb_sample_data(fsb, data, i), mi)) {
                        fq = {mi.layer == 2 ? "MP2" : "MP3",
                              std::clamp(static_cast<int>(std::lround(mi.bitrate_kbps / 3.2)), 1, 100)};
                    } else {
                        fq = {"MP2", 50};
                    }
                } else if (h.mode & 0x400000) {
                    fq = {"ADPCM", 50};
                }
                per[i] = fq;
                ++votes[fq];
            }
            FdpBankSettings bs;
            if (!votes.empty()) {
                auto best = std::max_element(votes.begin(), votes.end(),
                                             [](const auto& a, const auto& b) { return a.second < b.second; });
                bs.format = best->first.first;
                bs.quality = best->first.second;
            }
            opt.banks[b.name] = bs;
            auto& q = opt.sample_quality[b.name];
            for (const auto& fq : per) q.push_back(fq.second == bs.quality ? -1 : fq.second);
            parsed[b.name] = std::move(fsb);
            decrypted[b.name] = std::move(data);
        }

        fs::create_directories(out_dir);
        FdpWriteReport wrep;
        std::string fdp = fdp_write(fev, opt, &wrep);
        for (const auto& c : wrep.changed) printf("  CHANGED: %s\n", c.c_str());
        fs::path fdp_path = out_dir / (fev.project_name + ".fdp");
        std::ofstream(fdp_path, std::ios::binary) << fdp;

        // The audio files the project refers to: its sound definitions' waveforms and
        // its interactive music's segment files.
        struct Need {
            std::string filename, bank;
            uint32_t index = 0;
            double seconds = 0;   // the length the FEV gives the file
            bool music = false;
            double max_seconds = 0;   // music: the longest that keeps its segments' lengths
        };
        std::vector<Need> needs;
        std::set<std::string> done;
        for (const auto& sd : fev.sound_definitions)
            for (const auto& wf : sd.waveforms)
                if (const auto* wp = std::get_if<FevWavetableParams>(&wf.params); wp && done.insert(wp->filename).second)
                    // Designer stores a waveform's length in whole milliseconds.
                    needs.push_back({wp->filename, wp->bank_name, wp->bank_sample_index, wp->length_ms / 1000.0, false});
        for (const auto& mf : fdp_music_files(fev))
            if (done.insert(mf.filename).second)
                needs.push_back({mf.filename, mf.bank_name, mf.bank_sample_index, mf.length_seconds, true, mf.max_seconds()});

        std::set<std::string> drives;
        bool unc = false;
        int written = 0;
        for (const auto& n : needs) {
            uint32_t rate = 44100;
            uint16_t ch = 1;
            const FsbSampleHeader* h = nullptr;
            if (auto it = parsed.find(n.bank); it != parsed.end() && n.index < it->second.samples.size()) {
                h = &it->second.samples[n.index];
                if (h->default_freq) rate = h->default_freq;
                if (h->num_channels) ch = h->num_channels;
            }
            std::string rel = n.filename;
            for (char& c : rel) if (c == '\\') c = '/';
            // Absolute paths ("Z:\lwo\...", NetDevil's source drive) are kept as they
            // are in the project; their audio goes under _drives/<letter>/, which is
            // to be mapped to that drive letter when building.
            // UNC paths (\\server\share\...) likewise go under _unc/<server>/<share>/.
            if (rel.size() >= 2 && rel[0] == '/' && rel[1] == '/') {
                rel = "_unc/" + rel.substr(2);
                unc = true;
            } else if (rel.size() >= 2 && rel[1] == ':') {
                std::string letter(1, static_cast<char>(tolower(static_cast<unsigned char>(rel[0]))));
                std::string rest = rel.substr(2);
                while (!rest.empty() && rest[0] == '/') rest.erase(0, 1);
                rel = "_drives/" + letter + "/" + rest;
                drives.insert(letter);
            }
            // A waveform: its stored length, rounded up to whole frames. A music file:
            // its FSB sample's length (real audio), else its segment's length, which
            // Designer gets back by rounding the file to whole beats.
            uint32_t frames = n.music ? static_cast<uint32_t>(std::lround(n.seconds * rate))
                                      : static_cast<uint32_t>(std::ceil(n.seconds * rate - 1e-9));
            if (!silent) {
                bool ok = false;
                if (h) {
                    auto data = fsb_sample_data(parsed.at(n.bank), decrypted[n.bank], n.index);
                    // A music file is decoded whole, but no longer than gives its
                    // segment its stored length: some FSB samples run past the file
                    // the segment length was computed from, enough to round it up a
                    // beat. Such a file loses at most the excess, under half a beat.
                    uint32_t want = frames;
                    if (n.music) {
                        auto cap = static_cast<uint32_t>(n.max_seconds * rate) - 1;
                        want = (n.max_seconds > 0 && h->length_samples > cap) ? cap : h->length_samples;
                        if (want < h->length_samples)
                            printf("  note: %s cut from %u to %u frames to keep its segment's length\n",
                                   n.filename.c_str(), h->length_samples, want);
                    }
                    ok = write_decoded(out_dir / rel, data, *h, want, out_dir);
                }
                if (ok) {
                    ++written;
                    continue;
                }
                printf("  note: no decodable sample for %s; a silent placeholder was written\n", n.filename.c_str());
            }
            // Each placeholder's content is unique to its (bank, sample): Designer stores
            // identical audio once, which would merge samples the FEV keeps apart.
            uint32_t tag = 0x811c9dc5u;
            for (char c : n.bank) tag = (tag ^ static_cast<uint8_t>(c)) * 16777619u;
            tag = (tag ^ n.index) * 16777619u;
            write_silent_wav(out_dir / rel, frames, rate, ch, tag);
            ++written;
        }
        std::error_code ec;
        fs::remove(out_dir / "sample.bin", ec);
        printf("%s -> %s (%d audio file(s))\n", fev_path.string().c_str(), fdp_path.string().c_str(), written);
        if (unc) {
            printf("  note: some waveforms use UNC (\\\\server\\share) paths; under Wine, link each %s/<server> "
                   "as dosdevices/unc/<server> of the prefix before building\n",
                   (out_dir / "_unc").string().c_str());
        }
        for (const auto& d : drives) {
            printf("  note: some waveforms use absolute %c: paths; map drive %c: to %s before building\n",
                   toupper(d[0]), toupper(d[0]), (out_dir / "_drives" / d).string().c_str());
        }
    } catch (const std::exception& e) {
        fprintf(stderr, "%s: %s\n", fev_path.string().c_str(), e.what());
        return 1;
    }
    return 0;
}
