#include "fmod_objects.h"

#include "game_check.h"

#include "fmod/fev/fev_edit.h"
#include "fmod/fev/fev_reader.h"
#include "fmod/fev/fev_sample_use.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QRandomGenerator>
#include <QSet>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

namespace audio_editor {

using namespace lu::assets;

namespace {

std::runtime_error failure(const QString& text) { return std::runtime_error(text.toStdString()); }
QString text(const std::string& s) { return QString::fromStdString(s); }
bool sameText(const std::string& a, const std::string& b) { return text(a).compare(text(b), Qt::CaseInsensitive) == 0; }

void need(const QString& wrong) { if (!wrong.isEmpty()) throw failure(wrong); }

FmodPlace at(FmodPlace::Kind kind, int index, int part = -1, int sound = -1) { return {kind, index, part, sound}; }
FmodPlace atEvent(int index, int part = -1, int sound = -1) { return at(FmodPlace::Event, index, part, sound); }

// Finding objects in a copy of the project, counted as FmodDocument does.
struct GroupAt { std::vector<FevEventGroup>* list = nullptr; size_t place = 0; FevEventGroup* parent = nullptr;
                 FevEventGroup& group() const { return list->at(place); } };
struct EventAt { FevEventGroup* group = nullptr; size_t place = 0;
                 FevEvent& event() const { return group->events.at(place); } };
struct CategoryAt { FevEventCategory* parent = nullptr; size_t place = 0;
                    FevEventCategory& category() const { return parent->subcategories.at(place); } };

template <class F> void eachGroup(std::vector<FevEventGroup>& list, FevEventGroup* parent, const F& before, const F& after) {
    for (size_t i = 0; i < list.size(); ++i) {
        before(GroupAt{&list, i, parent});
        eachGroup(list[i].subgroups, &list[i], before, after);
        after(GroupAt{&list, i, parent});
    }
}

std::vector<GroupAt> groupsOf(FevFile& fev) {
    std::vector<GroupAt> all;
    using F = std::function<void(const GroupAt&)>;
    eachGroup<F>(fev.event_groups, nullptr, [&](const GroupAt& g) { all.push_back(g); }, [](const GroupAt&) {});
    return all;
}

std::vector<EventAt> eventsOf(FevFile& fev) {
    std::vector<EventAt> all;
    using F = std::function<void(const GroupAt&)>;
    eachGroup<F>(fev.event_groups, nullptr, [](const GroupAt&) {}, [&](const GroupAt& g) {
        for (size_t i = 0; i < g.group().events.size(); ++i) all.push_back({&g.group(), i});
    });
    return all;
}

void categoriesBelow(FevEventCategory& c, std::vector<CategoryAt>& all) {
    for (size_t i = 0; i < c.subcategories.size(); ++i) {
        all.push_back({&c, i});
        categoriesBelow(c.subcategories[i], all);
    }
}
// Without the first one, which is place 0.
CategoryAt categoryIn(FevFile& fev, int index) {
    std::vector<CategoryAt> all;
    categoriesBelow(fev.root_category, all);
    return all.at(size_t(index) - 1);
}
FevEventCategory& categoryOf(FevFile& fev, int index) { return index ? categoryIn(fev, index).category() : fev.root_category; }

FevEvent& eventIn(FevFile& fev, int index) { return eventsOf(fev).at(size_t(index)).event(); }

// Where an object is that was just put somewhere.
int placeOf(FevFile& fev, const FevEvent& e) {
    const auto all = eventsOf(fev);
    for (size_t i = 0; i < all.size(); ++i)
        if (&all[i].event() == &e) return int(i);
    return 0;
}
int placeOf(FevFile& fev, const FevEventGroup& g) {
    const auto all = groupsOf(fev);
    for (size_t i = 0; i < all.size(); ++i)
        if (&all[i].group() == &g) return int(i);
    return 0;
}
int placeOf(FevFile& fev, const FevEventCategory& c) {
    std::vector<CategoryAt> all;
    categoriesBelow(fev.root_category, all);
    for (size_t i = 0; i < all.size(); ++i)
        if (&all[i].category() == &c) return int(i) + 1;
    return 0;
}

template <class List> bool taken(const List& list, const std::string& name, const void* but = nullptr) {
    return std::any_of(list.begin(), list.end(), [&](const auto& x) { return &x != but && sameText(x.name, name); });
}

template <class List> void needFree(const List& list, const std::string& name, const char* what, const void* but = nullptr) {
    if (taken(list, name, but)) throw failure(QString("There is already %1 with the name %2 here.").arg(what, text(name)));
}

// "Bang 2" beside "Bang".
std::string copyName(const std::string& name, const std::function<bool(const std::string&)>& used) {
    std::string base = name;
    if (const size_t space = base.rfind(' '); space != std::string::npos && space + 1 < base.size() && base.find_first_not_of("0123456789", space + 1) == std::string::npos)
        base.resize(space);
    for (int i = 2;; ++i)
        if (const std::string n = base + " " + std::to_string(i); !used(n)) return n;
}

// GUIDs that neither this project has nor another one that the game loads with it.
class Guids {
public:
    Guids(const FmodDocument& doc, const FevFile& fev) {
        for (const auto& e : fev_event_ids(fev)) used_.insert(e.guid);
        for (const auto& p : projectsBeside(doc.path()).projects)
            for (const auto& e : p.events) used_.insert(e.guid);
    }
    void give(FevEvent& e) {
        std::array<uint8_t, 16> guid;
        do {
            for (auto& b : guid) b = uint8_t(QRandomGenerator::system()->bounded(256));
            fev_set_guid(e, guid);
            std::copy(std::begin(e.guid), std::end(e.guid), guid.begin());
        } while (!used_.insert(guid).second);
    }

private:
    std::set<std::array<uint8_t, 16>> used_;
};

bool isMaster(const FevFile& fev, const std::string& category) { return category.empty() || category == fev.root_category.name; }

// The category of a new event in a group: what most events there have, or in the groups around
// it, or in the project.
std::string categoryFor(FevFile& fev, const FevEventGroup* group) {
    std::vector<std::string> paths;
    std::function<void(const FevEventCategory&, const std::string&)> list = [&](const FevEventCategory& c, const std::string& above) {
        for (const auto& s : c.subcategories) {
            paths.push_back(above + s.name);
            list(s, above + s.name + "/");
        }
    };
    list(fev.root_category, {});
    if (paths.empty()) throw failure("The project has no category below master. Create one first: with an event directly in master the game has no sound at all.");
    auto most = [&](const std::vector<const FevEventGroup*>& in) {
        std::map<std::string, size_t> count;
        std::function<void(const FevEventGroup&)> look = [&](const FevEventGroup& g) {
            for (const auto& e : g.events) ++count[e.category];
            for (const auto& s : g.subgroups) look(s);
        };
        for (const auto* g : in) look(*g);
        const std::string* best = nullptr;
        for (const auto& p : paths)
            if (count.contains(p) && (!best || count[p] > count[*best])) best = &p;
        return best;
    };
    const auto groups = groupsOf(fev);
    for (const FevEventGroup* g = group; g;) {
        if (const auto* best = most({g})) return *best;
        const auto here = std::find_if(groups.begin(), groups.end(), [&](const GroupAt& x) { return &x.group() == g; });
        g = here == groups.end() ? nullptr : here->parent;
    }
    std::vector<const FevEventGroup*> all;
    for (const auto& g : fev.event_groups) all.push_back(&g);
    if (const auto* best = most(all)) return *best;
    const auto other = std::find_if(paths.begin(), paths.end(), [](const std::string& p) { return !sameText(p, "music"); });
    return other == paths.end() ? paths[0] : *other;
}

// What a copied event cannot keep.
void freshen(FevFile& fev, const FevEventGroup& around, FevEvent& e, Guids& guids) {
    guids.give(e);
    if (isMaster(fev, e.category)) e.category = categoryFor(fev, &around);
}
void freshen(FevFile& fev, FevEventGroup& g, Guids& guids) {
    for (auto& e : g.events) freshen(fev, g, e, guids);
    for (auto& s : g.subgroups) freshen(fev, s, guids);
}

std::vector<FevEventGroup>& groupsBelow(FevFile& fev, int parent) {
    return parent < 0 ? fev.event_groups : groupsOf(fev).at(size_t(parent)).group().subgroups;
}

template <class List> auto takeOut(List& list, size_t place) {
    auto x = std::move(list.at(place));
    list.erase(list.begin() + std::ptrdiff_t(place));
    return x;
}

constexpr int32_t kMoved = -2, kGone = -3;  // marks on names

// Largest first, so that taking one out moves none of those to come.
QList<int> fromTheEnd(QList<int> list) {
    std::sort(list.begin(), list.end(), std::greater<>());
    list.erase(std::unique(list.begin(), list.end()), list.end());
    return list;
}

QString few(const QStringList& list) { return list.mid(0, 5).join(", ") + (list.size() > 5 ? QString(" and %1 more").arg(list.size() - 5) : QString()); }

} // namespace

QString wrongName(const QString& name) {
    if (name.trimmed().isEmpty()) return "A name is needed.";
    if (name != name.trimmed()) return "A name cannot begin or end with a space.";
    for (const QChar c : name)
        // The game's names have nothing else, and FMOD compares their bytes.
        if (c.unicode() < 32 || c.unicode() > 126) return "Only letters without accents, digits and signs can be in a name.";
    if (name.contains('/') || name.contains('\\')) return "A name cannot have a slash in it: that separates the parts of a path.";
    return {};
}

// ── event groups and events ─────────────────────────────────────────────────

void createGroup(FmodDocument& doc, int parent, const QString& name) {
    need(wrongName(name));
    doc.edit("New group " + name, at(FmodPlace::Group, parent), [&](FevFile& fev) {
        auto& list = groupsBelow(fev, parent);
        needFree(list, name.toStdString(), "a group");
        FevEventGroup g;
        g.name = name.toStdString();
        list.push_back(std::move(g));
        return at(FmodPlace::Group, placeOf(fev, list.back()));
    });
}

void renameGroup(FmodDocument& doc, int group, const QString& name) {
    need(wrongName(name));
    const auto here = at(FmodPlace::Group, group);
    doc.edit("Rename group to " + name, here, [&](FevFile& fev) {
        const auto g = groupsOf(fev).at(size_t(group));
        needFree(*g.list, name.toStdString(), "a group", &g.group());
        g.group().name = name.toStdString();
        g.group().name_strr_index = -1;
        return here;
    });
}

void duplicateGroup(FmodDocument& doc, int group) {
    doc.edit("Duplicate group", at(FmodPlace::Group, group), [&](FevFile& fev) {
        const auto g = groupsOf(fev).at(size_t(group));
        FevEventGroup copy = g.group();
        copy.name = copyName(copy.name, [&](const std::string& n) { return taken(*g.list, n); });
        copy.name_strr_index = -1;
        auto& now = *g.list->insert(g.list->begin() + std::ptrdiff_t(g.place) + 1, std::move(copy));
        Guids guids(doc, fev);
        freshen(fev, now, guids);
        return at(FmodPlace::Group, placeOf(fev, now));
    });
}

void moveGroup(FmodDocument& doc, int group, int parent) {
    doc.edit("Move group", at(FmodPlace::Group, group), [&](FevFile& fev) {
        const auto g = groupsOf(fev).at(size_t(group));
        if (parent >= 0) {
            FevEventGroup* to = &groupsOf(fev).at(size_t(parent)).group();
            std::function<bool(FevEventGroup&)> inside = [&](FevEventGroup& x) {
                return &x == to || std::any_of(x.subgroups.begin(), x.subgroups.end(), inside);
            };
            if (inside(g.group())) throw failure("A group cannot be moved into itself.");
        }
        auto& list = groupsBelow(fev, parent);
        needFree(list, g.group().name, "a group", &g.group());
        // Marked, as taking it out moves other groups in memory.
        FevEventGroup moved = g.group();
        const int32_t index = moved.name_strr_index;
        moved.name_strr_index = kMoved;
        g.group().name_strr_index = kGone;
        list.push_back(std::move(moved));
        auto marked = [&](int32_t mark) {
            const auto all = groupsOf(fev);
            return *std::find_if(all.begin(), all.end(), [&](const GroupAt& x) { return x.group().name_strr_index == mark; });
        };
        const auto gone = marked(kGone);
        takeOut(*gone.list, gone.place);
        FevEventGroup& now = marked(kMoved).group();
        now.name_strr_index = index;
        return at(FmodPlace::Group, placeOf(fev, now));
    });
}

void deleteGroup(FmodDocument& doc, int group) {
    doc.edit("Delete group " + text(doc.group(group).name), at(FmodPlace::Group, group), [&](FevFile& fev) {
        const auto g = groupsOf(fev).at(size_t(group));
        const FevEventGroup* parent = g.parent;
        takeOut(*g.list, g.place);
        return parent ? at(FmodPlace::Group, placeOf(fev, *parent)) : at(FmodPlace::Nothing, 0);
    });
}

void createEvent(FmodDocument& doc, int group, const QString& name, int definition) {
    need(wrongName(name));
    doc.edit("New event " + name, at(FmodPlace::Group, group), [&](FevFile& fev) {
        auto& g = groupsOf(fev).at(size_t(group)).group();
        needFree(g.events, name.toStdString(), "an event");
        const std::string category = categoryFor(fev, &g);
        g.events.push_back(definition < 0 ? fev_new_event(name.toStdString(), fev.version)
                                          : fev_new_simple_event(name.toStdString(), uint16_t(definition), fev.version));
        g.events.back().category = category;
        Guids(doc, fev).give(g.events.back());
        return atEvent(placeOf(fev, g.events.back()));
    });
}

void renameEvent(FmodDocument& doc, int event, const QString& name) {
    need(wrongName(name));
    doc.edit("Rename event to " + name, atEvent(event), [&](FevFile& fev) {
        const auto e = eventsOf(fev).at(size_t(event));
        needFree(e.group->events, name.toStdString(), "an event", &e.event());
        e.event().name = name.toStdString();
        e.event().name_strr_index = -1;
        return atEvent(event);
    });
}

void duplicateEvent(FmodDocument& doc, int event) {
    doc.edit("Duplicate event", atEvent(event), [&](FevFile& fev) {
        const auto e = eventsOf(fev).at(size_t(event));
        auto& list = e.group->events;
        FevEvent copy = e.event();
        copy.name = copyName(copy.name, [&](const std::string& n) { return taken(list, n); });
        copy.name_strr_index = -1;
        auto& now = *list.insert(list.begin() + std::ptrdiff_t(e.place) + 1, std::move(copy));
        Guids guids(doc, fev);
        freshen(fev, *e.group, now, guids);
        return atEvent(placeOf(fev, now));
    });
}

void moveEvents(FmodDocument& doc, const QList<int>& events, int group) {
    if (events.isEmpty()) return;
    doc.edit(events.size() == 1 ? QString("Move event") : QString("Move %1 events").arg(events.size()), atEvent(events[0]), [&](FevFile& fev) {
        const auto all = eventsOf(fev);
        auto& to = groupsOf(fev).at(size_t(group)).group();
        std::vector<FevEvent> moved;
        for (const int i : fromTheEnd(events)) {
            const auto e = all.at(size_t(i));
            if (e.group == &to) continue;
            moved.insert(moved.begin(), takeOut(e.group->events, e.place));
        }
        for (auto& e : moved) {
            needFree(to.events, e.name, "an event");
            to.events.push_back(std::move(e));
        }
        return moved.empty() ? atEvent(events[0]) : atEvent(placeOf(fev, to.events.back()));
    });
}

void deleteEvents(FmodDocument& doc, const QList<int>& events) {
    if (events.isEmpty()) return;
    const QString what = events.size() == 1 ? "event " + text(doc.event(events[0]).name) : QString("%1 events").arg(events.size());
    doc.edit("Delete " + what, atEvent(events[0]), [&](FevFile& fev) {
        const auto all = eventsOf(fev);
        FevEventGroup* group = all.at(size_t(events[0])).group;
        for (const int i : fromTheEnd(events)) takeOut(all.at(size_t(i)).group->events, all.at(size_t(i)).place);
        return at(FmodPlace::Group, placeOf(fev, *group));
    });
}

namespace {

// Where the effects of a layer begin.
std::vector<size_t> effectsOf(const FevLayer& l) {
    std::vector<size_t> first;
    for (size_t i = 0; i < l.effect_envelopes.size(); ++i)
        if (fev_effect_envelopes(l, i).front() == i) first.push_back(i);
    return first;
}

template <class List> void swapWith(List& list, int place, int by) { std::swap(list.at(size_t(place)), list.at(size_t(place + by))); }

} // namespace

bool canMoveBy(const FmodDocument& doc, const FmodPlace& p, const QString& kind, int effect, int by) {
    auto fits = [&](size_t n, size_t place) { return by < 0 ? place > 0 && place < n : place + 1 < n; };
    FevFile& fev = const_cast<FevFile&>(doc.fev());  // only looked at
    if (p.kind == FmodPlace::Reverb && p.index < 0) return false;
    if (kind == "layer") return fits(doc.event(p.index).layers.size(), size_t(p.part));
    if (kind == "parameter") return fits(doc.event(p.index).parameters.size(), size_t(p.part));
    if (kind == "sound") return fits(doc.event(p.index).layers.at(size_t(p.part)).sound_instances.size(), size_t(p.sound));
    if (kind == "effect") {
        const auto& l = doc.event(p.index).layers.at(size_t(p.part));
        const auto all = effectsOf(l);
        return fits(all.size(), size_t(std::find(all.begin(), all.end(), fev_effect_envelopes(l, size_t(effect)).front()) - all.begin()));
    }
    if (p.kind == FmodPlace::Definition && p.part >= 0) return fits(fev.sound_definitions.at(size_t(p.index)).waveforms.size(), size_t(p.part));
    if (p.kind == FmodPlace::Reverb) return fits(fev.reverb_definitions.size(), size_t(p.index));
    if (p.kind == FmodPlace::Event) {
        const auto e = eventsOf(fev).at(size_t(p.index));
        return fits(e.group->events.size(), e.place);
    }
    if (p.kind == FmodPlace::Group) {
        const auto g = groupsOf(fev).at(size_t(p.index));
        return fits(g.list->size(), g.place);
    }
    if (p.kind == FmodPlace::Category && p.index > 0) {
        const auto c = categoryIn(fev, p.index);
        return fits(c.parent->subcategories.size(), c.place);
    }
    return false;
}

void moveBy(FmodDocument& doc, const FmodPlace& p, const QString& kind, int effect, int by) {
    if (!canMoveBy(doc, p, kind, effect, by)) return;
    doc.edit(by < 0 ? "Move up" : "Move down", p, [&](FevFile& fev) -> FmodPlace {
        if (p.kind == FmodPlace::Event && !kind.isEmpty() && kind != "event") {
            FevEvent& e = eventIn(fev, p.index);
            if (kind == "layer") swapWith(e.layers, p.part, by);
            if (kind == "parameter") fev_move_parameter(e, size_t(p.part), size_t(p.part + by));
            if (kind == "sound") swapWith(e.layers.at(size_t(p.part)).sound_instances, p.sound, by);
            if (kind == "effect") {
                const auto& l = e.layers.at(size_t(p.part));
                const auto all = effectsOf(l);
                const auto mine = std::find(all.begin(), all.end(), fev_effect_envelopes(l, size_t(effect)).front()) - all.begin();
                auto taken = fev_take_effect(e, size_t(p.part), size_t(effect));
                const auto rest = effectsOf(l);
                const size_t before = size_t(mine + by);
                fev_insert_effect(e, size_t(p.part), before < rest.size() ? rest[before] : l.effect_envelopes.size(), std::move(taken));
            }
            fev_tidy_event(e);
            return p;
        }
        if (p.kind == FmodPlace::Reverb) {
            swapWith(fev.reverb_definitions, p.index, by);
            return at(p.kind, p.index + by);
        }
        if (p.kind == FmodPlace::Definition) {
            swapWith(fev.sound_definitions.at(size_t(p.index)).waveforms, p.part, by);
            return at(p.kind, p.index, p.part + by);
        }
        if (p.kind == FmodPlace::Event) {
            const auto e = eventsOf(fev).at(size_t(p.index));
            swapWith(e.group->events, int(e.place), by);
            return atEvent(p.index + by);
        }
        if (p.kind == FmodPlace::Group) {
            const auto g = groupsOf(fev).at(size_t(p.index));
            swapWith(*g.list, int(g.place), by);
            return at(p.kind, placeOf(fev, g.list->at(g.place + size_t(by))));
        }
        const auto c = categoryIn(fev, p.index);
        swapWith(c.parent->subcategories, int(c.place), by);
        return at(p.kind, placeOf(fev, c.parent->subcategories.at(c.place + size_t(by))));
    });
}

void setCategory(FmodDocument& doc, const QList<int>& events, int category) {
    if (category <= 0) throw failure("An event has to be in a category below master: with one directly in it the game has no sound at all.");
    const std::string path = doc.categoryPath(category).toStdString();
    doc.edit("Category " + doc.categoryPath(category), atEvent(events.value(0)), [&](FevFile& fev) {
        const auto all = eventsOf(fev);
        for (const int i : events) all.at(size_t(i)).event().category = path;
        return atEvent(events.value(0));
    });
}

void setUserProperties(FmodDocument& doc, const FmodPlace& place, const std::vector<FevUserProperty>& properties) {
    QSet<QString> names;
    for (const auto& p : properties) {
        need(wrongName(text(p.name)));
        if (names.contains(text(p.name))) throw failure("There are two user properties with the name " + text(p.name) + ".");
        names.insert(text(p.name));
    }
    doc.edit("User properties", place, [&](FevFile& fev) {
        if (place.kind == FmodPlace::Group) {
            groupsOf(fev).at(size_t(place.index)).group().user_properties = properties;
        } else {
            FevEvent& e = eventIn(fev, place.index);
            e.user_properties = properties;
            fev_tidy_event(e);  // a simple event has none
        }
        return place;
    });
}

// ── the parts of an event ───────────────────────────────────────────────────

namespace {

void editEvent(FmodDocument& doc, const QString& what, int event, const std::function<void(FevEvent&)>& change) {
    doc.edit(what, atEvent(event), [&](FevFile& fev) {
        FevEvent& e = eventIn(fev, event);
        change(e);
        fev_tidy_event(e);
        return atEvent(event);
    });
}

} // namespace

void createParameter(FmodDocument& doc, int event, const QString& name) {
    need(wrongName(name));
    editEvent(doc, "New parameter " + name, event, [&](FevEvent& e) {
        needFree(e.parameters, name.toStdString(), "a parameter");
        fev_insert_parameter(e, e.parameters.size(), fev_new_parameter(name.toStdString()));
    });
}

void renameParameter(FmodDocument& doc, int event, int parameter, const QString& name) {
    need(wrongName(name));
    editEvent(doc, "Rename parameter to " + name, event, [&](FevEvent& e) {
        auto& p = e.parameters.at(size_t(parameter));
        needFree(e.parameters, name.toStdString(), "a parameter", &p);
        p.name = name.toStdString();
        p.name_strr_index = -1;
    });
}

void makePrimary(FmodDocument& doc, int event, int parameter) {
    editEvent(doc, "Primary parameter", event, [&](FevEvent& e) { fev_set_primary(e, size_t(parameter)); });
}

void deleteParameter(FmodDocument& doc, int event, int parameter) {
    editEvent(doc, "Delete parameter " + text(doc.event(event).parameters.at(size_t(parameter)).name), event,
              [&](FevEvent& e) { fev_remove_parameter(e, size_t(parameter)); });
}

void createLayer(FmodDocument& doc, int event) {
    editEvent(doc, "New layer", event, [&](FevEvent& e) { fev_insert_layer(e, e.layers.size(), fev_new_layer(e)); });
}

void duplicateLayer(FmodDocument& doc, int event, int layer) {
    editEvent(doc, "Duplicate layer", event, [&](FevEvent& e) { fev_insert_layer(e, size_t(layer) + 1, FevLayer(e.layers.at(size_t(layer)))); });
}

void deleteLayer(FmodDocument& doc, int event, int layer) {
    if (doc.event(event).layers.size() < 2) throw failure("An event has at least one layer.");
    editEvent(doc, "Delete layer", event, [&](FevEvent& e) { fev_remove_layer(e, size_t(layer)); });
}

void setLayerParameter(FmodDocument& doc, int event, int layer, int parameter) {
    editEvent(doc, "Parameter of a layer", event, [&](FevEvent& e) { e.layers.at(size_t(layer)).control_parameter_index = int16_t(parameter); });
}

void createSound(FmodDocument& doc, int event, int layer, int definition) {
    editEvent(doc, "Add sound", event, [&](FevEvent& e) { e.layers.at(size_t(layer)).sound_instances.push_back(fev_new_sound(uint16_t(definition))); });
}

void duplicateSound(FmodDocument& doc, int event, int layer, int sound) {
    editEvent(doc, "Duplicate sound", event, [&](FevEvent& e) {
        auto& list = e.layers.at(size_t(layer)).sound_instances;
        const FevSoundInstance copy = list.at(size_t(sound));
        list.insert(list.begin() + sound + 1, copy);
    });
}

void moveSound(FmodDocument& doc, int event, int layer, int sound, int toLayer) {
    editEvent(doc, "Move sound", event, [&](FevEvent& e) {
        auto s = takeOut(e.layers.at(size_t(layer)).sound_instances, size_t(sound));
        e.layers.at(size_t(toLayer)).sound_instances.push_back(std::move(s));
    });
}

void setSoundDefinition(FmodDocument& doc, int event, int layer, int sound, int definition) {
    editEvent(doc, "Sound definition of a sound", event, [&](FevEvent& e) {
        e.layers.at(size_t(layer)).sound_instances.at(size_t(sound)).sound_definition_index = uint16_t(definition);
    });
}

void deleteSound(FmodDocument& doc, int event, int layer, int sound) {
    editEvent(doc, "Delete sound", event, [&](FevEvent& e) { takeOut(e.layers.at(size_t(layer)).sound_instances, size_t(sound)); });
}

QString wrongEffect(const FevEvent& e, int type) {
    const auto& t = fev_effect_types().at(size_t(type));
    const int now = e.threed_flags.mode_3d ? 3 : 2;
    return t.only && t.only != now ? QString("%1 is for events in %2D, and this one is in %3D.").arg(t.name).arg(t.only).arg(now) : QString();
}

void createEffect(FmodDocument& doc, int event, int layer, int type, int parameter) {
    need(wrongEffect(doc.event(event), type));
    const auto& t = fev_effect_types().at(size_t(type));
    editEvent(doc, QString("Add effect ") + t.name, event, [&](FevEvent& e) {
        const auto& all = e.layers.at(size_t(layer)).effect_envelopes;
        for (const auto& v : all)
            if (fev_effect_name(v, all) == t.name) throw failure(QString("The layer has the effect %1 already.").arg(t.name));
        fev_insert_effect(e, size_t(layer), all.size(), fev_new_effect(t, parameter));
    });
}

void deleteEffect(FmodDocument& doc, int event, int layer, int envelope) {
    editEvent(doc, "Delete effect", event, [&](FevEvent& e) { fev_take_effect(e, size_t(layer), size_t(envelope)); });
}

void setEffectParameter(FmodDocument& doc, int event, int layer, int envelope, int parameter) {
    editEvent(doc, "Parameter of an effect", event, [&](FevEvent& e) {
        for (const size_t i : fev_effect_envelopes(e.layers.at(size_t(layer)), size_t(envelope))) fev_set_effect_parameter(e, size_t(layer), i, parameter);
    });
}

void setEffectMuted(FmodDocument& doc, int event, int layer, int envelope, bool muted) {
    editEvent(doc, muted ? "Mute effect" : "Unmute effect", event, [&](FevEvent& e) {
        auto& l = e.layers.at(size_t(layer));
        for (const size_t i : fev_effect_envelopes(l, size_t(envelope))) {
            auto& flags = l.effect_envelopes[i].envelope_flags;
            flags = muted ? flags | 1u : flags & ~1u;
        }
    });
}

QString fixedCurve(const FmodDocument& doc, int event, int layer, int envelope) {
    const auto& all = doc.event(event).layers.at(size_t(layer)).effect_envelopes;
    const auto& v = all.at(size_t(envelope));
    if (!fev_effect_type(v, all)) return "FMOD 4.32 has no such effect, so its values are only shown.";
    if (!fev_effect_curve(v, all)) return "FMOD Designer has no such curve for this effect, so its values are only shown.";
    return {};
}

void setCurve(FmodDocument& doc, int event, int layer, int envelope, const std::vector<FevEffectEnvelopePoint>& points) {
    need(fixedCurve(doc, event, layer, envelope));
    if (points.empty()) throw failure("A curve has at least one point.");
    // The files' curves all begin at the left end, and Designer's first point only moves up and down.
    if (points.front().position != 0) throw failure("A curve begins at 0.");
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        if (!(p.position >= 0 && p.position <= 1 && p.value >= 0 && p.value <= 1)) throw failure("Positions and values are between 0 and 1.");
        if (i && p.position < points[i - 1].position) throw failure("The points have to be in the order of their positions.");
    }
    editEvent(doc, "Effect curve", event, [&](FevEvent& e) {
        auto& v = e.layers.at(size_t(layer)).effect_envelopes.at(size_t(envelope));
        v.points = points;
        v.point_indices.clear();
    });
}

void setCurveScale(FmodDocument& doc, int event, int layer, int envelope, bool octaves) {
    const auto& all = doc.event(event).layers.at(size_t(layer)).effect_envelopes;
    const auto* curve = fev_effect_curve(all.at(size_t(envelope)), all);
    if (!curve || !curve->octaves) throw failure("This curve can only go evenly.");
    editEvent(doc, octaves ? "Curve by octaves" : "Even curve", event, [&](FevEvent& e) {
        auto& v = e.layers.at(size_t(layer)).effect_envelopes.at(size_t(envelope));
        v.enabled = octaves ? 1 : 0;
    });
}

// ── sound definitions ───────────────────────────────────────────────────────

namespace {

QString folderOf(const QString& path) { return path.left(path.lastIndexOf('/') + 1); }

QString wrongPath(const QString& path) {
    if (!path.startsWith('/')) return "The path of a sound definition begins with a slash.";
    for (const QString& part : path.mid(1).split('/'))
        if (const QString wrong = wrongName(part); !wrong.isEmpty()) return wrong;
    return {};
}

int definitionPlace(const FevFile& fev, const std::string& name) {
    for (size_t i = 0; i < fev.sound_definitions.size(); ++i)
        if (fev.sound_definitions[i].name == name) return int(i);
    return 0;
}

// A few of the client's projects have two with one name; more are not added.
void renameThem(FevFile& fev, const std::map<size_t, std::string>& names) {
    std::map<QString, int> now, were;
    for (size_t i = 0; i < fev.sound_definitions.size(); ++i) {
        const auto it = names.find(i);
        ++were[text(fev.sound_definitions[i].name).toLower()];
        ++now[text(it == names.end() ? fev.sound_definitions[i].name : it->second).toLower()];
    }
    for (const auto& [i, name] : names)
        if (const QString key = text(name).toLower(); now[key] > 1 && now[key] > were[key]) throw failure("There is already a sound definition " + text(name) + ".");
    fev_rename_definitions(fev, names);
    for (auto& d : fev.sound_definitions)
        for (const auto& [i, name] : names)
            if (d.name == name) d.name_strr_index = -1;
}

} // namespace

void createDefinition(FmodDocument& doc, const QString& path, const std::vector<FevWaveform>& waveforms) {
    need(wrongPath(path));
    doc.edit("New sound definition " + path, {}, [&](FevFile& fev) {
        FevSoundDefinition d;
        d.name = path.toStdString();
        d.waveforms = waveforms;
        needFree(fev.sound_definitions, d.name, "a sound definition");
        return at(FmodPlace::Definition, int(fev_insert_definition(fev, std::move(d), fev_new_definition_config(fev.version))));
    });
}

void renameDefinition(FmodDocument& doc, int definition, const QString& path) {
    need(wrongPath(path));
    doc.edit("Rename sound definition to " + path, at(FmodPlace::Definition, definition), [&](FevFile& fev) {
        renameThem(fev, {{size_t(definition), path.toStdString()}});
        return at(FmodPlace::Definition, definitionPlace(fev, path.toStdString()));
    });
}

void duplicateDefinition(FmodDocument& doc, int definition) {
    doc.edit("Duplicate sound definition", at(FmodPlace::Definition, definition), [&](FevFile& fev) {
        FevSoundDefinition d = fev.sound_definitions.at(size_t(definition));
        const auto config = fev.sound_definition_configs.at(d.config_index);
        d.name = copyName(d.name, [&](const std::string& n) { return taken(fev.sound_definitions, n); });
        d.name_strr_index = -1;
        return at(FmodPlace::Definition, int(fev_insert_definition(fev, std::move(d), config)));
    });
}

void moveDefinitions(FmodDocument& doc, const QList<int>& definitions, const QString& folder) {
    if (definitions.isEmpty()) return;
    if (folder != "/") need(wrongPath(folder.endsWith('/') ? folder.chopped(1) : folder));
    std::map<size_t, std::string> names;
    for (const int i : definitions) {
        const QString was = text(doc.fev().sound_definitions.at(size_t(i)).name);
        names[size_t(i)] = ((folder.endsWith('/') ? folder : folder + "/") + was.mid(was.lastIndexOf('/') + 1)).toStdString();
    }
    doc.edit("Move sound definition", at(FmodPlace::Definition, definitions[0]), [&](FevFile& fev) {
        renameThem(fev, names);
        return at(FmodPlace::Definition, definitionPlace(fev, names.at(size_t(definitions[0]))));
    });
}

QList<int> definitionsIn(const FmodDocument& doc, const QString& folder) {
    QList<int> all;
    for (size_t i = 0; i < doc.fev().sound_definitions.size(); ++i)
        if (text(doc.fev().sound_definitions[i].name).startsWith(folder)) all << int(i);
    return all;
}

void renameFolder(FmodDocument& doc, const QString& from, const QString& to) {
    if (to != "/") need(wrongPath(to.chopped(1)));
    if (to.startsWith(from) && to != from) throw failure("A folder cannot be moved into itself.");
    std::map<size_t, std::string> names;
    const auto all = definitionsIn(doc, from);
    for (const int i : all) names[size_t(i)] = (to + text(doc.fev().sound_definitions[size_t(i)].name).mid(from.size())).toStdString();
    if (names.empty() || from == to) return;
    doc.edit("Rename folder to " + to, at(FmodPlace::Definition, all[0]), [&](FevFile& fev) {
        renameThem(fev, names);
        return at(FmodPlace::Definition, definitionPlace(fev, names.begin()->second));
    });
}

void deleteDefinitions(FmodDocument& doc, const QList<int>& definitions) {
    if (definitions.isEmpty()) return;
    const QString what = definitions.size() == 1 ? "sound definition " + text(doc.fev().sound_definitions.at(size_t(definitions[0])).name)
                                                 : QString("%1 sound definitions").arg(definitions.size());
    doc.edit("Delete " + what, at(FmodPlace::Definition, definitions[0]), [&](FevFile& fev) {
        for (const int i : fromTheEnd(definitions)) fev_remove_definition(fev, size_t(i));
        return FmodPlace{};
    });
}

QStringList definitionUsers(const FmodDocument& doc, const QList<int>& definitions) {
    QStringList users;
    for (size_t i = 0; i < doc.eventCount(); ++i) {
        bool plays = false;
        for (const auto& l : doc.event(int(i)).layers)
            for (const auto& s : l.sound_instances) plays |= definitions.contains(int(s.sound_definition_index));
        if (plays) users << "Event " + doc.eventPath(int(i));
    }
    return users;
}

FevWaveform waveformFor(FmodDocument& doc, const std::string& bank, uint32_t sample) {
    const auto& header = doc.banks().header(bank).samples.at(sample);
    // As another one that plays it says; else from the bank.
    for (const auto& d : doc.fev().sound_definitions)
        for (const auto& w : d.waveforms)
            if (const auto* t = std::get_if<FevWavetableParams>(&w.params);
                t && t->bank_sample_index == sample && sameText(t->bank_name, bank) && fsb_sample_built_from(header, t->filename)) {
                FevWaveform copy = w;
                copy.weight = fev_new_silence().weight;
                return copy;
            }
    std::string name = bank;
    for (const auto& b : doc.fev().banks)
        if (sameText(b.name, bank)) name = b.name;
    std::vector<std::string> names;
    for (const auto& s : doc.banks().header(bank).samples) names.push_back(s.name);
    const auto sources = fev_bank_sources(doc.fev(), bank, names);
    return fev_new_waveform(sources[sample].empty() ? header.name : sources[sample], name, sample,
                            header.default_freq ? uint32_t(uint64_t(header.length_samples) * 1000 / uint32_t(header.default_freq)) : 0);
}

namespace {

void addWaveform(FmodDocument& doc, int definition, const FevWaveform& w, const QString& what) {
    doc.edit(what, at(FmodPlace::Definition, definition), [&](FevFile& fev) {
        auto& list = fev.sound_definitions.at(size_t(definition)).waveforms;
        list.push_back(w);
        return at(FmodPlace::Definition, definition, int(list.size()) - 1);
    });
}

} // namespace

void createWaveform(FmodDocument& doc, int definition, const std::string& bank, uint32_t sample) {
    addWaveform(doc, definition, waveformFor(doc, bank, sample), "Add waveform");
}

void createSilence(FmodDocument& doc, int definition) { addWaveform(doc, definition, fev_new_silence(), "Add silence"); }

void createOscillator(FmodDocument& doc, int definition, FevOscillatorType shape, double hertz) {
    addWaveform(doc, definition, fev_new_oscillator(shape, float(hertz)), "Add oscillator");
}

void createProgrammerSound(FmodDocument& doc, int definition) { addWaveform(doc, definition, fev_new_programmer_sound(), "Add programmer sound"); }

void deleteWaveform(FmodDocument& doc, int definition, int waveform) {
    doc.edit("Delete waveform", at(FmodPlace::Definition, definition, waveform), [&](FevFile& fev) {
        takeOut(fev.sound_definitions.at(size_t(definition)).waveforms, size_t(waveform));
        return at(FmodPlace::Definition, definition);
    });
}

// ── reverb definitions ──────────────────────────────────────────────────────

void createReverb(FmodDocument& doc, const QString& name, int preset) {
    need(wrongName(name));
    doc.edit("New reverb definition " + name, {}, [&](FevFile& fev) {
        auto r = fev_new_reverb(name.toStdString(), fev_reverb_presets().at(size_t(preset)));
        needFree(fev.reverb_definitions, r.name, "a reverb definition");
        fev.reverb_definitions.push_back(std::move(r));
        return at(FmodPlace::Reverb, int(fev.reverb_definitions.size()) - 1);
    });
}

void renameReverb(FmodDocument& doc, int reverb, const QString& name) {
    need(wrongName(name));
    const auto here = at(FmodPlace::Reverb, reverb);
    doc.edit("Rename reverb definition to " + name, here, [&](FevFile& fev) {
        auto& r = fev.reverb_definitions.at(size_t(reverb));
        needFree(fev.reverb_definitions, name.toStdString(), "a reverb definition", &r);
        r.name = name.toStdString();
        return here;
    });
}

void duplicateReverb(FmodDocument& doc, int reverb) {
    doc.edit("Duplicate reverb definition", at(FmodPlace::Reverb, reverb), [&](FevFile& fev) {
        auto& all = fev.reverb_definitions;
        auto r = all.at(size_t(reverb));
        r.name = copyName(r.name, [&](const std::string& n) { return taken(all, n); });
        all.insert(all.begin() + reverb + 1, std::move(r));
        return at(FmodPlace::Reverb, reverb + 1);
    });
}

void setReverbPreset(FmodDocument& doc, int reverb, int preset) {
    const auto here = at(FmodPlace::Reverb, reverb);
    const auto& p = fev_reverb_presets().at(size_t(preset));
    doc.edit("Reverb preset " + text(p.name), here, [&](FevFile& fev) {
        auto& r = fev.reverb_definitions.at(size_t(reverb));
        r = fev_new_reverb(r.name, p);
        return here;
    });
}

void deleteReverb(FmodDocument& doc, int reverb) {
    doc.edit("Delete reverb definition", at(FmodPlace::Reverb, reverb), [&](FevFile& fev) {
        takeOut(fev.reverb_definitions, size_t(reverb));
        return FmodPlace{};
    });
}

// ── categories ──────────────────────────────────────────────────────────────

bool isFixedCategory(const FmodDocument& doc, int category) { return category == 0 || doc.categoryPath(category).compare("music", Qt::CaseInsensitive) == 0; }

QStringList categoryUsers(const FmodDocument& doc, int category) {
    const QString path = doc.categoryPath(category);
    QStringList users;
    for (size_t i = 0; i < doc.eventCount(); ++i)
        if (const QString c = text(doc.event(int(i)).category); c == path || (category && c.startsWith(path + "/"))) users << "Event " + doc.eventPath(int(i));
    return users;
}

namespace {
// Events name their category by its path, and this one's would be that of the first.
void needOther(const FevFile& fev, bool atTop, const QString& name) {
    if (atTop && sameText(name.toStdString(), fev.root_category.name)) throw failure("The first category has this name.");
}
} // namespace

QList<int> eventCategories(const FmodDocument& doc, int but) {
    QList<int> all;
    const QString gone = but > 0 ? doc.categoryPath(but) : QString();
    for (int i = 1; i < int(doc.categoryCount()); ++i)
        if (gone.isEmpty() || (doc.categoryPath(i) != gone && !doc.categoryPath(i).startsWith(gone + "/"))) all << i;
    return all;
}

int usualCategory(const FmodDocument& doc, const QList<int>& of) {
    QMap<QString, int> count;
    for (size_t i = 0; i < doc.eventCount(); ++i) ++count[text(doc.event(int(i)).category)];
    int best = -1;
    for (const int i : of)
        if (best < 0 || count.value(doc.categoryPath(i)) > count.value(doc.categoryPath(best))) best = i;
    return best;
}

bool inMaster(const FmodDocument& doc, int event) { return isMaster(doc.fev(), doc.event(event).category); }

void createCategory(FmodDocument& doc, int parent, const QString& name) {
    need(wrongName(name));
    doc.edit("New category " + name, at(FmodPlace::Category, parent), [&](FevFile& fev) {
        auto& list = categoryOf(fev, parent).subcategories;
        needOther(fev, &list == &fev.root_category.subcategories, name);
        needFree(list, name.toStdString(), "a category");
        list.push_back(fev_new_category(name.toStdString()));
        return at(FmodPlace::Category, placeOf(fev, list.back()));
    });
}

void renameCategory(FmodDocument& doc, int category, const QString& name) {
    need(wrongName(name));
    if (isFixedCategory(doc, category)) throw failure("The categories master and music cannot be renamed.");
    const std::string from = doc.categoryPath(category).toStdString();
    const std::string to = (doc.categoryPath(category).contains('/') ? doc.categoryPath(category).section('/', 0, -2) + "/" : QString()).toStdString() + name.toStdString();
    doc.edit("Rename category to " + name, at(FmodPlace::Category, category), [&](FevFile& fev) {
        const auto c = categoryIn(fev, category);
        needFree(c.parent->subcategories, name.toStdString(), "a category", &c.category());
        needOther(fev, c.parent == &fev.root_category, name);
        c.category().name = name.toStdString();
        fev_replace_category(fev, from, to);
        return at(FmodPlace::Category, category);
    });
}

void deleteCategory(FmodDocument& doc, int category, int to) {
    if (isFixedCategory(doc, category)) throw failure("The categories master and music cannot be deleted.");
    const QString path = doc.categoryPath(category);
    if (to >= 0 && !eventCategories(doc, category).contains(to)) throw failure("Its events cannot get this category.");
    const std::string next = to >= 0 ? doc.categoryPath(to).toStdString() : path.contains('/') ? path.section('/', 0, -2).toStdString() : std::string();
    if (next.empty() && !categoryUsers(doc, category).isEmpty()) throw failure("Its events need another category than master.");
    doc.edit("Delete category " + path, at(FmodPlace::Category, category), [&](FevFile& fev) {
        for (const auto& e : eventsOf(fev))
            if (const QString c = text(e.event().category); c == path || c.startsWith(path + "/")) e.event().category = next;
        const auto c = categoryIn(fev, category);
        takeOut(c.parent->subcategories, c.place);
        return c.parent == &fev.root_category ? at(FmodPlace::Category, 0) : at(FmodPlace::Category, placeOf(fev, *c.parent));
    });
}

// ── banks and samples ───────────────────────────────────────────────────────

namespace {

std::vector<std::string> sourcesOf(FmodDocument& doc, const FevFile& fev, const std::string& bank) {
    std::vector<std::string> names;
    for (const auto& s : doc.banks().header(bank).samples) names.push_back(s.name);
    auto sources = fev_bank_sources(fev, bank, names);
    // A new one that nothing plays yet.
    for (uint32_t i = 0; i < sources.size(); ++i)
        if (sources[i].empty())
            if (const auto s = doc.banks().addedSource(bank, i); !s.empty()) sources[i] = s;
    return sources;
}

std::string normal(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

// Beside most of the bank's others.
std::string usualFolder(const std::vector<std::string>& sources) {
    std::map<std::string, int> count;
    for (const auto& s : sources)
        if (!s.empty()) ++count[s.substr(0, s.find_last_of("/\\") + 1)];
    const auto most = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return most == count.end() ? std::string() : most->first;
}

// Designer's checksum is made of the samples' files, as far as the project names them.
void newChecksum(FmodDocument& doc, FevFile& fev, const std::string& bank, std::vector<std::string> sources) {
    const auto& samples = doc.banks().header(bank).samples;
    for (size_t i = 0; i < sources.size(); ++i)
        if (sources[i].empty()) sources[i] = samples.at(i).name;
    fev_set_bank_checksum(fev, bank, fsb_bank_checksum(sources));
}

void needOwnBank(const FmodDocument& doc, const std::string& bank) {
    if (const auto others = projectsWithBank(doc, bank); !others.isEmpty())
        throw failure("Another project in the folder plays sounds of this bank by their numbers, which would change: " + others.join(", ") + ".");
}

SoundAddition plan(SoundAddition a, const std::vector<FsbSampleHeader>& samples, const std::vector<std::string>& sources, const QString& file, const QString& shownName) {
    a.file = shownName.isEmpty() ? QFileInfo(file).fileName() : shownName;
    a.source = (a.newBank ? a.source : usualFolder(sources)) + a.file.toStdString();
    need(wrongName(a.file));
    a.name = text(fsb_sample_name(a.source).substr(0, 29));
    for (size_t i = 0; i < samples.size(); ++i)
        if (sameText(samples[i].name, a.name.toStdString()) || (!sources[i].empty() && sameText(normal(sources[i]), normal(a.source))))
            throw failure("The bank has a sound with the name " + a.name + " already.");
    auto plays = [&](const FsbSound& s) {
        auto all = samples;
        all.push_back(fsb_new_sample(a.source, s));
        return fsb_mix_plays(all);
    };
    a.sound = soundFor(file, a.file, plays, a.notes);
    a.wholeBank = !plays(a.sound);
    for (const auto& s : samples) {
        a.bankBefore += s.compressed_size;
        a.bankAfter += a.wholeBank ? uint64_t(s.length_samples) * s.num_channels * 2 : s.compressed_size;
    }
    a.bankAfter += a.sound.audio.size();
    if (a.wholeBank && a.bankAfter > (1u << 30)) throw failure("The whole bank would become 16-bit PCM, and larger than 1 GB. An .mp3 or .mp2 file with a constant bitrate goes in as it is.");
    return a;
}

} // namespace

QStringList projectsWithBank(const FmodDocument& doc, const std::string& bank) {
    QStringList others;
    if (doc.path().isEmpty()) return others;
    const QFileInfo me(doc.path());
    for (const QFileInfo& f : QDir(me.absolutePath()).entryInfoList({"*.fev"}, QDir::Files)) {
        // The copy that saving made has the same banks, and nobody plays it.
        if (f.absoluteFilePath() == me.absoluteFilePath() || f.fileName().contains(".before-edits.")) continue;
        try {
            const QByteArray d = readFile(f.filePath());
            for (const auto& b : fev_parse({reinterpret_cast<const uint8_t*>(d.constData()), size_t(d.size())}).banks)
                if (sameText(b.name, bank)) others << f.fileName();
        } catch (const std::exception&) {
            // Not a project that anything could play.
        }
    }
    return others;
}

SoundAddition planAddition(FmodDocument& doc, const std::string& bank, const QString& file, const QString& shownName) {
    SoundAddition a;
    a.bank = bank;
    needOwnBank(doc, bank);
    const auto samples = doc.banks().header(bank).samples;
    return plan(std::move(a), samples, sourcesOf(doc, doc.fev(), bank), file, shownName);
}

SoundAddition planBank(FmodDocument& doc, const QString& name, FevBankLoadMode mode, const QString& file, const QString& shownName) {
    need(wrongName(name));
    SoundAddition a;
    a.bank = name.toStdString();
    a.newBank = true;
    a.mode = mode;
    needFree(doc.fev().banks, a.bank, "a bank");
    if (!doc.banks().isNew(a.bank) && !doc.banks().file(a.bank).isEmpty()) throw failure("There is a file " + name + ".fsb beside the project already.");
    std::vector<std::string> sources;
    for (const auto& d : doc.fev().sound_definitions)
        for (const auto& w : d.waveforms)
            if (const auto* t = std::get_if<FevWavetableParams>(&w.params)) sources.push_back(t->filename);
    a.source = usualFolder(sources);
    return plan(std::move(a), {}, {}, file, shownName);
}

void addSound(FmodDocument& doc, const SoundAddition& a, const QString& definition) {
    if (!definition.isEmpty()) need(wrongPath(definition));
    const auto pcm = a.wholeBank ? doc.asPcm(a.bank) : FmodDocument::Samples{};
    if (a.newBank) doc.banks().create(a.bank);
    doc.edit((a.newBank ? "New bank " + text(a.bank) : "Add sound " + a.name), {}, [&](FevFile& fev) {
        if (a.newBank) fev.banks.push_back(fev_new_bank(a.bank, a.mode, fev));
        auto sources = sourcesOf(doc, fev, a.bank);
        const auto place = uint32_t(fev_sample_place(sources, a.source));
        doc.banks().insertSample(a.bank, place, {fsb_new_sample(a.source, a.sound), std::make_shared<const std::vector<uint8_t>>(a.sound.audio), false, a.source});
        fev_sample_inserted(fev, a.bank, place);
        sources.insert(sources.begin() + place, a.source);
        newChecksum(doc, fev, a.bank, sources);
        if (definition.isEmpty()) return at(FmodPlace::Bank, 0);
        FevSoundDefinition d;
        d.name = definition.toStdString();
        needFree(fev.sound_definitions, d.name, "a sound definition");
        std::string bank = a.bank;
        for (const auto& b : fev.banks)
            if (sameText(b.name, bank)) bank = b.name;
        d.waveforms.push_back(fev_new_waveform(a.source, bank, place, uint32_t(uint64_t(a.sound.frames) * 1000 / a.sound.rate)));
        return at(FmodPlace::Definition, int(fev_insert_definition(fev, std::move(d), fev_new_definition_config(fev.version))));
    }, pcm);
}

void deleteSample(FmodDocument& doc, const std::string& bank, uint32_t sample) {
    needOwnBank(doc, bank);
    const auto& samples = doc.banks().header(bank).samples;
    const QString name = text(samples.at(sample).name);
    if (const auto users = doc.users(bank, sample); !users.isEmpty())
        throw failure(name + " is still used by " + few(users) + ".");
    if (samples.size() < 2) throw failure("A bank has at least one sound. The whole bank can be deleted instead.");
    doc.edit("Delete sound " + name, {}, [&](FevFile& fev) {
        auto sources = sourcesOf(doc, fev, bank);
        sources.erase(sources.begin() + sample);
        doc.banks().removeSample(bank, sample);
        fev_sample_removed(fev, bank, sample);
        newChecksum(doc, fev, bank, sources);
        return FmodPlace{};
    });
}

void deleteBank(FmodDocument& doc, const std::string& bank) {
    QStringList users;
    for (const auto& d : doc.fev().sound_definitions)
        for (const auto& w : d.waveforms)
            if (const auto* t = std::get_if<FevWavetableParams>(&w.params); t && sameText(t->bank_name, bank) && !users.contains(text(d.name))) users << text(d.name);
    for (const auto& s : doc.music().segments)
        for (const auto& f : s.samples)
            if (sameText(f.bank_name, bank) && !users.contains("the music")) users << "the music";
    if (!users.isEmpty()) throw failure("The bank is still used by " + few(users) + ".");
    doc.edit("Delete bank " + text(bank), {}, [&](FevFile& fev) {
        std::erase_if(fev.banks, [&](const FevBank& b) { return sameText(b.name, bank); });
        return FmodPlace{};
    });
}

} // namespace audio_editor
