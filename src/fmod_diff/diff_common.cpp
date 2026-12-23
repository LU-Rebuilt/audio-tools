#include "diff_common.h"

#include "fmod/fev/fev_reader.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace lu::assets;

std::string utf8(const fs::path& path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

namespace {

DiffInput load_input(const fs::path& path) {
    DiffInput in;
    in.path = path;
    std::ifstream f(in.path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + utf8(in.path));
    in.bytes.assign(std::istreambuf_iterator<char>(f), {});
    const std::string magic = in.bytes.substr(0, 4);
    in.project = magic != "FEV1" && magic != "RIFF";
    in.tree = in.project
        ? fmod_tree_from_project(in.bytes)
        : fmod_tree(fev_parse({reinterpret_cast<const uint8_t*>(in.bytes.data()), in.bytes.size()}));
    return in;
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

std::string risk_line(const FmodLengthRisk& r, const DiffInput& in) {
    return "In " + utf8(in.path.filename()) + ", segment " + r.segment + " can build as " + seconds(r.shorter) +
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
button{font:inherit;padding:7px 12px;border:1px solid var(--line);border-radius:7px;background:var(--card);color:inherit;cursor:pointer}input[type=search]{flex:1;min-width:200px;font:inherit;padding:7px 11px;border:1px solid var(--line);border-radius:7px;background:var(--card);color:inherit}
h2{font-size:15px;margin:0;overflow-wrap:anywhere}h2 small{color:var(--dim);font-weight:400}
table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--line);table-layout:fixed}
td{padding:6px 10px;border-top:1px solid var(--line);vertical-align:top;overflow-wrap:anywhere}tr:first-child td{border-top:0}td:first-child{width:30%;color:var(--dim)}
.o{color:var(--old);background:var(--oldbg)}.n{color:var(--new);background:var(--newbg)}.none{color:var(--dim)}
summary{cursor:pointer}summary h2{display:inline}details.group{border:1px solid var(--line);border-radius:8px;padding:10px 14px;margin:18px 0}
details.group>summary{font-weight:600}details.group>p{color:var(--dim);margin:6px 0 14px}details.item{margin:0 0 14px}details.item>summary{margin-bottom:4px}
details.group[open]>summary{margin-bottom:8px}
</style></head><body><main>)PAGE";

const char* kScript = R"PAGE(<script>
const find=document.getElementById('find'),none=document.getElementById('none');
const items=[...document.querySelectorAll('details.item')],groups=[...document.querySelectorAll('details.group')];
for(const d of [...items,...groups])d.dataset.open=d.open?1:'';
find.oninput=()=>{const t=find.value.trim().toLowerCase();let any=false;
for(const d of items){const head=d.querySelector('summary').textContent.toLowerCase().includes(t);let left=0;
for(const r of d.querySelectorAll('tr')){const ok=!t||head||r.textContent.toLowerCase().includes(t);r.hidden=!ok;left+=ok}
d.hidden=!left;d.open=t?left>0:!!d.dataset.open;any=any||left>0}
for(const g of groups){const hit=[...g.querySelectorAll('details.item')].some(d=>!d.hidden);g.hidden=!hit;g.open=t?hit:!!g.dataset.open}
none.hidden=any||!t};
document.getElementById('all').onclick=e=>{const open=[...items,...groups].some(d=>!d.open);
for(const d of [...items,...groups])d.open=open};
</script></main></body></html>)PAGE";

using Changes = std::vector<const FmodChange*>;

std::string row(const FmodChange& c, const std::string& first) {
    const bool whole = c.field.empty();
    std::string h = "<tr><td>" + esc(first) + "</td>";
    if (c.type == FmodChange::Type::Reordered) return h + "<td colspan=2>changed</td></tr>";
    h += c.type == FmodChange::Type::Added ? "<td class=none>not there</td>"
                                           : "<td class=o>" + esc(whole ? "there" : c.before) + "</td>";
    h += c.type == FmodChange::Type::Removed ? "<td class=none>not there</td>"
                                             : "<td class=n>" + esc(whole ? "there" : c.after) + "</td>";
    return h + "</tr>";
}

// One block for each object, with its settings.
std::string by_object(const Changes& list, bool open) {
    std::string h;
    for (size_t i = 0; i < list.size();) {
        const std::string& object = list[i]->object;
        const size_t cut = object.rfind(" / ");
        h += std::string("<details class=item") + (open ? " open" : "") + "><summary><h2>" +
             esc(object.empty() ? "project" : cut == std::string::npos ? object : object.substr(cut + 3));
        if (cut != std::string::npos) h += " <small>in " + esc(object.substr(0, cut)) + "</small>";
        h += "</h2></summary><table>";
        for (; i < list.size() && list[i]->object == object; ++i)
            h += row(*list[i], list[i]->field.empty() ? "the whole entry" : list[i]->field);
        h += "</table></details>";
    }
    return h;
}

// One block for each setting, with the objects that have it.
std::string by_setting(const Changes& list) {
    std::map<std::string, Changes> settings;
    for (const auto* c : list) settings[c->kind + ": " + c->field].push_back(c);
    std::string h;
    for (const auto& [name, objects] : settings) {
        const auto& c = *objects[0];
        const bool added = c.type == FmodChange::Type::Added;
        h += "<details class=item><summary><h2>" + esc(name) + " <small>" + (added ? "added, " : "removed, was ") +
             esc(added ? c.after : c.before) + ", on " + std::to_string(objects.size()) + "</small></h2></summary><table>";
        for (const auto* o : objects) h += row(*o, o->object.empty() ? "project" : o->object);
        h += "</table></details>";
    }
    return h;
}

std::string group(const std::string& title, const std::string& about, const std::string& body) {
    return "<details class=group><summary>" + esc(title) + "</summary><p>" + esc(about) + "</p>" + body + "</details>";
}

}  // namespace

DiffResult diff_files(const fs::path& before, const fs::path& after) {
    DiffResult r;
    r.before = load_input(before);
    r.after = load_input(after);
    const DiffInput &a = r.before, &b = r.after;
    if (a.project != b.project) throw std::runtime_error("Give two .fev files or two .fdp files, not one of each.");
    r.changes = fmod_diff(a.tree, b.tree);
    const auto real = std::count_if(r.changes.begin(), r.changes.end(), [](const auto& c) { return !c.editor_only; });
    const auto rounding = std::count_if(r.changes.begin(), r.changes.end(), [](const auto& c) { return c.rounding && !c.editor_only; });

    if (a.bytes == b.bytes) r.summary = "The files are identical.";
    else if (r.changes.empty()) r.summary = "The files differ, but not in anything this tool reads.";
    else if (real == 0 && std::any_of(r.changes.begin(), r.changes.end(), [](const auto& c) { return c.filled_in; }))
        r.summary = "No changes besides settings that only one of the files has, on most of its objects.";
    else if (real == 0 && a.project) r.summary = "Nothing that Designer builds into the .fev has changed.";
    else r.summary = std::to_string(real) + (real == 1 ? " change" : " changes") +
                     (real && rounding == real ? ", only rounding: it sounds the same."
                      : rounding       ? ", of which " + std::to_string(rounding) + " only rounding."
                                       : ".");
    if (!a.project && a.bytes != b.bytes) {
        size_t n = 0;
        for (size_t i = 0; i < std::min(a.bytes.size(), b.bytes.size()); ++i) n += a.bytes[i] != b.bytes[i];
        r.summary += a.bytes.size() == b.bytes.size()
                         ? " The files are the same size, and " + std::to_string(n) + (n == 1 ? " byte differs." : " bytes differ.")
                         : " The files are " + std::to_string(a.bytes.size()) + " and " + std::to_string(b.bytes.size()) + " bytes.";
    }
    if (a.project)
        for (const DiffInput* in : {&a, &b})
            for (const auto& risk : fmod_length_risks(in->bytes)) r.warnings.push_back(risk_line(risk, *in));
    return r;
}

std::string diff_page(const DiffResult& r) {
    const auto& [a, b, changes, summary, warnings] = r;
    Changes real, rounding, editor, filled_in;
    for (const auto& c : changes)
        (c.filled_in ? filled_in : c.editor_only ? editor : c.rounding ? rounding : real).push_back(&c);
    std::string h = kPage;
    h += "<h1>What changed</h1><p class=files><b>Before</b> " + esc(utf8(a.path)) + "<br><b>After</b> " +
         esc(utf8(b.path)) + "</p><p class=sum>" + esc(summary) + "</p>";
    for (const auto& w : warnings) h += "<p class=warn>" + esc(w) + "</p>";
    h += "<div class=bar><input type=search id=find placeholder=\"Find an event, segment or setting\" "
         "aria-label=\"Find\"><button id=all>Open or close all</button></div>";
    h += by_object(real, true);
    if (!rounding.empty())
        h += group("Rounding only (" + std::to_string(rounding.size()) + ")", kAboutRounding, by_object(rounding, false));
    if (!editor.empty())
        h += group("Editor-only changes (" + std::to_string(editor.size()) + ")",
                   "Names, notes, positions and settings Designer keeps for itself. They do not reach the .fev.",
                   by_object(editor, false));
    if (!filled_in.empty())
        h += group("Settings only one Designer version has (" + std::to_string(filled_in.size()) + ")",
                   "Only one of the two files has these settings at all, and most objects have the same value.",
                   by_setting(filled_in));
    return h + "<p id=none class=none hidden>Nothing found.</p>" + kScript;
}
