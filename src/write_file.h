// write_file.h
// Write a whole file, or throw: a full disk or a missing folder must not look like success.
#pragma once

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace audio_tools {

inline void write_file(const std::filesystem::path& p, const void* data, size_t size) {
    std::ofstream f(p, std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    f.close();
    if (!f) throw std::runtime_error("cannot write " + p.string());
}

} // namespace audio_tools
