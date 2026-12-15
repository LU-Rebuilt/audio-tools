// audio_decode.h
// Decoding FSB samples into audio files with ffmpeg (shared by fdp_export and
// fmod_extract). Needs ffmpeg on PATH.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "fmod/fsb/fsb_reader.h"

namespace audio_tools {

namespace fs = std::filesystem;

inline std::string shell_quote(const std::string& s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    return o + "'";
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

// Decode an FSB sample into `dest` (format from its extension), exactly `frames`
// long (cut or padded with silence). Multichannel MPEG samples (one MPEG stream per
// channel pair, see fsb_mpeg_streams) are decoded stream by stream and merged.
// Scratch files go to `tmp_dir`. Returns false if the sample's codec is not handled
// or ffmpeg fails.
inline bool write_decoded(const fs::path& dest, std::span<const uint8_t> data, const lu::assets::FsbSampleHeader& h,
                          uint32_t frames, const fs::path& tmp_dir) {
    fs::create_directories(dest.parent_path());
    fs::create_directories(tmp_dir);
    const uint16_t ch = h.num_channels ? h.num_channels : 1;
    const uint32_t rate = h.default_freq ? h.default_freq : 44100;
    std::string inputs;
    std::vector<fs::path> scratch;
    auto put = [&](std::span<const uint8_t> bytes) {
        fs::path p = tmp_dir / ("sample" + std::to_string(scratch.size()) + ".bin");
        std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                                 static_cast<std::streamsize>(bytes.size()));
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
        for (const auto& p : parts) inputs += " -f mp3 -i " + shell_quote(put(p).string());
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
    std::string cmd = "ffmpeg -y -hide_banner -loglevel error" + inputs + filter + " -ar " + std::to_string(rate) +
                      " -ac " + std::to_string(ch) + " -c:a " + codec + " -f " + fmt + " " +
                      shell_quote(dest.string());
    bool ok = std::system(cmd.c_str()) == 0;
    for (const auto& p : scratch) {
        std::error_code ec;
        fs::remove(p, ec);
    }
    return ok;
}

} // namespace audio_tools
