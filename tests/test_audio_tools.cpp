// Tests for audio-tools: the shared helpers in audio_decode.h, and the tools run end to
// end on files built here.
//
// Real client audio is optional. With LU_CLIENT_DIR set to a client root (holding
// res/audio), the tools also run on its banks and projects. With LU_DOWNGRADE_DIR set to
// a folder of Designer 4.44 FEVs (the 1.11 audio), fev_downgrade converts them all.
// Without these variables those tests are skipped.

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "audio_decode.h"
#include "fmod/fsb/fsb_reader.h"
#include "fmod/fsb/fsb_writer.h"

namespace fs = std::filesystem;
using namespace lu::assets;
using json = nlohmann::ordered_json;

namespace {

// A fresh, empty folder for one test.
fs::path scratch(const std::string& name) {
    fs::path p = fs::temp_directory_path() / ("audio_tools_test_" + name);
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}

std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void write_file(const fs::path& p, const std::vector<uint8_t>& d) {
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
}

void write_text(const fs::path& p, const std::string& s) { std::ofstream(p) << s; }

// A command-line argument quoted for the platform's shell.
std::string quote(const std::string& s) { return audio_tools::shell_quote(s); }

// Run a tool with its output sent to `log`; returns its exit code.
int run(const std::string& tool, const std::string& args, const fs::path& log) {
    std::string cmd = quote(tool) + " " + args + " > " + quote(log.string()) + " 2>&1";
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";
#endif
    int rc = std::system(cmd.c_str());
#ifndef _WIN32
    if (rc != -1 && WIFEXITED(rc)) rc = WEXITSTATUS(rc);
#endif
    return rc;
}

std::string q(const fs::path& p) { return quote(p.string()); }

std::string slurp(const fs::path& p) {
    auto d = read_file(p);
    return {d.begin(), d.end()};
}

// A 16-byte-aligned little WAV: 16-bit mono PCM, `frames` frames of silence.
std::vector<uint8_t> wav(uint32_t rate, uint32_t frames) {
    std::vector<uint8_t> d;
    auto s = [&](const char* t) { d.insert(d.end(), t, t + 4); };
    auto u32 = [&](uint32_t x) { for (int i = 0; i < 4; ++i) d.push_back(uint8_t(x >> (8 * i))); };
    auto u16 = [&](uint16_t x) { d.push_back(uint8_t(x)); d.push_back(uint8_t(x >> 8)); };
    s("RIFF"); u32(36 + frames * 2); s("WAVE");
    s("fmt "); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    s("data"); u32(frames * 2);
    d.resize(d.size() + frames * 2, 0);
    return d;
}

} // namespace

// ---- audio_decode.h helpers ----

TEST(AudioDecode, ShellQuote) {
#ifdef _WIN32
    EXPECT_EQ(audio_tools::shell_quote("it's a b"), "\"it's a b\"");
#else
    EXPECT_EQ(audio_tools::shell_quote("a b"), "'a b'");
    EXPECT_EQ(audio_tools::shell_quote("it's"), "'it'\\''s'");
#endif
}

TEST(AudioDecode, CodecFromExtension) {
    std::string codec, fmt;
    audio_tools::codec_for("x/Wave.WAV", codec, fmt);
    EXPECT_EQ(fmt, "wav");
    audio_tools::codec_for("x/a.aiff", codec, fmt);
    EXPECT_EQ(fmt, "aiff");
    EXPECT_EQ(codec, "pcm_s16be");
    audio_tools::codec_for("x/a.ogg", codec, fmt);
    EXPECT_EQ(fmt, "ogg");
    audio_tools::codec_for("x/a.mp3", codec, fmt);
    EXPECT_EQ(fmt, "mp3");
    audio_tools::codec_for("x/a.xyz", codec, fmt);   // anything else: WAV
    EXPECT_EQ(fmt, "wav");
}

TEST(AudioDecode, AddLoopAppendsSmplChunk) {
    auto dir = scratch("addloop");
    auto w = wav(44100, 100);
    write_file(dir / "a.wav", w);
    ASSERT_TRUE(audio_tools::add_loop(dir / "a.wav", 44100, 10, 89));
    auto d = read_file(dir / "a.wav");
    ASSERT_EQ(d.size(), w.size() + 8 + 60);
    uint32_t riff;
    std::memcpy(&riff, d.data() + 4, 4);
    EXPECT_EQ(riff, d.size() - 8);
    const uint8_t* c = d.data() + w.size();
    EXPECT_EQ(std::memcmp(c, "smpl", 4), 0);
    uint32_t loops, start, end, period;
    std::memcpy(&period, c + 8 + 8, 4);
    std::memcpy(&loops, c + 8 + 28, 4);
    std::memcpy(&start, c + 8 + 36 + 8, 4);
    std::memcpy(&end, c + 8 + 36 + 12, 4);
    EXPECT_EQ(period, 1000000000u / 44100);
    EXPECT_EQ(loops, 1u);
    EXPECT_EQ(start, 10u);
    EXPECT_EQ(end, 89u);

    // Designer reads no loop from other formats: refused, file untouched.
    std::vector<uint8_t> aiff = {'F', 'O', 'R', 'M', 0, 0, 0, 4, 'A', 'I', 'F', 'F'};
    write_file(dir / "a.aif", aiff);
    EXPECT_FALSE(audio_tools::add_loop(dir / "a.aif", 44100, 0, 1));
    EXPECT_EQ(read_file(dir / "a.aif"), aiff);
}

// ---- usage errors ----

TEST(AudioDecode, FileSecondsReadsHeaders) {
    const fs::path dir = scratch("seconds");
    // AIFF: 2,699,520 frames at 48 kHz.
    std::vector<uint8_t> a = {'F','O','R','M', 0,0,0,26, 'A','I','F','F', 'C','O','M','M', 0,0,0,18,
                              0,2, 0x00,0x29,0x31,0x00, 0,16, 0x40,0x0e,0xbb,0x80,0,0,0,0,0,0};
    write_file(dir / "a.aif", a);
    EXPECT_DOUBLE_EQ(audio_tools::file_seconds(dir / "a.aif").value_or(0), 56.24);
    // WAV: 22,050 frames of 16-bit stereo at 44.1 kHz.
    std::vector<uint8_t> w = {'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 2,0,
                              0x44,0xac,0,0, 0x10,0xb1,2,0, 4,0, 16,0, 'd','a','t','a', 0x88,0x58,1,0};
    write_file(dir / "w.wav", w);
    EXPECT_DOUBLE_EQ(audio_tools::file_seconds(dir / "w.wav").value_or(0), 0.5);
    write_text(dir / "x.txt", "not audio at all");
    EXPECT_FALSE(audio_tools::file_seconds(dir / "x.txt").has_value());
}

TEST(Tools, UsageErrorsExitWith2) {
    auto dir = scratch("usage");
    EXPECT_EQ(run(NDAUDIO_DUMP, "", dir / "log"), 2);
    EXPECT_EQ(run(FMOD_EXTRACT, "", dir / "log"), 2);
    EXPECT_EQ(run(FEV_DOWNGRADE, "", dir / "log"), 2);
    EXPECT_EQ(run(FDP_EXPORT, "", dir / "log"), 2);
}

// ---- ndaudio_dump ----

namespace {

json mixer_json() {
    return json::parse(R"({
      "format": "NDAudioMixer", "version": 1,
      "programs": [
        {"name": "Death", "id": 20, "priority": 34, "fade_in": 2.0, "fade_out": 2.5, "duration": -1.0},
        {"name": "Reverb_Cave", "name_raw": "5265766572625f4361766500cdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcd", "id": 39, "priority": 34, "fade_in": 1.0, "fade_out": 1.0, "duration": -1.0}
      ],
      "categories": [
        {"name": "master/Dialog", "effects": [
          {"type": "volume", "keyframes": [{"program": 20, "volume_db": -80.0}]},
          {"type": "lowpass_simple", "keyframes": [{"program": 20, "cutoff_hz": 591.75}]}]},
        {"name": "master/Reverb", "effects": [
          {"type": "sfx_reverb", "keyframes": [{"program": 39, "dry_level_db": 0.0, "room_db": -11.0,
            "room_hf_db": -8.33, "decay_time": 3.47, "decay_hf_ratio": 0.5, "reflections_level_db": -67.3,
            "reflections_delay": 0.0, "reverb_level_db": 0.0, "reverb_delay": 0.047, "diffusion": 100.0,
            "density": 76.72, "hf_reference": 9385.63, "room_lf_db": 0.0, "lf_reference": 382.96}]}]}
      ]})");
}

json meta_json() {
    return json::parse(R"({
      "format": "NDAudioMetaEvents", "version": 1,
      "meta_events": [{"name": "Footstep"}, {"name": "Pet_Approval"}],
      "sets": [{"name": "Footstep_Grass", "entries": [
        {"meta_event": "Footstep", "event_guid": "{3b37b5fb-524e-4eef-85f8-90618b15085b}"},
        {"meta_event": "Pet_Approval", "event_guid": "{00000000-0000-0000-0000-000000000000}"}]}]})");
}

} // namespace

TEST(NdaudioDump, JsonRoundTrip) {
    auto dir = scratch("ndaudio_rt");
    for (const auto& [name, j] : {std::pair{"mixer", mixer_json()}, std::pair{"meta", meta_json()}}) {
        write_text(dir / (std::string(name) + ".json"), j.dump());
        fs::path dat = dir / (std::string(name) + ".dat");
        ASSERT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / (std::string(name) + ".json")) + " " + q(dat), dir / "log"), 0)
            << slurp(dir / "log");
        // Back to JSON: the same document, name garbage included.
        fs::path back = dir / (std::string(name) + "_back.json");
        ASSERT_EQ(run(NDAUDIO_DUMP, "--json " + q(dat), back), 0) << slurp(back);
        EXPECT_EQ(json::parse(slurp(back)), j);
        // And to the same bytes again.
        fs::path dat2 = dir / (std::string(name) + "2.dat");
        ASSERT_EQ(run(NDAUDIO_DUMP, "--build " + q(back) + " " + q(dat2), dir / "log"), 0);
        EXPECT_EQ(read_file(dat), read_file(dat2));
    }
    // The fixed fields: 8 + 2 categories + 2 programs, sizes as the client reads them.
    EXPECT_EQ(fs::file_size(dir / "mixer.dat"),
              4u + 4 + (128 + 4 + (4 + 4 + 8) + (4 + 4 + 8)) + (128 + 4 + (4 + 4 + 4 + 14 * 4)) + 4 + 2 * (128 + 20));
}

TEST(NdaudioDump, ListingNamesPrograms) {
    auto dir = scratch("ndaudio_list");
    write_text(dir / "m.json", mixer_json().dump());
    ASSERT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "m.json") + " " + q(dir / "m.dat"), dir / "log"), 0);
    ASSERT_EQ(run(NDAUDIO_DUMP, q(dir / "m.dat"), dir / "list.txt"), 0);
    std::string list = slurp(dir / "list.txt");
    EXPECT_NE(list.find("2 categories, 2 programs"), std::string::npos) << list;
    EXPECT_NE(list.find("Reverb_Cave"), std::string::npos);
    EXPECT_NE(list.find("cutoff_hz=591.75"), std::string::npos);
    EXPECT_NE(list.find("room_db=-11"), std::string::npos);
}

TEST(NdaudioDump, RejectsBadInput) {
    auto dir = scratch("ndaudio_bad");
    write_text(dir / "m.json", mixer_json().dump());
    EXPECT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "m.json") + " " + q(dir / "none" / "m.dat"), dir / "log"), 1);
    for (const json& bad : {json(2.7), json(-1), json(4294967296)}) {
        json b = mixer_json();
        b["programs"][0]["priority"] = bad;
        write_text(dir / "n.json", b.dump());
        EXPECT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "n.json") + " " + q(dir / "n.dat"), dir / "log"), 1) << bad;
    }
    write_text(dir / "x.json", R"({"format": "Nope"})");
    EXPECT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "x.json") + " " + q(dir / "x.dat"), dir / "log"), 1);
    json j = mixer_json();
    j["categories"][0]["effects"][0]["type"] = "chorus";
    write_text(dir / "y.json", j.dump());
    EXPECT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "y.json") + " " + q(dir / "y.dat"), dir / "log"), 1);
    j = mixer_json();
    j["programs"][1]["name_raw"] = "00";
    write_text(dir / "w.json", j.dump());
    EXPECT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "w.json") + " " + q(dir / "w.dat"), dir / "log"), 1);
    write_file(dir / "z.dat", {1, 0, 0, 0, 5});
    EXPECT_EQ(run(NDAUDIO_DUMP, q(dir / "z.dat"), dir / "log"), 1);
}

// ---- fmod_extract and fsb_extract on a bank built here ----

namespace {

// A PCM16 mono bank of (name, frames), checksums as Designer 4.32 computes them.
std::vector<uint8_t> pcm_bank(const std::vector<std::pair<std::string, uint32_t>>& samples,
                              std::vector<std::vector<uint8_t>>& audio) {
    FsbFile fsb;
    fsb.magic = FSB4_MAGIC;
    fsb.version = 0x00040000;
    fsb.mode = 0x20;
    std::vector<std::string> names;
    for (const auto& [name, frames] : samples) {
        FsbSampleHeader s;
        s.name = name;
        s.length_samples = frames;
        s.compressed_size = s.length_samples * 2;
        s.loop_end = s.length_samples - 1;
        s.mode = 0x10 | 0x20 | 0x1;   // 16-bit, mono, loop off
        s.default_freq = 22050;
        s.default_vol = 1.0f;
        s.default_pri = 128;
        s.num_channels = 1;
        s.min_distance = 1.0f;
        s.max_distance = 10000.0f;
        fsb.samples.push_back(s);
        std::vector<uint8_t> pcm(s.compressed_size);
        for (size_t k = 0; k < pcm.size(); ++k) pcm[k] = static_cast<uint8_t>(k * 7 + audio.size());
        audio.push_back(pcm);
        fsb.data_size += (s.compressed_size + 31) & ~31u;
        names.push_back(s.name + ".wav");
    }
    fsb.num_samples = static_cast<uint32_t>(samples.size());
    fsb.sample_header_size = fsb.num_samples * 80;
    fsb.data_offset = 48 + fsb.sample_header_size;
    fsb.bank_checksums = fsb_bank_checksum(names);
    auto parsed = fsb_parse(fsb_write_samples(fsb, audio));
    parsed.header_reserved = fsb_header_md5(parsed);
    return fsb_write_samples(parsed, audio);
}

} // namespace

TEST(FsbExtract, OddSizesAndRepeatedNames) {
    auto dir = scratch("fsb_extract");
    std::vector<std::vector<uint8_t>> audio;
    write_file(dir / "b.fsb", fsb_encrypt(pcm_bank({{"a", 33}, {"b", 50}, {"A", 7}, {"b", 64}}, audio)));
    ASSERT_EQ(run(FSB_EXTRACT, q(dir / "b.fsb") + " " + q(dir / "out"), dir / "log"), 0) << slurp(dir / "log");
    EXPECT_EQ(read_file(dir / "out" / "a.pcm"), audio[0]);
    EXPECT_EQ(read_file(dir / "out" / "b.pcm"), audio[1]);
    EXPECT_EQ(read_file(dir / "out" / "A_2.pcm"), audio[2]);
    EXPECT_EQ(read_file(dir / "out" / "b_3.pcm"), audio[3]);
}

TEST(FmodExtract, RawVerifyRebuildsBank) {
    auto dir = scratch("extract");
    std::vector<std::vector<uint8_t>> audio;
    const auto plain = pcm_bank({{"tone_0", 64}, {"tone_1", 96}}, audio);
    fs::create_directories(dir / "in");
    write_file(dir / "in" / "Test_Bank.fsb", fsb_encrypt(plain));

    ASSERT_EQ(run(FMOD_EXTRACT, "--verify --no-audio " + q(dir / "in") + " " + q(dir / "out"), dir / "log"), 0)
        << slurp(dir / "log");
    std::string log = slurp(dir / "log");
    EXPECT_NE(log.find("1 identical, 0 different"), std::string::npos) << log;
    auto manifest = json::parse(slurp(dir / "out" / "manifest.json"));
    EXPECT_FALSE(manifest.empty());
    // The raw samples are the bank's bytes exactly.
    bool found = false;
    for (const auto& e : fs::recursive_directory_iterator(dir / "out" / "Raw")) {
        if (e.is_regular_file() && read_file(e.path()) == audio[0]) found = true;
    }
    EXPECT_TRUE(found);
}

// ---- real client audio (optional) ----

namespace {

fs::path env_dir(const char* var) {
    const char* v = std::getenv(var);
    return v && *v ? fs::path(v) : fs::path();
}

fs::path find_ci(const fs::path& dir, const std::string& name) {
    if (!fs::is_directory(dir)) return {};
    for (const auto& e : fs::directory_iterator(dir))
        if (audio_tools::lower(e.path().filename().string()) == audio_tools::lower(name)) return e.path();
    return {};
}

fs::path client_ndaudio() {
    fs::path root = env_dir("LU_CLIENT_DIR");
    if (root.empty()) return {};
    return find_ci(find_ci(find_ci(root, "res"), "audio"), "ndaudio");
}

} // namespace

TEST(RealClient, EveryBankRebuildsIdentical) {
    fs::path nd = client_ndaudio();
    if (nd.empty()) GTEST_SKIP() << "LU_CLIENT_DIR not set";
    auto dir = scratch("real_extract");
    EXPECT_EQ(run(FMOD_EXTRACT, "--verify --no-audio " + q(nd) + " " + q(dir / "out"), dir / "log"), 0)
        << slurp(dir / "log");
    EXPECT_NE(slurp(dir / "log").find(" 0 different"), std::string::npos) << slurp(dir / "log");
}

TEST(RealClient, NdaudioTablesMatchTheProjects) {
    fs::path nd = client_ndaudio();
    if (nd.empty()) GTEST_SKIP() << "LU_CLIENT_DIR not set";
    auto dir = scratch("real_ndaudio");
    fs::path mixer = find_ci(nd, "ndaudiomixer.dat"), meta = find_ci(nd, "ndaudiometaevents.dat");
    ASSERT_FALSE(mixer.empty());
    ASSERT_FALSE(meta.empty());
    ASSERT_EQ(run(NDAUDIO_DUMP, "--fev " + q(nd) + " " + q(meta), dir / "meta.txt"), 0);
    EXPECT_NE(slurp(dir / "meta.txt").find(" 0 GUIDs not found"), std::string::npos);
    ASSERT_EQ(run(NDAUDIO_DUMP, "--fev " + q(nd) + " " + q(mixer), dir / "mixer.txt"), 0);
    EXPECT_NE(slurp(dir / "mixer.txt").find("\n0 of "), std::string::npos);
    for (const auto& f : {mixer, meta}) {
        ASSERT_EQ(run(NDAUDIO_DUMP, "--json " + q(f), dir / "x.json"), 0);
        ASSERT_EQ(run(NDAUDIO_DUMP, "--build " + q(dir / "x.json") + " " + q(dir / "x.dat"), dir / "log"), 0);
        EXPECT_EQ(read_file(dir / "x.dat"), read_file(f)) << f;
    }
}

TEST(RealClient, FdpExportWritesProject) {
    fs::path nd = client_ndaudio();
    if (nd.empty()) GTEST_SKIP() << "LU_CLIENT_DIR not set";
    fs::path ui = find_ci(find_ci(nd, "ui"), "ui.fev");
    if (ui.empty()) GTEST_SKIP() << "no UI/UI.fev under " << nd;
    auto dir = scratch("real_fdp");
    ASSERT_EQ(run(FDP_EXPORT, "--silent-audio " + q(ui) + " " + q(dir / "out"), dir / "log"), 0) << slurp(dir / "log");
    bool fdp = false;
    for (const auto& e : fs::recursive_directory_iterator(dir / "out"))
        if (audio_tools::lower(e.path().extension().string()) == ".fdp") fdp = true;
    EXPECT_TRUE(fdp);
}

#ifndef _WIN32
TEST(RealClient, FdpExportFailsWithoutFfmpeg) {
    fs::path nd = client_ndaudio();
    if (nd.empty()) GTEST_SKIP() << "LU_CLIENT_DIR not set";
    fs::path fev = find_ci(find_ci(nd, "missions"), "missions.fev");
    ASSERT_FALSE(fev.empty());
    auto dir = scratch("real_fdp_no_ffmpeg");
    EXPECT_EQ(run("/usr/bin/env", "PATH=/nonexistent " + quote(FDP_EXPORT) + " " + q(fev) + " " + q(dir / "out"), dir / "log"), 1);
    EXPECT_NE(slurp(dir / "log").find("ffmpeg"), std::string::npos) << slurp(dir / "log");
}
#endif

TEST(RealClient, DowngradeConvertsEveryFev) {
    fs::path src = env_dir("LU_DOWNGRADE_DIR");
    if (src.empty()) GTEST_SKIP() << "LU_DOWNGRADE_DIR not set";
    auto dir = scratch("real_downgrade");
    EXPECT_EQ(run(FEV_DOWNGRADE, "--allow-lossy --dir " + q(src) + " " + q(dir / "out"), dir / "log"), 0)
        << slurp(dir / "log");
    EXPECT_NE(slurp(dir / "log").find(" 0 failed"), std::string::npos) << slurp(dir / "log");
}
