#pragma once
// What the fmod_diff command and the FMOD Diff app share.
#include "fmod/diff/fmod_diff.h"

#include <filesystem>
#include <string>
#include <vector>

struct DiffInput {
    std::filesystem::path path;
    std::string bytes;
    bool project = false;       // a .fdp, not a .fev
    lu::assets::FmodNode tree;
};

struct DiffResult {
    DiffInput before, after;
    std::vector<lu::assets::FmodChange> changes;
    std::string summary;                // one or two sentences
    std::vector<std::string> warnings;  // segments whose length depends on rounding
};

// Reads and compares two .fev files or two .fdp projects. Throws std::exception with a
// message for the user when it cannot.
DiffResult diff_files(const std::filesystem::path& before, const std::filesystem::path& after);

// The result as a web page that needs no other file.
std::string diff_page(const DiffResult& result);

inline constexpr const char* kAboutRounding =
    "These numbers differ only past the 6th digit, which can't be heard. Designer keeps 6 digits when it saves a project.";

std::string utf8(const std::filesystem::path& path);
