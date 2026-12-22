// fmod_diff: what changed between two .fev files, or two FMOD Designer projects (.fdp).
#include "fmod/diff/fmod_diff.h"
#include "fmod/fev/fev_reader.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace lu::assets;

namespace {

struct Input {
    fs::path path;
    std::string bytes;
    bool project = false;
    FmodNode tree;
};

Input load(const char* arg) {
    Input in;
    in.path = arg;
    std::ifstream f(in.path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + in.path.string());
    in.bytes.assign(std::istreambuf_iterator<char>(f), {});
    const std::string magic = in.bytes.substr(0, 4);
    in.project = magic != "FEV1" && magic != "RIFF";
    in.tree = in.project
        ? fmod_tree_from_project(in.bytes)
        : fmod_tree(fev_parse({reinterpret_cast<const uint8_t*>(in.bytes.data()), in.bytes.size()}));
    return in;
}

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

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

std::string seconds(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

std::string risk_line(const FmodLengthRisk& r, const Input& in) {
    return "In " + in.path.filename().string() + ", segment " + r.segment + " can build as " + seconds(r.shorter) +
           " s or " + seconds(r.longer) + " s. Its file " + r.file + " is noted as " + r.noted_length +
           " s, right between two beats, so rounding decides.";
}

const char* kPage = R"PAGE(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>FMOD diff</title><style>
:root{--bg:#fbfbfa;--fg:#1d2126;--dim:#626a73;--line:#dcdfe3;--card:#fff;--old:#a8321f;--oldbg:#fbeae7;--new:#1c6b3c;--newbg:#e6f4ea;--warn:#7a5200;--warnbg:#fff4d9}
@media(prefers-color-scheme:dark){:root{--bg:#16191d;--fg:#e6e8ea;--dim:#9aa3ad;--line:#30363d;--card:#1d2126;--old:#ff9d8c;--oldbg:#3a211d;--new:#86d9a4;--newbg:#1b3224;--warn:#f3cd7a;--warnbg:#37301c}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.5 system-ui,sans-serif}
main{max-width:1100px;margin:auto;padding:28px 20px 80px}h1{font-size:22px;margin:0 0 4px}.files{color:var(--dim);margin:0 0 18px;overflow-wrap:anywhere}
.files b{color:var(--fg);font-weight:600}.sum{font-size:17px;margin:0 0 16px}
.warn{background:var(--warnbg);color:var(--warn);border-radius:8px;padding:10px 14px;margin:0 0 12px}
.bar{display:flex;gap:16px;flex-wrap:wrap;align-items:center;position:sticky;top:0;background:var(--bg);padding:10px 0;border-bottom:1px solid var(--line);margin-bottom:14px}
input[type=search]{flex:1;min-width:200px;font:inherit;padding:7px 11px;border:1px solid var(--line);border-radius:7px;background:var(--card);color:inherit}
section{margin:0 0 18px}h2{font-size:15px;margin:0 0 4px;overflow-wrap:anywhere}h2 small{color:var(--dim);font-weight:400}
table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--line);table-layout:fixed}
td{padding:6px 10px;border-top:1px solid var(--line);vertical-align:top;overflow-wrap:anywhere}tr:first-child td{border-top:0}td:first-child{width:30%;color:var(--dim)}
.o{color:var(--old);background:var(--oldbg)}.n{color:var(--new);background:var(--newbg)}.q{opacity:.65}.none{color:var(--dim)}
</style></head><body><main>)PAGE";

const char* kScript = R"PAGE(<script>
const find=document.getElementById('find'),quiet=document.getElementById('quiet'),none=document.getElementById('none');
function show(){const t=find.value.toLowerCase();let any=false;
for(const s of document.querySelectorAll('section')){let left=0;const head=s.querySelector('h2').textContent.toLowerCase();
for(const r of s.querySelectorAll('tr')){const ok=(!r.classList.contains('q')||quiet.checked)&&(!t||head.includes(t)||r.textContent.toLowerCase().includes(t));r.hidden=!ok;left+=ok}
s.hidden=!left;any=any||left>0}none.hidden=any}
find.oninput=quiet.onchange=show;show();
</script></main></body></html>)PAGE";

std::string page(const Input& a, const Input& b, const std::vector<FmodChange>& changes,
                 const std::string& summary, const std::vector<std::string>& warnings, size_t quiet) {
    std::string h = kPage;
    h += "<h1>What changed</h1><p class=files><b>Before</b> " + esc(a.path.string()) + "<br><b>After</b> " +
         esc(b.path.string()) + "</p><p class=sum>" + esc(summary) + "</p>";
    for (const auto& w : warnings) h += "<p class=warn>" + esc(w) + "</p>";
    h += "<div class=bar><input type=search id=find placeholder=\"Find an event, segment or setting\" "
         "aria-label=\"Find\"><label" + std::string(quiet ? "" : " hidden") +
         "><input type=checkbox id=quiet> Show " + std::to_string(quiet) + " editor-only changes</label></div>";
    for (size_t i = 0; i < changes.size();) {
        const std::string& object = changes[i].object;
        const size_t cut = object.rfind(" / ");
        h += "<section><h2>" + esc(object.empty() ? "project" : cut == std::string::npos ? object : object.substr(cut + 3));
        if (cut != std::string::npos) h += " <small>in " + esc(object.substr(0, cut)) + "</small>";
        h += "</h2><table>";
        for (; i < changes.size() && changes[i].object == object; ++i) {
            const auto& c = changes[i];
            const bool whole = c.field.empty();
            h += c.editor_only ? "<tr class=q><td>" : "<tr><td>";
            h += esc(whole ? "the whole entry" : c.field) + "</td>";
            if (c.type == FmodChange::Type::Reordered) h += "<td colspan=2>changed</td>";
            else {
                h += c.type == FmodChange::Type::Added ? "<td class=none>not there</td>"
                                                      : "<td class=o>" + esc(whole ? "there" : c.before) + "</td>";
                h += c.type == FmodChange::Type::Removed ? "<td class=none>not there</td>"
                                                        : "<td class=n>" + esc(whole ? "there" : c.after) + "</td>";
            }
            h += "</tr>";
        }
        h += "</table></section>";
    }
    return h + "<p id=none class=none hidden>Nothing to show.</p>" + kScript;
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
        const Input a = load(files[0]), b = load(files[1]);
        if (a.project != b.project) throw std::runtime_error("give two .fev files or two .fdp files, not one of each");
        const auto changes = fmod_diff(a.tree, b.tree);
        const auto quiet = static_cast<size_t>(
            std::count_if(changes.begin(), changes.end(), [](const auto& c) { return c.editor_only; }));
        const size_t real = changes.size() - quiet;

        std::string summary;
        if (a.bytes == b.bytes) summary = "The files are identical.";
        else if (changes.empty())
            summary = "The files differ, but not in anything this tool reads.";
        else if (real == 0) summary = "Nothing that Designer builds into the .fev has changed.";
        else summary = std::to_string(real) + (real == 1 ? " change." : " changes.");
        if (!a.project && a.bytes != b.bytes) {
            size_t n = 0;
            for (size_t i = 0; i < std::min(a.bytes.size(), b.bytes.size()); ++i) n += a.bytes[i] != b.bytes[i];
            summary += a.bytes.size() == b.bytes.size()
                           ? " The files are the same size, and " + std::to_string(n) + (n == 1 ? " byte differs." : " bytes differ.")
                           : " The files are " + std::to_string(a.bytes.size()) + " and " + std::to_string(b.bytes.size()) + " bytes.";
        }
        std::vector<std::string> warnings;
        if (a.project)
            for (const Input* in : {&a, &b})
                for (const auto& r : fmod_length_risks(in->bytes)) warnings.push_back(risk_line(r, *in));

        if (text_only) {
            std::puts(summary.c_str());
            for (const auto& w : warnings) std::printf("Warning: %s\n", w.c_str());
            for (const auto& c : changes)
                if (all || !c.editor_only) std::printf("  %s%s\n", line(c).c_str(), c.editor_only ? "  [editor only]" : "");
            if (quiet && !all) std::printf("  (%zu editor-only changes not shown; --all shows them)\n", quiet);
        } else {
            const bool open = html.empty();
            const fs::path out = open ? fs::temp_directory_path() / ("fmod_diff_" + std::to_string(
                std::chrono::system_clock::now().time_since_epoch().count()) + ".html") : fs::path(html);
            std::ofstream f(out, std::ios::binary);
            f << page(a, b, changes, summary, warnings, quiet);
            f.close();
            if (!f) throw std::runtime_error("cannot write " + out.string());
            std::puts(summary.c_str());
            if (!open || !open_in_browser(out)) std::printf("Page: %s\n", out.string().c_str());
        }
        return a.bytes == b.bytes ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 2;
    }
}
