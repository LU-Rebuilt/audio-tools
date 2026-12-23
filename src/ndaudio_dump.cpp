// ndaudio_dump.cpp
// Read, check and rebuild the client's NDAudio tables, NDAudioMixer.dat and
// NDAudioMetaEvents.dat (res/audio/NDAudio/).
//
// Usage:
//   ndaudio_dump [--fev <dir>] <file.dat>...       readable listing
//   ndaudio_dump --json [--fev <dir>] <file.dat>   the whole file as JSON
//   ndaudio_dump --build <in.json> <out.dat>       write a .dat from (edited) JSON
//
// --fev <dir> loads every .fev under <dir> and checks the tables against them: each meta
// event GUID is looked up among the FEVs' events (the listing shows the event's path,
// or UNRESOLVED), and each mixer category path among the FEVs' event categories.
//
// JSON from --json rebuilds the identical file with --build: a name whose field held
// bytes after its terminator keeps them as "<field>_raw" (hex), used while the text is
// unchanged. Effect types, reverb values and program fields are named after the
// client's use of them (see lu-assets netdevil/audio/ndaudio/ndaudio_types.h).

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "fmod/fev/fev_reader.h"
#include "netdevil/audio/ndaudio/ndaudio_reader.h"
#include "netdevil/audio/ndaudio/ndaudio_writer.h"
#include "write_file.h"

namespace fs = std::filesystem;
using namespace lu::assets;
using json = nlohmann::ordered_json;

namespace {

std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

const char* effect_name(NdMixerEffectType t) {
    switch (t) {
    case NdMixerEffectType::VOLUME: return "volume";
    case NdMixerEffectType::PITCH: return "pitch";
    case NdMixerEffectType::LOWPASS_SIMPLE: return "lowpass_simple";
    case NdMixerEffectType::HIGHPASS: return "highpass";
    case NdMixerEffectType::SFX_REVERB: return "sfx_reverb";
    }
    return "?";
}

NdMixerEffectType effect_type(const std::string& s) {
    for (uint32_t t = 0; t <= 4; ++t)
        if (s == effect_name(static_cast<NdMixerEffectType>(t))) return static_cast<NdMixerEffectType>(t);
    throw std::runtime_error("unknown effect type \"" + s + "\"");
}

// The keyframe values' names, per effect type, in file order.
std::vector<const char*> value_names(NdMixerEffectType t) {
    switch (t) {
    case NdMixerEffectType::VOLUME: return {"volume_db"};
    case NdMixerEffectType::PITCH: return {"pitch_semitones"};
    case NdMixerEffectType::LOWPASS_SIMPLE: return {"cutoff_hz"};
    case NdMixerEffectType::HIGHPASS: return {"cutoff_hz", "resonance"};
    case NdMixerEffectType::SFX_REVERB:
        return {"dry_level_db", "room_db", "room_hf_db", "decay_time", "decay_hf_ratio",
                "reflections_level_db", "reflections_delay", "reverb_level_db", "reverb_delay",
                "diffusion", "density", "hf_reference", "room_lf_db", "lf_reference"};
    }
    return {};
}

// A float as the shortest decimal that reads back as the same float (-8.33, not
// -8.329999923706055), so the JSON is readable and edits stay exact.
double fnum(float f) {
    char b[32];
    auto r = std::to_chars(b, b + sizeof b - 1, f);
    *r.ptr = 0;
    return std::strtod(b, nullptr);
}

// ---- JSON <-> fixed strings ----

bool has_tail(const NdFixedString& s) {
    for (size_t i = s.value.size(); i < s.raw.size(); ++i)
        if (s.raw[i] != 0) return true;
    return false;
}

std::string hex(const std::vector<uint8_t>& d) {
    static const char* x = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) { s += x[b >> 4]; s += x[b & 15]; }
    return s;
}

std::vector<uint8_t> unhex(const std::string& s) {
    std::vector<uint8_t> d;
    for (size_t i = 0; i + 1 < s.size(); i += 2) d.push_back(static_cast<uint8_t>(std::stoi(s.substr(i, 2), nullptr, 16)));
    return d;
}

void put(json& j, const char* key, const NdFixedString& s) {
    j[key] = s.value;
    if (has_tail(s)) j[std::string(key) + "_raw"] = hex(s.raw);
}

NdFixedString get(const json& j, const char* key) {
    NdFixedString s(j.at(key).get<std::string>());
    if (j.contains(std::string(key) + "_raw")) s.raw = unhex(j[std::string(key) + "_raw"].get<std::string>());
    return s;
}

json to_json(const NdMixerFile& f) {
    json j;
    j["format"] = "NDAudioMixer";
    j["version"] = f.version;
    j["programs"] = json::array();
    for (const auto& p : f.programs) {
        json o;
        put(o, "name", p.name);
        o["id"] = p.id;
        o["priority"] = p.priority;
        o["fade_in"] = fnum(p.fade_in);
        o["fade_out"] = fnum(p.fade_out);
        o["duration"] = fnum(p.duration);
        j["programs"].push_back(o);
    }
    j["categories"] = json::array();
    for (const auto& c : f.categories) {
        json o;
        put(o, "name", c.name);
        o["effects"] = json::array();
        for (const auto& e : c.effects) {
            json eo;
            eo["type"] = effect_name(e.type);
            auto names = value_names(e.type);
            eo["keyframes"] = json::array();
            for (const auto& k : e.keyframes) {
                json ko;
                ko["program"] = k.program_id;
                for (size_t i = 0; i < k.values.size() && i < names.size(); ++i) ko[names[i]] = fnum(k.values[i]);
                eo["keyframes"].push_back(ko);
            }
            o["effects"].push_back(eo);
        }
        j["categories"].push_back(o);
    }
    return j;
}

// JSON numbers convert without a word: 2.7 to 2, -1 to 4294967295.
uint32_t whole_number(const json& o, const char* name) {
    const json& v = o.at(name);
    if (!v.is_number_unsigned() || v.get<uint64_t>() > UINT32_MAX)
        throw std::runtime_error(std::string("\"") + name + "\" must be a whole number from 0 to 4294967295, not " + v.dump());
    return v.get<uint32_t>();
}

NdMixerFile mixer_from_json(const json& j) {
    NdMixerFile f;
    if (j.contains("version")) f.version = whole_number(j, "version");
    for (const auto& o : j.at("programs")) {
        NdMixerProgram p;
        p.name = get(o, "name");
        p.id = whole_number(o, "id");
        p.priority = whole_number(o, "priority");
        p.fade_in = o.at("fade_in");
        p.fade_out = o.at("fade_out");
        p.duration = o.at("duration");
        f.programs.push_back(p);
    }
    for (const auto& o : j.at("categories")) {
        NdMixerCategory c;
        c.name = get(o, "name");
        for (const auto& eo : o.at("effects")) {
            NdMixerEffect e;
            e.type = effect_type(eo.at("type"));
            for (const auto& ko : eo.at("keyframes")) {
                NdMixerKeyframe k;
                k.program_id = whole_number(ko, "program");
                for (const char* n : value_names(e.type)) k.values.push_back(ko.at(n));
                e.keyframes.push_back(k);
            }
            c.effects.push_back(e);
        }
        f.categories.push_back(c);
    }
    return f;
}

json to_json(const NdMetaEventsFile& f) {
    json j;
    j["format"] = "NDAudioMetaEvents";
    j["version"] = f.version;
    j["meta_events"] = json::array();
    for (const auto& m : f.meta_events) {
        json o;
        put(o, "name", m);
        j["meta_events"].push_back(o);
    }
    j["sets"] = json::array();
    for (const auto& s : f.sets) {
        json o;
        put(o, "name", s.name);
        o["entries"] = json::array();
        for (const auto& e : s.entries) {
            json eo;
            put(eo, "meta_event", e.meta_event);
            put(eo, "event_guid", e.event_guid);
            o["entries"].push_back(eo);
        }
        j["sets"].push_back(o);
    }
    return j;
}

NdMetaEventsFile meta_from_json(const json& j) {
    NdMetaEventsFile f;
    if (j.contains("version")) f.version = whole_number(j, "version");
    for (const auto& o : j.at("meta_events")) f.meta_events.push_back(get(o, "name"));
    for (const auto& o : j.at("sets")) {
        NdMetaEventSet s;
        s.name = get(o, "name");
        for (const auto& eo : o.at("entries")) s.entries.push_back({get(eo, "meta_event"), get(eo, "event_guid")});
        f.sets.push_back(s);
    }
    return f;
}

// ---- FEV cross-check ----

struct FevIndex {
    std::map<std::string, std::string> event_by_guid;  // lowercase "{...}" -> project/group/event
    std::set<std::string> categories;                  // lowercase "master/..."
    size_t files = 0;
};

std::string guid_text(const uint8_t g[16]) {
    char b[40];
    std::snprintf(b, sizeof b, "{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                  g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13],
                  g[14], g[15]);
    return b;
}

void index_groups(FevIndex& ix, const std::vector<FevEventGroup>& groups, const std::string& prefix) {
    for (const auto& g : groups) {
        std::string path = prefix + "/" + g.name;
        for (const auto& e : g.events) ix.event_by_guid.emplace(guid_text(e.guid), path + "/" + e.name);
        index_groups(ix, g.subgroups, path);
    }
}

void index_categories(FevIndex& ix, const FevEventCategory& c, const std::string& prefix) {
    std::string path = prefix.empty() ? c.name : prefix + "/" + c.name;
    ix.categories.insert(lower(path));
    for (const auto& s : c.subcategories) index_categories(ix, s, path);
}

FevIndex load_fevs(const fs::path& dir) {
    FevIndex ix;
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        if (!e.is_regular_file() || lower(e.path().extension().string()) != ".fev") continue;
        try {
            auto fev = fev_parse(read_file(e.path()));
            index_groups(ix, fev.event_groups, fev.project_name);
            index_categories(ix, fev.root_category, "");
            ++ix.files;
        } catch (const std::exception& ex) {
            std::fprintf(stderr, "warning: %s: %s\n", e.path().string().c_str(), ex.what());
        }
    }
    return ix;
}

// ---- listings ----

void list_mixer(const NdMixerFile& f, const FevIndex* ix) {
    std::map<uint32_t, std::string> prog;
    std::printf("NDAudioMixer version %u: %zu categories, %zu programs\n\n", f.version,
                f.categories.size(), f.programs.size());
    std::printf("Programs   id  priority  fade_in  fade_out  duration  name\n");
    for (const auto& p : f.programs) {
        prog[p.id] = p.name.value;
        std::printf("         %4u  %8u  %7g  %8g  %8g  %s\n", p.id, p.priority, p.fade_in, p.fade_out,
                    p.duration, p.name.value.c_str());
    }
    size_t missing = 0;
    for (const auto& c : f.categories) {
        bool known = !ix || ix->categories.count(lower(c.name.value));
        if (!known) ++missing;
        std::printf("\n%s%s\n", c.name.value.c_str(), known ? "" : "   [no such FEV category]");
        for (const auto& e : c.effects) {
            auto names = value_names(e.type);
            std::printf("  %s\n", effect_name(e.type));
            for (const auto& k : e.keyframes) {
                auto it = prog.find(k.program_id);
                std::printf("    %-26s", it == prog.end() ? ("program " + std::to_string(k.program_id) + " ?").c_str()
                                                         : it->second.c_str());
                for (size_t i = 0; i < k.values.size(); ++i) std::printf(" %s=%g", names[i], k.values[i]);
                std::printf("\n");
            }
        }
    }
    if (ix) std::printf("\n%zu of %zu categories not found in %zu FEVs\n", missing, f.categories.size(), ix->files);
}

void list_meta(const NdMetaEventsFile& f, const FevIndex* ix) {
    std::printf("NDAudioMetaEvents version %u: %zu meta events, %zu sets\n", f.version,
                f.meta_events.size(), f.sets.size());
    std::set<std::string> declared;
    for (const auto& m : f.meta_events) declared.insert(m.value);
    size_t entries = 0, empty = 0, unresolved = 0, undeclared = 0;
    for (const auto& s : f.sets) {
        std::printf("\n%s (%zu)\n", s.name.value.c_str(), s.entries.size());
        for (const auto& e : s.entries) {
            ++entries;
            std::string where;
            if (e.event_guid.value == "{00000000-0000-0000-0000-000000000000}") {
                where = "(none)";
                ++empty;
            } else if (ix) {
                auto it = ix->event_by_guid.find(lower(e.event_guid.value));
                if (it != ix->event_by_guid.end()) where = it->second;
                else { where = "UNRESOLVED"; ++unresolved; }
            }
            bool decl = declared.count(e.meta_event.value);
            if (!decl) ++undeclared;
            std::printf("  %-32s %s %s%s\n", e.meta_event.value.c_str(), e.event_guid.value.c_str(), where.c_str(),
                        decl ? "" : "  [meta event not declared]");
        }
    }
    std::printf("\n%zu entries, %zu without a sound", entries, empty);
    if (ix) std::printf(", %zu GUIDs not found in %zu FEVs", unresolved, ix->files);
    std::printf(", %zu using undeclared meta events\n", undeclared);
}

int usage() {
    std::fprintf(stderr,
                 "usage: ndaudio_dump [--fev <dir>] <file.dat>...\n"
                 "       ndaudio_dump --json [--fev <dir>] <file.dat>\n"
                 "       ndaudio_dump --build <in.json> <out.dat>\n");
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    bool as_json = false;
    std::optional<fs::path> fev_dir;
    std::vector<fs::path> files;
    try {
        for (size_t i = 0; i < args.size(); ++i) {
            if (args[i] == "--build") {
                if (args.size() != i + 3) return usage();
                json j = json::parse(read_file(args[i + 1]));
                std::string fmt = j.value("format", "");
                std::vector<uint8_t> out;
                if (fmt == "NDAudioMixer") out = ndmixer_write(mixer_from_json(j));
                else if (fmt == "NDAudioMetaEvents") out = ndmetaevents_write(meta_from_json(j));
                else throw std::runtime_error("JSON \"format\" must be NDAudioMixer or NDAudioMetaEvents");
                audio_tools::write_file(args[i + 2], out.data(), out.size());
                std::fprintf(stderr, "wrote %s (%zu bytes)\n", args[i + 2].c_str(), out.size());
                return 0;
            }
            if (args[i] == "--json") as_json = true;
            else if (args[i] == "--fev" && i + 1 < args.size()) fev_dir = args[++i];
            else if (!args[i].empty() && args[i][0] == '-') return usage();
            else files.push_back(args[i]);
        }
        if (files.empty() || (as_json && files.size() != 1)) return usage();

        FevIndex ix;
        if (fev_dir) ix = load_fevs(*fev_dir);
        const FevIndex* pix = fev_dir ? &ix : nullptr;

        for (const auto& path : files) {
            auto data = read_file(path);
            // Both files start with a bare version; the mixer layout is tried first
            // (each parser demands the records end exactly at end of file).
            std::optional<NdMixerFile> mixer;
            std::optional<NdMetaEventsFile> meta;
            try {
                mixer = ndmixer_parse(data);
            } catch (const NdAudioError&) {
                meta = ndmetaevents_parse(data);
            }
            if (as_json) {
                std::printf("%s\n", (mixer ? to_json(*mixer) : to_json(*meta)).dump(2).c_str());
                continue;
            }
            if (files.size() > 1) std::printf("==== %s\n", path.string().c_str());
            if (mixer) list_mixer(*mixer, pix);
            else list_meta(*meta, pix);
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
        return 1;
    }
    return 0;
}
