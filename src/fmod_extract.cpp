// fmod_extract.cpp
// Extract every audio file of LEGO Universe's FMOD banks into the folder tree it was
// built from.
//
// Usage: fmod_extract [options] <audio dir | .fev | .fsb>... <out_dir>
//   --raw       also keep each sample's encoded bytes exactly as the bank has them
//               (Raw/<bank>/<index>.<mp2|mp3|pcm>) and write a manifest of every
//               header field, from which --verify rebuilds the banks
//   --verify    rebuild every bank from the manifest and the raw samples, computing
//               both header checksums, and compare it with the original file
//   --no-audio  skip decoding (with --raw: just the exact data and the manifest)
//
// Where a file goes: a bank holds no file names, only 29-character sample names, but
// the FEVs that play its samples do. Each sample's file is placed at its path below
// NetDevil's Audio/Source folder (fev_source_path), so files from every project meet
// in one tree, as they did on the source drive:
//   <out>/Source/<path>                     a sample a FEV names
//   <out>/_other/<path>                     named, but outside Audio/Source
//   <out>/_unnamed/<bank>/<index>_<name>.wav no FEV names it (interactive music of
//                                           older FEVs, files no sound definition plays,
//                                           banks no FEV uses); <name> alone when the
//                                           sample name keeps its extension (older Designer)
// A sample is decoded into the format its file name says (.wav and .aif lossless; .ogg
// and .mp3 re-encoded), as long as its source file was and with its loop region (fsb_source). The audio
// is the bank's MPEG data decoded: LU's banks keep only that, not the source files.
// Files several banks share are written once (the first bank's copy).
//
// <out>/manifest.json lists every bank and sample: header fields, the file names the
// FEVs give it, and where it was written.

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "audio_decode.h"
#include "fmod/fdp/fdp_music.h"
#include "fmod/fev/fev_reader.h"
#include "fmod/fev/fev_source_path.h"
#include "fmod/fsb/fsb_reader.h"
#include "fmod/fsb/fsb_writer.h"

namespace fs = std::filesystem;
using namespace lu::assets;
using audio_tools::lower;
using json = nlohmann::ordered_json;

namespace {

std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

void write_file(const fs::path& p, std::span<const uint8_t> d) {
    fs::create_directories(p.parent_path());
    audio_tools::write_file(p, d.data(), d.size());
}

std::string hex(std::span<const uint8_t> d) {
    static const char* x = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) { s += x[b >> 4]; s += x[b & 15]; }
    return s;
}

// A file a FEV names for a bank sample.
struct Name {
    std::string file;          // as the FEV stores it
    uint32_t length_ms = 0;    // 0 for music files
    std::string fev;
    bool looped = false;       // a looping sound plays the sample
};

// Every name the FEVs beside a bank give its samples (bank name -> index -> names).
// Only names the sample really carries count: an unused sound definition's waveform
// keeps a bank index that belongs to another sample (see fdp/README.md).
using Names = std::map<std::string, std::map<uint32_t, std::vector<Name>>>;

void collect_names(const fs::path& fev_path, Names& names) {
    FevFile fev;
    try {
        fev = fev_parse(read_file(fev_path));
    } catch (const std::exception& e) {
        fprintf(stderr, "  %s: %s\n", fev_path.string().c_str(), e.what());
        return;
    }
    const auto looped = fev_looped_samples(fev);
    for (const auto& sd : fev.sound_definitions)
        for (const auto& wf : sd.waveforms)
            if (const auto* wp = std::get_if<FevWavetableParams>(&wf.params))
                names[lower(wp->bank_name)][wp->bank_sample_index].push_back(
                    {wp->filename, wp->length_ms, fev_path.filename().string(),
                     looped.count({lower(wp->bank_name), wp->bank_sample_index}) > 0});
    try {
        FdpMusic m = fdp_music_model(fev);
        for (const auto& s : m.segments)
            for (size_t i = 0; i < s.files.size(); ++i)
                // Made-up names (FEVs without music file names) are not names.
                if (m.unnamed_files == 0)
                    names[lower(s.samples[i].bank_name)][s.samples[i].index].push_back(
                        {s.files[i], 0, fev_path.filename().string(), false});
    } catch (const std::exception&) {
    }
}

// The first of `cands` whose FSB name is the sample's own.
const Name* own_name(const std::vector<Name>* cands, const FsbSampleHeader& h) {
    if (!cands) return nullptr;
    for (const auto& n : *cands)
        if (fsb_sample_built_from(h, n.file)) return &n;
    return nullptr;
}

std::string safe(std::string s) {
    for (char& c : s)
        if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    return s;
}

struct Options {
    bool raw = false, verify = false, audio = true;
};

struct Stats {
    int banks = 0, samples = 0, written = 0, shared = 0, unnamed = 0, failed = 0;
    int verified = 0, verify_failed = 0;
};

void extract_bank(const fs::path& fsb_path, const Names& names, const fs::path& out, const Options& opt,
                  std::map<std::string, std::string>& placed, json& manifest, Stats& st) {
    auto data = read_file(fsb_path);
    std::vector<uint8_t> dec = data;
    std::string key(fsb_decrypt_any(dec));
    FsbFile fsb;
    try {
        fsb = fsb_parse(dec);
    } catch (const std::exception& e) {
        fprintf(stderr, "  %s: %s\n", fsb_path.string().c_str(), e.what());
        return;
    }
    ++st.banks;
    const std::string bank = fsb_path.stem().string();
    auto bank_names = names.find(lower(bank));

    json jb;
    jb["file"] = fsb_path.string();
    jb["key"] = key;
    jb["num_samples"] = fsb.num_samples;
    jb["sample_header_size"] = fsb.sample_header_size;
    jb["data_size"] = fsb.data_size;
    jb["version"] = fsb.version;
    jb["mode"] = fsb.mode;
    jb["bank_checksums"] = {fsb.bank_checksums[0], fsb.bank_checksums[1]};
    jb["header_md5"] = hex(fsb.header_reserved);
    jb["sample_header_padding"] = fsb.sample_header_padding.size();
    jb["samples"] = json::array();

    std::vector<std::string> source_names;   // for the bank checksum, when all are known
    for (size_t i = 0; i < fsb.samples.size(); ++i) {
        ++st.samples;
        const auto& h = fsb.samples[i];
        const std::vector<Name>* cands = nullptr;
        if (bank_names != names.end())
            if (auto it = bank_names->second.find(static_cast<uint32_t>(i)); it != bank_names->second.end())
                cands = &it->second;
        const Name* name = own_name(cands, h);

        std::span<const uint8_t> audio;
        try {
            audio = fsb_sample_data(fsb, dec, i);
        } catch (const std::exception& e) {
            fprintf(stderr, "  %s #%zu: %s\n", fsb_path.string().c_str(), i, e.what());
            ++st.failed;
            continue;
        }

        std::string rel;
        if (name) {
            source_names.push_back(name->file);
            std::string src = fev_source_path(name->file);
            if (!src.empty()) {
                rel = "Source/" + src;
            } else {
                std::string other = name->file;
                std::replace(other.begin(), other.end(), '\\', '/');
                while (!other.empty() && (other[0] == '/' || other[0] == '.')) other.erase(0, 1);
                rel = "_other/" + safe(other);
            }
        } else {
            // Older Designer builds keep the file's extension in the sample name: that
            // is the file's own name. Otherwise the index keeps the bank's order.
            std::string nm = safe(h.name);
            std::string ext = lower(std::filesystem::path(nm).extension().string());
            bool has_ext = ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".ogg" || ext == ".mp3";
            char idx[16];
            snprintf(idx, sizeof idx, "%04zu", i);
            rel = "_unnamed/" + bank + "/" + (has_ext ? nm : std::string(idx) + "_" + nm + ".wav");
            if (has_ext && placed.count(lower(rel)))
                rel = "_unnamed/" + bank + "/" + idx + "_" + nm;
            ++st.unnamed;
        }
        // One file per path, whatever the case (several projects spell folders differently).
        std::string key_path = lower(rel);
        bool first = !placed.count(key_path);
        if (first) placed[key_path] = rel;
        else ++st.shared;
        rel = placed[key_path];

        json js;
        js["index"] = i;
        js["name"] = h.name;
        js["length_samples"] = h.length_samples;
        js["compressed_size"] = h.compressed_size;
        js["loop_start"] = h.loop_start;
        js["loop_end"] = h.loop_end;
        js["mode"] = h.mode;
        js["default_freq"] = h.default_freq;
        js["default_vol_raw"] = static_cast<int>(h.default_vol * 255.0f + 0.5f);
        js["default_pan_raw"] = h.default_pan + 128;
        js["default_pri"] = h.default_pri;
        js["num_channels"] = h.num_channels;
        js["min_distance"] = h.min_distance;
        js["max_distance"] = h.max_distance;
        js["var_freq"] = h.var_freq;
        js["var_vol"] = h.var_vol;
        js["var_pan"] = h.var_pan;
        // A sample is looped if any sound that plays it loops (FEVs sharing a bank agree).
        bool looped = false;
        if (cands)
            for (const auto& n : *cands) looped |= n.looped && fsb_sample_built_from(h, n.file);
        const FsbSource src = fsb_source(h, name ? name->length_ms : 0, looped);
        js["looped"] = looped;
        js["source_frames"] = src.frames;
        if (src.has_loop) js["source_loop"] = {src.loop_start, src.loop_end};
        json fevnames = json::array();
        if (cands)
            for (const auto& n : *cands) fevnames.push_back({{"file", n.file}, {"fev", n.fev}, {"own", fsb_sample_built_from(h, n.file)}});
        js["fev_names"] = fevnames;
        js["output"] = rel;

        if (opt.raw) {
            std::string ext = (h.mode & 0x200) ? ".mpeg" : ".pcm";
            char idx[16];
            snprintf(idx, sizeof idx, "%04zu", i);
            std::string raw_rel = "Raw/" + bank + "/" + idx + ext;
            write_file(out / raw_rel, audio);
            js["raw"] = raw_rel;
        }
        if (opt.audio && first) {
            if (audio_tools::write_decoded(out / rel, audio, h, src, out / "_tmp")) ++st.written;
            else {
                ++st.failed;
                fprintf(stderr, "  %s #%zu (%s): not decoded\n", fsb_path.string().c_str(), i, h.name.c_str());
            }
        }
        jb["samples"].push_back(js);
    }
    if (source_names.size() == fsb.samples.size()) {
        auto ck = fsb_bank_checksum(source_names);
        jb["bank_checksum_from_names"] = ck[0] == fsb.bank_checksums[0] && ck[1] == fsb.bank_checksums[1];
    }
    jb["header_md5_computed"] = fsb_header_md5(fsb) == fsb.header_reserved;

    if (opt.verify && opt.raw) {
        // Rebuild the bank from the manifest's fields and the raw samples alone.
        FsbFile r;
        r.magic = FSB4_MAGIC;
        r.num_samples = jb["num_samples"];
        r.sample_header_size = jb["sample_header_size"];
        r.data_size = jb["data_size"];
        r.version = jb["version"];
        r.mode = jb["mode"];
        r.sample_header_padding.assign(jb["sample_header_padding"].get<size_t>(), 0);
        r.data_offset = 48 + r.sample_header_size;
        std::vector<std::vector<uint8_t>> audio;
        std::vector<std::string> files;
        for (const auto& js : jb["samples"]) {
            FsbSampleHeader h;
            h.name = js["name"];
            h.length_samples = js["length_samples"];
            h.compressed_size = js["compressed_size"];
            h.loop_start = js["loop_start"];
            h.loop_end = js["loop_end"];
            h.mode = js["mode"];
            h.default_freq = js["default_freq"];
            h.default_vol = js["default_vol_raw"].get<int>() / 255.0f;
            h.default_pan = static_cast<int16_t>(js["default_pan_raw"].get<int>() - 128);
            h.default_pri = js["default_pri"];
            h.num_channels = js["num_channels"];
            h.min_distance = js["min_distance"];
            h.max_distance = js["max_distance"];
            h.var_freq = js["var_freq"];
            h.var_vol = js["var_vol"];
            h.var_pan = js["var_pan"];
            r.samples.push_back(h);
            audio.push_back(read_file(out / js["raw"].get<std::string>()));
        }
        // The checksums: computed where Designer 4.32's rules reproduce them.
        if (jb.value("bank_checksum_from_names", false)) r.bank_checksums = fsb_bank_checksum(source_names);
        else r.bank_checksums = {jb["bank_checksums"][0], jb["bank_checksums"][1]};
        if (jb["header_md5_computed"].get<bool>()) r.header_reserved = fsb_header_md5(r);
        else r.header_reserved = fsb.header_reserved;
        bool same = false;
        try {
            auto rebuilt = fsb_write_samples(r, audio);
            if (!key.empty()) rebuilt = fsb_encrypt(rebuilt, key);
            same = rebuilt == data;
        } catch (const std::exception& e) {
            fprintf(stderr, "  %s: rebuild failed: %s\n", fsb_path.string().c_str(), e.what());
        }
        jb["rebuilt_identical"] = same;
        if (same) ++st.verified;
        else {
            ++st.verify_failed;
            fprintf(stderr, "  %s: rebuilt bank differs\n", fsb_path.string().c_str());
        }
    }
    manifest["banks"].push_back(jb);
}

} // namespace

int main(int argc, char* argv[]) {
    Options opt;
    std::vector<fs::path> pos;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--raw") opt.raw = true;
        else if (a == "--verify") opt.verify = opt.raw = true;
        else if (a == "--no-audio") opt.audio = false;
        else pos.push_back(a);
    }
    if (pos.size() < 2) {
        fprintf(stderr, "Usage: fmod_extract [--raw] [--verify] [--no-audio] <audio dir | .fev | .fsb>... <out_dir>\n");
        return 2;
    }
    fs::path out = pos.back();
    pos.pop_back();

    // Banks are paired with the FEVs in their own folder.
    std::map<fs::path, std::vector<fs::path>> dirs;
    for (const auto& in : pos) {
        if (fs::is_regular_file(in)) {
            // A single file: take its folder's FEVs for names.
            for (const auto& e : fs::directory_iterator(in.parent_path()))
                if (lower(e.path().extension().string()) == ".fev") dirs[in.parent_path()].push_back(e.path());
            dirs[in.parent_path()].push_back(in);
            continue;
        }
        for (const auto& e : fs::recursive_directory_iterator(in, fs::directory_options::skip_permission_denied)) {
            if (!e.is_regular_file() || e.path().filename().string().rfind("._", 0) == 0) continue;
            std::string x = lower(e.path().extension().string());
            if (x == ".fsb" || x == ".fev") dirs[e.path().parent_path()].push_back(e.path());
        }
    }

    json manifest;
    manifest["banks"] = json::array();
    std::map<std::string, std::string> placed;
    Stats st;
    for (auto& [dir, files] : dirs) {
        std::sort(files.begin(), files.end());
        files.erase(std::unique(files.begin(), files.end()), files.end());
        Names names;
        for (const auto& f : files)
            if (lower(f.extension().string()) == ".fev") collect_names(f, names);
        for (const auto& f : files)
            if (lower(f.extension().string()) == ".fsb") {
                printf("%s\n", f.string().c_str());
                fflush(stdout);
                extract_bank(f, names, out, opt, placed, manifest, st);
            }
    }
    std::error_code ec;
    fs::remove_all(out / "_tmp", ec);
    fs::create_directories(out);
    const std::string text = manifest.dump(1) + "\n";
    write_file(out / "manifest.json", std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
    printf("%d bank(s), %d sample(s): %d file(s) written, %d shared with an earlier bank, %d without a name, %d failed\n",
           st.banks, st.samples, st.written, st.shared, st.unnamed, st.failed);
    if (opt.verify)
        printf("rebuilt from the raw samples and manifest: %d identical, %d different\n", st.verified, st.verify_failed);
    return st.failed || st.verify_failed ? 1 : 0;
}
