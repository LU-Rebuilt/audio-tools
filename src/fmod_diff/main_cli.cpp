// fmod_diff: what changed between two .fev files, or two FMOD Designer projects (.fdp).
#include "diff_common.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace fs = std::filesystem;
using namespace lu::assets;

namespace {

std::string line(const FmodChange& c) {
    std::string s = c.object.empty() ? "project" : c.object;
    if (!c.field.empty()) s += ": " + c.field;
    switch (c.type) {
        case FmodChange::Type::Changed: return s + ": " + c.before + " -> " + c.after;
        case FmodChange::Type::Added: return c.field.empty() ? "added " + s : s + ": added, " + c.after;
        case FmodChange::Type::Removed: return c.field.empty() ? "removed " + s : s + ": removed, was " + c.before;
        case FmodChange::Type::Reordered: return s + " changed";
    }
    return s;
}

bool open_in_browser(const fs::path& p) {
#ifdef _WIN32
    const std::string cmd = "start \"\" \"" + p.string() + "\"";
#elif defined(__APPLE__)
    const std::string cmd = "open \"" + p.string() + "\"";
#else
    const std::string cmd = "xdg-open \"" + p.string() + "\" >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

int usage() {
    std::puts("usage: fmod_diff [--text | --html FILE] [--all] <before> <after>\n"
              "\n"
              "Shows what changed between two .fev files, or two FMOD Designer projects (.fdp).\n"
              "By default it opens a page in the browser. On Windows, two files can also be\n"
              "dropped onto fmod_diff.exe together.\n"
              "\n"
              "  --text       print the changes instead\n"
              "  --html FILE  write the page to FILE, without opening it\n"
              "  --all        with --text, also print changes that only matter inside Designer\n"
              "\n"
              "Exit code: 0 the files match, 1 they differ, 2 error.");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    bool text_only = false, all = false;
    std::string html;
    std::vector<const char*> files;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--text") text_only = true;
        else if (a == "--all") all = true;
        else if (a == "--html" && i + 1 < argc) html = argv[++i];
        else if (a.starts_with("--")) return usage();
        else files.push_back(argv[i]);
    }
    if (files.size() != 2 || (text_only && !html.empty())) return usage();

    try {
        const DiffResult r = diff_files(files[0], files[1]);
        if (text_only) {
            std::puts(r.summary.c_str());
            for (const auto& w : r.warnings) std::printf("Warning: %s\n", w.c_str());
            for (const auto& c : r.changes)
                if (all || !c.editor_only) std::printf("  %s%s\n", line(c).c_str(), c.editor_only ? "  [editor only]" : c.rounding ? "  [rounding only]" : "");
            const auto quiet = std::count_if(r.changes.begin(), r.changes.end(), [](const auto& c) { return c.editor_only; });
            if (quiet && !all) std::printf("  (%td editor-only changes not shown; --all shows them)\n", quiet);
        } else {
            const bool open = html.empty();
            const fs::path out = open ? fs::temp_directory_path() / ("fmod_diff_" + std::to_string(
                std::chrono::system_clock::now().time_since_epoch().count()) + ".html") : fs::path(html);
            std::ofstream f(out, std::ios::binary);
            f << diff_page(r);
            f.close();
            if (!f) throw std::runtime_error("cannot write " + utf8(out));
            std::puts(r.summary.c_str());
            if (!open || !open_in_browser(out)) std::printf("Page: %s\n", utf8(out).c_str());
        }
        return r.before.bytes == r.after.bytes ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 2;
    }
}
