// What FmodView shows of a project's interactive music, and offers to do with it.

#include "fmod_view.h"
#include "music_map.h"
#include "music_objects.h"
#include "music_player.h"

#include "fmod/fdp/fdp_music_edit.h"

#include <QScrollArea>
#include <QTreeWidget>

#include <algorithm>
#include <stdexcept>

namespace audio_editor {

using namespace lu::assets;

namespace {

const char* kByName = "The game begins cues by their name or number. The name has to stay exactly the same, upper and lower case included, or a cue that it uses does nothing any more.";
const char* kGone = "What the game asks for does nothing any more.";
const char* kParameter = "The game sets the parameters by their name or number, so one that it uses has to keep its exact name.";

QString fileName(const std::string& path) {
    const QString p = QString::fromStdString(path);
    return p.mid(std::max(p.lastIndexOf('/'), p.lastIndexOf('\\')) + 1);
}

FmodPlace at(FmodPlace::Kind kind, uint32_t id, int part = -1) { return {kind, int(id), part}; }

// Objects of the music by their number, and how to show them.
struct Choices {
    QList<uint32_t> ids;
    QStringList names;
    void add(uint32_t id, const QString& name) { ids << id; names << name; }
};

Choices themes(const FdpMusic& m, const QString& none = {}) {
    Choices c;
    if (!none.isEmpty()) c.add(0, none);
    for (const auto& t : m.themes) c.add(t.thmd.theme_id, themeName(m, t.thmd.theme_id));
    return c;
}

// Those of one theme first.
Choices segments(const FdpMusic& m, uint32_t theme) {
    Choices c;
    for (const bool own : {true, false})
        for (const auto& s : m.segments)
            if ((s.sgmd.theme_id == theme) == own)
                c.add(s.sgmd.segment_id, segmentName(m, s.sgmd.segment_id) + (own ? QString() : ", of theme " + themeName(m, s.sgmd.theme_id)));
    return c;
}

} // namespace

// ── the tree ────────────────────────────────────────────────────────────────

void FmodView::addMusic(const FmodNode& node) {
    const auto& m = doc_.music();
    auto* music = entry(tree_->invisibleRootItem(), "Interactive music", &node);
    music->setData(0, kPlace, QVariant::fromValue(FmodPlace{FmodPlace::Music, 0}));
    std::map<std::pair<std::string, std::string>, const FmodNode*> nodes;
    for (const auto& c : node.children) nodes[{c.kind, c.key}] = &c;
    const auto nodeOf = [&](const char* kind, uint32_t id) {
        const auto n = nodes.find({kind, std::to_string(id)});
        return n == nodes.end() ? nullptr : n->second;
    };
    const auto put = [&](QTreeWidgetItem* parent, const QString& text, const char* kind, FmodPlace::Kind place, uint32_t id) {
        auto* item = entry(parent, text, nodeOf(kind, id));
        item->setData(0, kPlace, QVariant::fromValue(at(place, id)));
        return item;
    };
    if (!m.cues.empty()) {
        auto* folder = entry(music, QString("Cues (%1)").arg(m.cues.size()));
        for (const auto& [id, name] : m.cues) put(folder, QString::fromStdString(name), "cue", FmodPlace::Cue, id);
    }
    if (!m.themes.empty()) {
        auto* folder = entry(music, QString("Themes (%1)").arg(m.themes.size()));
        const auto cells = fdp_music_layout(m);
        for (const auto& t : m.themes) {
            auto* theme = put(folder, themeName(m, t.thmd.theme_id), "theme", FmodPlace::Theme, t.thmd.theme_id);
            // In the order they play.
            std::vector<std::pair<std::pair<int, int>, const FdpMusicSegment*>> list;
            for (const auto& s : m.segments)
                if (s.sgmd.theme_id == t.thmd.theme_id) {
                    const auto c = cells.find(s.sgmd.segment_id);
                    list.push_back({c == cells.end() ? std::pair(0, 0) : std::pair(c->second.col, c->second.row), &s});
                }
            std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (const auto& [cell, s] : list) {
                const uint32_t id = s->sgmd.segment_id;
                auto* item = put(theme, segmentName(m, id), "segment", FmodPlace::Segment, id);
                if (!s->samples.empty()) {
                    item->setData(0, kPlays, int(Plays::Segment));
                    item->setData(0, kIndex, int(s - m.segments.data()));
                }
                const auto* n = nodeOf("segment", id);
                for (size_t i = 0; i < s->samples.size(); ++i) {
                    auto* file = entry(item, i < s->files.size() ? fileName(s->files[i]) : QString("File %1").arg(i + 1), n ? &n->children.at(i) : nullptr, Plays::Sample, int(samples_.size()));
                    file->setData(0, kPlace, QVariant::fromValue(at(FmodPlace::Segment, id, int(i))));
                    samples_.push_back({s->samples[i].bank_name, s->samples[i].index, 0});
                }
                if (const auto links = m.links_from.find(id); links != m.links_from.end())
                    for (const uint32_t l : links->second)
                        if (const auto* link = fdp_link(m, l)) put(item, "→ " + segmentName(m, link->lnkd.end_segment_id), "link", FmodPlace::Link, l);
            }
        }
    }
    if (!m.parameters.empty()) {
        auto* folder = entry(music, QString("Parameters (%1)").arg(m.parameters.size()));
        for (const auto& [id, name] : m.parameters) put(folder, QString::fromStdString(name), "music parameter", FmodPlace::MusicParameter, id);
    }
    if (!m.timelines.empty()) {
        auto* folder = entry(music, QString("Timelines (%1)").arg(m.timelines.size()));
        for (const uint32_t id : m.timelines) put(folder, QString("Timeline %1").arg(id), "timeline", FmodPlace::Timeline, id);
    }
    if (!m.scenes.empty()) {
        auto* folder = entry(music, QString("Scenes (%1)").arg(m.scenes.size()));
        for (const auto& s : m.scenes) put(folder, QString("Scene %1").arg(s.scene_id), "scene", FmodPlace::Scene, s.scene_id);
    }
}

// ── settings ────────────────────────────────────────────────────────────────

// How the object stands to the others: lu-assets' fmod_tree() has that as text only.
void FmodView::musicProperties(const FmodPlace& p, QList<Property>& list) const {
    const auto& m = doc_.music();
    const uint32_t id = uint32_t(p.index);
    const auto drop = [&](std::initializer_list<const char*> names) {
        list.removeIf([&](const Property& x) { return std::any_of(names.begin(), names.end(), [&](const char* n) { return x.name == n; }); });
    };
    // An entry that a double click asks a question for.
    const auto asks = [](const QString& name, const QString& value, const QString& what) {
        Property x{name, value, {}};
        x.object = what;
        return x;
    };
    if (p.kind == FmodPlace::Cue) {
        const uint32_t theme = fdp_cue_theme(m, id);
        list.append(asks("Plays theme", theme ? themeName(m, theme) : QString("none"), "cue theme"));
    } else if (p.kind == FmodPlace::Scene) {
        // Its cues, each to be given another theme.
        list.clear();
        for (const auto& s : m.scenes)
            if (s.scene_id == id)
                for (const auto& c : s.cue_instances) {
                    Property x = asks(cueName(m, c.cue_id), "plays " + themeName(m, c.theme_id), id == FDP_SCENE ? "cue theme" : QString());
                    x.kind = FmodPlace::Cue;
                    x.id = int(c.cue_id);
                    list.append(x);
                }
    } else if (p.kind == FmodPlace::Theme) {
        const auto* t = fdp_theme(m, id);
        if (!t) return;
        drop({"Start segments", "End segments"});
        const auto& starts = t->thmd.start_sequence_ids;
        Property first{"Start segments", QString::number(starts.size()), {}};
        for (size_t i = 0; i < starts.size(); ++i) {
            const bool only = i < t->start_conditions.size() && !t->start_conditions[i].empty();
            Property s = asks(QString("%1. %2").arg(i + 1).arg(segmentName(m, starts[i])), only ? "if " + conditionText(m, t->start_conditions[i]) : QString("always"), "start segment");
            s.kind = FmodPlace::Segment;
            s.id = int(starts[i]);
            first.children.append(s);
        }
        Property last{"End segments", QString::number(t->thmd.end_sequence_ids.size()), {}};
        for (const uint32_t s : t->thmd.end_sequence_ids) last.children.append({segmentName(m, s), {}, {}});
        list << first << last;
    } else if (p.kind == FmodPlace::Segment && p.part < 0) {
        const auto* s = fdp_segment(m, id);
        const auto* t = s ? fdp_theme(m, s->sgmd.theme_id) : nullptr;
        if (!s) return;
        drop({"Theme", "Timeline"});
        for (auto& x : list)
            if (x.name == "Sync theme on beats") {
                x.value = stepsText(s->sgmd);
                if (x.value.isEmpty()) x.value = "none";
                x.object = "steps";
            }
        QString start = "no";
        if (t) {
            const auto& starts = t->thmd.start_sequence_ids;
            if (const auto i = size_t(std::find(starts.begin(), starts.end(), id) - starts.begin()); i < starts.size())
                start = QString("priority %1, %2").arg(i + 1).arg(i < t->start_conditions.size() && !t->start_conditions[i].empty() ? "if " + conditionText(m, t->start_conditions[i]) : QString("always"));
        }
        list.append(asks("Theme", t ? themeName(m, s->sgmd.theme_id) : QString("none"), "segment theme"));
        list.append(asks("Start segment", start, start == "no" ? "make start" : "start segment"));
        list.append(asks("End segment", t && std::count(t->thmd.end_sequence_ids.begin(), t->thmd.end_sequence_ids.end(), id) ? "yes" : "no", "make end"));
        list.append(asks("Timeline", s->sgmd.timeline_id ? QString::number(s->sgmd.timeline_id) : QString("none"), "timeline"));
        const auto from = m.links_from.find(id);
        Property links{"Segment links", QString::number(from == m.links_from.end() ? 0 : from->second.size()), {}};
        if (from != m.links_from.end())
            for (size_t i = 0; i < from->second.size(); ++i) {
                const auto* l = fdp_link(m, from->second[i]);
                if (!l) continue;
                Property x{QString("%1. → %2").arg(i + 1).arg(segmentName(m, l->lnkd.end_segment_id)), {}, {}};
                x.kind = FmodPlace::Link;
                x.id = int(from->second[i]);
                x.object = "link";
                x.children.append(asks("Condition", conditionText(m, l->condition), "condition"));
                const uint32_t f = l->lnkd.transition_flags;
                for (const auto& [field, flag] : {std::pair{"at segment end", FEV_MUSIC_TRANSITION_AT_SEGMENT_END}, {"on bar", FEV_MUSIC_TRANSITION_ON_BAR}, {"on beat", FEV_MUSIC_TRANSITION_ON_BEAT}}) {
                    const Setting* setting = findSetting("link", field);
                    x.children.append({setting->name, f & flag ? "yes" : "no", {}, setting});
                }
                links.children.append(x);
            }
        list.append(links);
        Property to{"Reached from", {}, {}};
        for (const auto& l : m.links)
            if (l.lnkd.end_segment_id == id)
                if (const uint32_t start_ = fdp_link_start(m, l.lnkd.link_id); start_ && start_ != id) to.children.append({segmentName(m, start_), "if " + conditionText(m, l.condition), {}});
        for (auto& x : to.children)
            if (x.value == "if none") x.value = "always";
        to.value = QString::number(to.children.size());
        list.append(to);
    } else if (p.kind == FmodPlace::Link) {
        const auto* l = fdp_link(m, id);
        if (!l) return;
        drop({"To", "Condition"});
        list.prepend(asks("Condition", conditionText(m, l->condition), "condition"));
        list.prepend(asks("To", segmentName(m, l->lnkd.end_segment_id), "link end"));
    }
    if (p.kind == FmodPlace::MusicParameter || p.kind == FmodPlace::Timeline || p.kind == FmodPlace::Cue) {
        Property used{"Used by", {}, {}};
        for (const QString& u : musicUsers(m, p)) used.children.append({u.section(": ", 0, 0), {}, {}});
        used.value = QString::number(used.children.size());
        list.append(used);
    }
}

void FmodView::showMusic(const FmodPlace& p) {
    const auto& m = doc_.music();
    const uint32_t id = uint32_t(p.index);
    uint32_t theme = 0, segment = 0, link = 0;
    if (p.kind == FmodPlace::Theme) theme = id;
    if (p.kind == FmodPlace::Cue) theme = fdp_cue_theme(m, id);
    if (p.kind == FmodPlace::Link) {
        link = id;
        if (const auto* s = fdp_segment(m, fdp_link_start(m, id))) theme = s->sgmd.theme_id;
    }
    if (p.kind == FmodPlace::Segment) {
        segment = id;
        if (const auto* s = fdp_segment(m, id)) theme = s->sgmd.theme_id;
    }
    mapArea_->setVisible(theme != 0);
    music_->setVisible(p.ofMusic());
    music_->setObject(p);
    if (!theme) return;
    if (map_->theme() != theme || !p.ofMusic() || mapStale_) map_->show(m, theme);
    mapStale_ = false;
    map_->select(segment, link);
    if (segment) mapArea_->ensureVisible(map_->box(segment).center().x(), map_->box(segment).center().y(), 120, 40);
}

void FmodView::pick(const FmodPlace& p) {
    for (QTreeWidgetItemIterator i(tree_); *i; ++i)
        if (place(*i) == p) {
            tree_->setCurrentItem(*i);
            tree_->scrollToItem(*i);
            return;
        }
}

// ── what can be done ────────────────────────────────────────────────────────

int FmodView::chooseSample(const QString& title, std::string& bank, uint32_t& sample) {
    QStringList names;
    QList<QPair<std::string, uint32_t>> samples;
    for (const auto& b : doc_.fev().banks) try {
        const auto& header = doc_.banks().header(b.name).samples;
        for (uint32_t k = 0; k < header.size(); ++k) {
            names << QString::fromStdString(b.name + " / " + header[k].name);
            samples.append({b.name, k});
        }
    } catch (const std::exception&) {
        // A missing bank has nothing to choose from.
    }
    if (names.isEmpty()) throw std::runtime_error("The project has no bank with sounds yet. Add one first.");
    const int k = askChoice(title, "Sound of a bank. A new one is added at the bank.", names, 0);
    if (k >= 0) {
        bank = samples[k].first;
        sample = samples[k].second;
    }
    return k;
}

void FmodView::askMusic(const FmodPlace& p, const QString& what) {
    const auto& m = doc_.music();
    const uint32_t id = uint32_t(p.index);
    if (what == "cue theme") {
        const auto c = themes(m, "none");
        const uint32_t now = fdp_cue_theme(m, id);
        if (const int k = askChoice("Theme", "Theme that the cue " + cueName(m, id) + " plays", c.names, int(c.ids.indexOf(now))); k >= 0 && c.ids[k] != now) setCueTheme(doc_, id, c.ids[k]);
    } else if (what == "condition") {
        const auto* l = fdp_link(m, id);
        if (l)
            if (const auto c = askCondition("Condition of the link", m, l->condition)) setLinkCondition(doc_, id, *c);
    } else if (what == "link end") {
        const auto* l = fdp_link(m, id);
        const auto* from = fdp_segment(m, fdp_link_start(m, id));
        if (!l) return;
        const auto c = segments(m, from ? from->sgmd.theme_id : 0);
        if (const int k = askChoice("Link", "Segment that the link leads to", c.names, int(c.ids.indexOf(l->lnkd.end_segment_id))); k >= 0 && c.ids[k] != l->lnkd.end_segment_id) setLinkEnd(doc_, id, c.ids[k]);
    } else if (const auto* s = fdp_segment(m, id)) {
        const auto* t = fdp_theme(m, s->sgmd.theme_id);
        if (what == "start segment" && t) {
            const auto& starts = t->thmd.start_sequence_ids;
            const auto i = size_t(std::find(starts.begin(), starts.end(), id) - starts.begin());
            if (i < t->start_conditions.size())
                if (const auto c = askCondition("Condition of the start segment", m, t->start_conditions[i])) setStartCondition(doc_, id, *c);
        } else if (what == "make start") {
            setStart(doc_, id, true);
        } else if (what == "make end" && t) {
            setEnd(doc_, id, std::count(t->thmd.end_sequence_ids.begin(), t->thmd.end_sequence_ids.end(), id) == 0);
        } else if (what == "steps") {
            if (const auto steps = askSteps("Sync theme on beats", s->sgmd.time_signature_beats, s->sgmd.step_sequence); steps && *steps != s->sgmd.step_sequence) setSteps(doc_, id, *steps);
        } else if (what == "timeline") {
            Choices c;
            c.add(0, "none");
            for (const uint32_t x : m.timelines) c.add(x, QString("Timeline %1").arg(x));
            QList<uint32_t> all;
            for (const auto& x : places()) if (x.kind == FmodPlace::Segment && x.part < 0) all << uint32_t(x.index);
            if (!all.contains(id)) all = {id};
            if (const int k = askChoice("Timeline", "Segments on one timeline stay in step: one that begins while another plays begins in its middle.", c.names, int(c.ids.indexOf(s->sgmd.timeline_id))); k >= 0)
                setTimeline(doc_, all, c.ids[k]);
        } else if (what == "segment theme") {
            QList<uint32_t> all;
            for (const auto& x : places()) if (x.kind == FmodPlace::Segment && x.part < 0) all << uint32_t(x.index);
            if (!all.contains(id)) all = {id};
            const auto c = themes(m);
            if (const int k = askChoice("Move to theme", "Its links stay. It is no start or end segment in the other theme.", c.names, int(c.ids.indexOf(s->sgmd.theme_id))); k >= 0 && c.ids[k] != s->sgmd.theme_id) moveSegments(doc_, all, c.ids[k]);
        }
    }
}

QList<FmodView::Action> FmodView::musicActions(const FmodPlace& p) {
    QList<Action> list;
    auto add = [&](const QString& text, std::function<void()> run, bool enabled = true) { list.append({text, std::move(run), enabled}); };
    auto line = [&] { list.append(Action{}); };
    auto ask = [&](const QString& text, const char* what, bool enabled = true) { add(text, [=, this] { askMusic(p, what); }, enabled); };
    const auto& m = doc_.music();
    const uint32_t id = uint32_t(p.index);
    // Deleting says what uses it, and what the game may ask for.
    auto remove = [&](const QString& what, const QString& name, std::function<void()> run, bool game) {
        add("Delete…", [=, this] {
            const auto users = musicUsers(doc_.music(), p);
            QString text = game ? QString("%1 is deleted. %2").arg(name, kGone) : name + " is deleted.";
            if (!users.isEmpty()) text += " It is in use:";
            if ((!game && users.isEmpty()) || askWarning("Delete " + what, text, users, "Delete")) run();
        });
    };
    switch (p.kind) {
    case FmodPlace::Music:
        add("New cue…", [=, this] {
            const auto name = askName("New cue", "Name", {}, "The game begins it by this name.");
            if (!name) return;
            const auto c = themes(doc_.music(), "none");
            if (const int k = c.ids.size() == 1 ? 0 : askChoice("New cue", "Theme that it plays", c.names, 0); k >= 0) createCue(doc_, *name, c.ids[k]);
        });
        add("New theme", [=, this] { createTheme(doc_); });
        add("New parameter…", [=, this] { if (const auto name = askName("New parameter", "Name", {}, "The game sets it by this name.")) createMusicParameter(doc_, *name); });
        add("New timeline", [=, this] { createTimeline(doc_); });
        break;
    case FmodPlace::Cue:
        ask("Theme…", "cue theme");
        add("Take out of the scene", [=, this] {
            if (askWarning("Take out of the scene", QString("The cue %1 stays, but plays nothing. ").arg(cueName(doc_.music(), id)) + kGone, {}, "Take out")) setCueTheme(doc_, id, 0);
        }, fdp_cue_theme(m, id) != 0);
        line();
        add("Rename…", [=, this] { if (const auto name = askName("Rename cue", "Name", cueName(doc_.music(), id), kByName)) renameCue(doc_, id, *name); });
        add("Duplicate", [=, this] { duplicateCue(doc_, id); });
        line();
        remove("cue", "The cue " + cueName(m, id), [=, this] { deleteCue(doc_, id); }, true);
        break;
    case FmodPlace::Scene:
        add("Add cue…", [=, this] {
            const auto& now = doc_.music();
            Choices cues;
            for (const auto& [cue, name] : now.cues)
                if (!fdp_cue_theme(now, cue)) cues.add(cue, QString::fromStdString(name));
            if (cues.ids.isEmpty()) throw std::runtime_error("Every cue of the music is in the scene already.");
            const int k = askChoice("Add cue", "Cue that plays nothing yet", cues.names, 0);
            if (k < 0) return;
            const auto c = themes(now);
            if (const int t = askChoice("Add cue", "Theme that the cue " + cues.names[k] + " plays", c.names, 0); t >= 0) setCueTheme(doc_, cues.ids[k], c.ids[t]);
        }, id == FDP_SCENE && !m.themes.empty());
        break;
    case FmodPlace::MusicParameter:
        add("Rename…", [=, this] { if (const auto name = askName("Rename parameter", "Name", musicParameterName(doc_.music(), id), kParameter)) renameMusicParameter(doc_, id, *name); });
        line();
        remove("parameter", "The parameter " + musicParameterName(m, id), [=, this] { deleteMusicParameter(doc_, id); }, true);
        break;
    case FmodPlace::Timeline:
        remove("timeline", QString("Timeline %1").arg(id), [=, this] { deleteTimeline(doc_, id); }, false);
        break;
    case FmodPlace::Theme: {
        add("New segment…", [=, this] {
            std::string bank;
            uint32_t sample = 0;
            if (chooseSample("New segment", bank, sample) >= 0) createSegment(doc_, id, bank, sample);
        });
        add("New segment without a file", [=, this] { createSegment(doc_, id); });
        add("New cue playing it…", [=, this] { if (const auto name = askName("New cue", "Name", {}, "The game begins it by this name.")) createCue(doc_, *name, id); });
        line();
        add("Duplicate", [=, this] { duplicateTheme(doc_, id); });
        line();
        const bool cues = std::any_of(m.scenes.begin(), m.scenes.end(), [&](const auto& s) { return std::any_of(s.cue_instances.begin(), s.cue_instances.end(), [&](const auto& c) { return c.theme_id == id; }); });
        remove("theme", "The theme " + themeName(m, id), [=, this] { deleteTheme(doc_, id); }, cues);
        break;
    }
    case FmodPlace::Segment: {
        if (p.part >= 0) {
            for (const int by : {-1, 1}) add(by < 0 ? "Move up" : "Move down", [=, this] { moveSegmentFile(doc_, id, p.part, by); }, canMoveFile(doc_, id, p.part, by));
            add("Other file…", [=, this] {
                std::string bank;
                uint32_t sample = 0;
                if (chooseSample("Other file", bank, sample) >= 0) setSegmentFile(doc_, id, p.part, bank, sample);
            });
            add("Remove from the segment", [=, this] { removeSegmentFile(doc_, id, p.part); });
            break;
        }
        QList<uint32_t> all;
        for (const auto& x : places())
            if (x.kind == FmodPlace::Segment && x.part < 0) all << uint32_t(x.index);
        if (!all.contains(id)) all = {id};
        const auto* s = fdp_segment(m, id);
        const auto* t = s ? fdp_theme(m, s->sgmd.theme_id) : nullptr;
        const bool start = t && std::count(t->thmd.start_sequence_ids.begin(), t->thmd.start_sequence_ids.end(), id);
        const bool end = t && std::count(t->thmd.end_sequence_ids.begin(), t->thmd.end_sequence_ids.end(), id);
        if (all.size() == 1) {
            add("Link to…", [=, this] {
                const auto* from = fdp_segment(doc_.music(), id);
                const auto c = segments(doc_.music(), from ? from->sgmd.theme_id : 0);
                if (const int k = askChoice("New link", "Segment that can follow " + segmentName(doc_.music(), id), c.names, int(c.ids.indexOf(id))); k >= 0) createLink(doc_, id, c.ids[k]);
            });
            add("Loop: link to itself", [=, this] { createLink(doc_, id, id); });
            add("Add file…", [=, this] {
                std::string bank;
                uint32_t sample = 0;
                if (chooseSample("Add file", bank, sample) >= 0) addSegmentFile(doc_, id, bank, sample);
            });
            line();
            add(start ? "No start segment any more" : "Make it a start segment", [=, this] { setStart(doc_, id, !start); });
            ask("Start condition…", "start segment", start);
            for (const int by : {-1, 1}) add(by < 0 ? "Start priority up" : "Start priority down", [=, this] { moveStart(doc_, id, by); }, canMoveStart(doc_, id, by));
            add(end ? "No end segment any more" : "Make it an end segment", [=, this] { setEnd(doc_, id, !end); });
            ask("Sync theme on beats…", "steps");
        }
        ask("Timeline…", "timeline", !m.timelines.empty());
        ask("Move to theme…", "segment theme", m.themes.size() > 1);
        line();
        if (all.size() == 1) add("Duplicate", [=, this] { duplicateSegment(doc_, id); });
        add("Delete…", [=, this] {
            QStringList users;
            for (const uint32_t x : all)
                for (const QString& u : musicUsers(doc_.music(), at(FmodPlace::Segment, x)))
                    if (!users.contains(u)) users << u;
            const QString what = all.size() == 1 ? "The segment " + segmentName(doc_.music(), id) + " is deleted, with its own links." : QString("%1 segments are deleted, with their own links.").arg(all.size());
            if (users.isEmpty() || askWarning("Delete segment", what + " It is in use:", users, "Delete")) deleteSegments(doc_, all);
        });
        break;
    }
    case FmodPlace::Link:
        ask("Condition…", "condition");
        ask("Other segment…", "link end");
        for (const int by : {-1, 1}) add(by < 0 ? "Priority up" : "Priority down", [=, this] { moveLink(doc_, id, by); }, canMoveLink(doc_, id, by));
        line();
        add("Delete link", [=, this] { deleteLink(doc_, id); });
        break;
    default: break;
    }
    return list;
}

} // namespace audio_editor
