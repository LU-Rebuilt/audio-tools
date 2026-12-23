// audio_decode.h
// Decoding FSB samples into audio files with ffmpeg (shared by fdp_export and
// fmod_extract). Needs ffmpeg on PATH.
#pragma once

#include <optional>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "fmod/fsb/fsb_reader.h"
#include "write_file.h"

namespace audio_tools {

namespace fs = std::filesystem;

// A command-line argument quoted for the shell std::system uses.
inline std::string shell_quote(const std::string& s) {
#ifdef _WIN32
    return "\"" + s + "\"";   // no Windows file name has a double quote
#else
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    return o + "'";
#endif
}

inline bool have_ffmpeg() {
#ifdef _WIN32
    return std::system("ffmpeg -version >nul 2>&1") == 0;
#else
    return std::system("ffmpeg -version >/dev/null 2>&1") == 0;
#endif
}

inline std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

// The ffmpeg output codec and container for an audio file name: the format its
// extension names (.wav, .aif/.aiff, .ogg, .mp3); anything else is written as WAV.
inline void codec_for(const fs::path& dest, std::string& codec, std::string& fmt) {
    std::string ext = lower(dest.extension().string());
    if (ext == ".aif" || ext == ".aiff") { codec = "pcm_s16be"; fmt = "aiff"; }
    else if (ext == ".ogg") { codec = "libvorbis -q:a 8"; fmt = "ogg"; }
    else if (ext == ".mp3") { codec = "libmp3lame -b:a 256k"; fmt = "mp3"; }
    else { codec = "pcm_s16le"; fmt = "wav"; }
}

// Mark a loop region (source frames, end inclusive) in a WAV file: a smpl chunk with
// one forward loop, which Designer 4.32 takes as the sample's loop points. It reads no
// loop from AIFF (MARK/INST tried) or other formats: returns false for those.
inline bool add_loop(const fs::path& file, uint32_t rate, uint32_t start, uint32_t end) {
    std::vector<uint8_t> d;
    {
        std::ifstream f(file, std::ios::binary);
        d.assign(std::istreambuf_iterator<char>(f), {});
    }
    if (d.size() < 12) return false;
    auto le32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i))); };
    if (!memcmp(d.data(), "RIFF", 4) && !memcmp(d.data() + 8, "WAVE", 4)) {
        std::vector<uint8_t> c = {'s', 'm', 'p', 'l'};
        le32(c, 36 + 24);
        for (uint32_t x : {0u, 0u, rate ? 1000000000u / rate : 0u, 60u, 0u, 0u, 0u, 1u, 0u}) le32(c, x);
        for (uint32_t x : {0u, 0u, start, end, 0u, 0u}) le32(c, x);   // cue id, forward, start, end, fraction, forever
        d.insert(d.end(), c.begin(), c.end());
        uint32_t riff = static_cast<uint32_t>(d.size() - 8);
        for (int i = 0; i < 4; ++i) d[4 + i] = uint8_t(riff >> (8 * i));
    } else {
        return false;
    }
    write_file(file, d.data(), d.size());
    return true;
}

// The length of a WAV or AIFF file, from its header.
inline std::optional<double> file_seconds(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    unsigned char h[12];
    if (!f.read(reinterpret_cast<char*>(h), 12)) return {};
    const std::string form(h, h + 4);
    const bool aiff = form == "FORM";
    if (!aiff && form != "RIFF") return {};
    auto u32 = [&](const unsigned char* p) {
        return aiff ? uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]
                    : uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0];
    };
    uint32_t rate = 0, block = 0;
    unsigned char c[8], b[18];
    while (f.read(reinterpret_cast<char*>(c), 8)) {
        const std::string id(c, c + 4);
        const uint32_t size = u32(c + 4);
        const auto next = f.tellg() + std::streamoff(size) + std::streamoff(size & 1);
        if (aiff && id == "COMM" && size >= 18 && f.read(reinterpret_cast<char*>(b), 18)) {
            // frames at 2; the rate at 8 is an 80-bit float
            const int exponent = ((b[8] & 0x7f) << 8 | b[9]) - 16383;
            const double hz = std::ldexp(static_cast<double>(u32(b + 10)), exponent - 31);
            if (hz <= 0) return {};
            return u32(b + 2) / hz;
        }
        if (!aiff && id == "fmt " && size >= 16 && f.read(reinterpret_cast<char*>(b), 16)) {
            rate = u32(b + 4);
            block = b[12] | b[13] << 8;
        }
        if (!aiff && id == "data") {
            if (!rate || !block) return {};
            return static_cast<double>(size / block) / rate;
        }
        f.clear();
        f.seekg(next);
    }
    return {};
}

// Decode an FSB sample into `dest` (format from its extension), as long as its
// source file was (cut or padded with silence), with its loop region if it had one. Multichannel MPEG samples (one MPEG stream per
// channel pair, see fsb_mpeg_streams) are decoded stream by stream and merged.
// Scratch files go to `tmp_dir`. Returns false if the sample's codec is not handled
// or ffmpeg fails.
inline bool write_decoded(const fs::path& dest, std::span<const uint8_t> data, const lu::assets::FsbSampleHeader& h,
                          const lu::assets::FsbSource& src, const fs::path& tmp_dir) {
    const uint32_t frames = src.frames;
    fs::create_directories(dest.parent_path());
    fs::create_directories(tmp_dir);
    const uint16_t ch = h.num_channels ? h.num_channels : 1;
    const uint32_t rate = h.default_freq ? h.default_freq : 44100;
    std::string inputs;
    std::vector<fs::path> scratch;
    auto put = [&](std::span<const uint8_t> bytes) {
        fs::path p = tmp_dir / ("sample" + std::to_string(scratch.size()) + ".bin");
        write_file(p, bytes.data(), bytes.size());
        scratch.push_back(p);
        return p;
    };
    size_t streams = 1;
    if (h.mode & 0x200) {   // MPEG
        std::vector<std::vector<uint8_t>> parts;
        try {
            parts = lu::assets::fsb_mpeg_streams(data, ch);
        } catch (const std::exception&) {
            parts = {std::vector<uint8_t>(data.begin(), data.end())};   // let ffmpeg resync
        }
        streams = parts.size();
        for (const auto& p : parts) {
            // Each stream goes to ffmpeg inside a WAV (format tag 0x50 MPEG, 0x55 layer
            // III): its MPEG demuxer drops the first frame of a short stream while
            // probing, and opens none with mixed headers (one- and two-frame clicks).
            const uint16_t sch = static_cast<uint16_t>(streams > 1 ? 2 : ch);
            const bool layer3 = p.size() > 1 && ((p[1] >> 1) & 3) == 1;
            std::vector<uint8_t> w;
            auto le32 = [&](uint32_t x) { for (int k = 0; k < 4; ++k) w.push_back(uint8_t(x >> (8 * k))); };
            auto le16 = [&](uint16_t x) { w.push_back(uint8_t(x)); w.push_back(uint8_t(x >> 8)); };
            w.insert(w.end(), {'R', 'I', 'F', 'F'});
            le32(static_cast<uint32_t>(4 + 8 + 16 + 8 + p.size()));
            w.insert(w.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
            le32(16);
            le16(layer3 ? 0x55 : 0x50);
            le16(sch);
            le32(rate);
            le32(rate * sch * 2);
            le16(1);
            le16(0);
            w.insert(w.end(), {'d', 'a', 't', 'a'});
            le32(static_cast<uint32_t>(p.size()));
            w.insert(w.end(), p.begin(), p.end());
            inputs += " -f wav -i " + shell_quote(put(w).string());
        }
    } else if (h.mode & 0x10) {   // 16-bit PCM
        inputs = " -f s16le -ar " + std::to_string(rate) + " -ac " + std::to_string(ch) + " -i " +
                 shell_quote(put(data).string());
    } else {
        return false;
    }
    std::string codec, fmt;
    codec_for(dest, codec, fmt);
    std::string pad = "apad=whole_len=" + std::to_string(frames) + ",atrim=end_sample=" + std::to_string(frames);
    std::string filter = streams > 1 ? " -filter_complex " + shell_quote([&] {
        std::string f;
        for (size_t i = 0; i < streams; ++i) f += "[" + std::to_string(i) + ":a]";
        return f + "amerge=inputs=" + std::to_string(streams) + "," + pad;
    }()) : " -af " + pad;
    std::string cmd = "ffmpeg -nostdin -y -hide_banner -loglevel error" + inputs + filter + " -ar " + std::to_string(rate) +
                      " -ac " + std::to_string(ch) + " -c:a " + codec + " -f " + fmt + " " +
                      shell_quote(dest.string());
    bool ok = std::system(cmd.c_str()) == 0;
    if (ok && src.has_loop && !add_loop(dest, rate, src.loop_start, src.loop_end))
        fprintf(stderr, "  %s: loop region not kept (format has no loop markers)\n", dest.string().c_str());
    for (const auto& p : scratch) {
        std::error_code ec;
        fs::remove(p, ec);
    }
    return ok;
}

} // namespace audio_tools
