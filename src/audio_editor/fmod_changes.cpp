#include "fmod_changes.h"

#include "event_plan.h"

#include "fmod/diff/fmod_diff.h"

#include <QHash>

#include <algorithm>
#include <functional>
#include <map>

namespace audio_editor {

using namespace lu::assets;

namespace {

QString text(const std::string& s) { return QString::fromStdString(s); }
QString lastPart(const QString& path) { return path.mid(path.lastIndexOf('/') + 1); }
QString around(const QString& path) { return path.left(std::max<qsizetype>(0, path.lastIndexOf('/'))); }

// All objects of a kind, with their paths, in the order of the file.
template <class T> struct Item {
    T* object;
    QString path;
    int parent = -1;
};

struct Objects {
    std::vector<Item<FevEventGroup>> groups;
    std::vector<Item<FevEvent>> events;  // parent: the group
    std::vector<Item<FevEventCategory>> categories;

    explicit Objects(FevFile& fev) {
        std::function<void(std::vector<FevEventGroup>&, const QString&, int)> group = [&](auto& list, const QString& path, int parent) {
            for (auto& g : list) {
                const int me = int(groups.size());
                groups.push_back({&g, path + text(g.name), parent});
                for (auto& e : g.events) events.push_back({&e, path + text(g.name) + "/" + text(e.name), me});
                group(g.subgroups, path + text(g.name) + "/", me);
            }
        };
        group(fev.event_groups, {}, -1);
        std::function<void(FevEventCategory&, const QString&, int)> category = [&](auto& c, const QString& path, int parent) {
            const int me = int(categories.size());
            categories.push_back({&c, path, parent});
            for (auto& s : c.subcategories) category(s, parent < 0 ? text(s.name) : path + "/" + text(s.name), me);
        };
        category(fev.root_category, text(fev.root_category.name), -1);
    }
};

// For each object after, the one before that it was; -1: new.
using Match = std::vector<int>;

// Objects with the same key; several with one key in turn. An empty key matches nothing.
template <class A, class Key> void matchBy(Match& now, std::vector<bool>& used, const std::vector<A>& before, const std::vector<A>& after, const Key& key) {
    std::map<QString, std::vector<int>> were;
    for (size_t i = 0; i < before.size(); ++i)
        if (const QString k = used[i] ? QString() : key(before[i]); !k.isEmpty()) were[k].push_back(int(i));
    for (size_t i = 0; i < after.size(); ++i) {
        if (now[i] >= 0) continue;
        const auto it = were.find(key(after[i]));
        if (it == were.end() || it->second.empty()) continue;
        now[i] = it->second.front();
        used[size_t(now[i])] = true;
        it->second.erase(it->second.begin());
    }
}

QString guid(const FevEvent& e) { return QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(e.guid), sizeof e.guid).toHex()); }

// An object's settings and parts in one text, without its name and what follows from the rest of the event.
QString contents(const FmodNode& n) {
    QString all;
    for (const auto& f : n.fields)
        if (f.name != "parent effect" && f.name != "fade in length" && f.name != "fade out length" && !(n.kind == "layer" && f.name == "flags")) all += text(f.name) + "=" + text(f.value) + ";";
    for (const auto& c : n.children) all += "{" + text(c.kind) + " " + (c.kind == "effect" ? QString() : text(c.name)) + ":" + contents(c) + "}";
    return all;
}

// Whether those that both have come in another order.
bool reordered(const std::vector<int>& places) { return !std::is_sorted(places.begin(), places.end()); }

// The pairs of the longest list that both have in the same order.
std::vector<std::pair<size_t, size_t>> inCommon(const std::vector<QString>& a, const std::vector<QString>& b) {
    std::vector<std::vector<int>> longest(a.size() + 1, std::vector<int>(b.size() + 1));
    for (size_t i = a.size(); i-- > 0;)
        for (size_t k = b.size(); k-- > 0;)
            longest[i][k] = a[i] == b[k] ? longest[i + 1][k + 1] + 1 : std::max(longest[i + 1][k], longest[i][k + 1]);
    std::vector<std::pair<size_t, size_t>> pairs;
    for (size_t i = 0, k = 0; i < a.size() && k < b.size();) {
        if (a[i] == b[k]) pairs.emplace_back(i++, k++);
        else if (longest[i + 1][k] >= longest[i][k + 1]) ++i;
        else ++k;
    }
    return pairs;
}

const FmodField* fieldOf(const FmodNode& n, const char* name) {
    for (const auto& f : n.fields)
        if (f.name == name) return &f;
    return nullptr;
}

// Layers and effects have only their number for a name, and a parameter may have another name: gives the parts of
// an event before the names they have now, so that each is compared with itself.
void alignParts(FmodNode& before, const FmodNode& after, const std::string& kind, const QString& event, QList<ObjectChange>& out) {
    std::vector<FmodNode> a;
    std::vector<const FmodNode*> b;
    for (const auto& c : before.children) if (c.kind == kind) a.push_back(c);
    for (const auto& c : after.children) if (c.kind == kind) b.push_back(&c);
    Match now(b.size(), -1);
    std::vector<bool> used(a.size());
    auto take = [&](const std::function<bool(const FmodNode&, const FmodNode&)>& same) {
        for (size_t i = 0; i < b.size(); ++i)
            for (size_t k = 0; now[i] < 0 && k < a.size(); ++k)
                if (!used[k] && same(a[k], *b[i])) {
                    now[i] = int(k);
                    used[k] = true;
                }
    };
    const bool numbered = kind != "parameter";
    // Of a pair of curves, the second belongs to the first.
    const auto second = [](const FmodNode& n) { const auto* p = fieldOf(n, "parent effect"); return p && p->value != "-1"; };
    const auto nameOf = [&](const FmodNode& n) {
        // An effect with several curves comes and goes as one.
        return kind == "effect" ? text(n.name).section(": ", 0, 0) : text(n.name);
    };
    if (numbered) {
        // Unchanged, in the same order; unchanged elsewhere; changed in place; then the rest in turn.
        std::vector<QString> ca, cb;
        for (const auto& n : a) ca.push_back(contents(n));
        for (const auto* n : b) cb.push_back(contents(*n));
        for (const auto& [k, i] : inCommon(ca, cb)) { now[i] = int(k); used[k] = true; }
        take([](const auto& x, const auto& y) { return contents(x) == contents(y); });
        take([](const auto& x, const auto& y) { return x.key == y.key; });
    } else {
        take([](const auto& x, const auto& y) { return x.key == y.key; });
        take([](const auto& x, const auto& y) { return contents(x) == contents(y); });
    }
    if (a.size() == b.size()) take([](const auto&, const auto&) { return true; });

    const QString what = text(kind);
    std::vector<FmodNode> list;
    std::vector<int> order;
    for (size_t i = 0; i < b.size(); ++i) {
        if (now[i] < 0) {
            if (!second(*b[i])) out.append({ObjectChange::Created, what, event + " / " + what + " " + nameOf(*b[i]), {}, {}});
            list.push_back(*b[i]);
            continue;
        }
        FmodNode n = a[size_t(now[i])];
        order.push_back(now[i]);
        if (!numbered && n.name != b[i]->name)
            out.append({ObjectChange::Renamed, what, event + " / " + what + " " + text(b[i]->name), text(n.name), text(b[i]->name)});
        n.name = b[i]->name;
        n.key = b[i]->key;
        list.push_back(std::move(n));
    }
    for (size_t k = 0; k < a.size(); ++k)
        if (!used[k] && !second(a[k])) out.append({ObjectChange::Deleted, what, event + " / " + what + " " + nameOf(a[k]), {}, {}});
    if (reordered(order)) out.append({ObjectChange::Moved, what, event, {}, "another order of its " + what + "s"});
    // In their places among the others.
    std::vector<FmodNode> children;
    bool done = false;
    for (auto& c : before.children) {
        if (c.kind != kind) { children.push_back(std::move(c)); continue; }
        if (!done) children.insert(children.end(), list.begin(), list.end());
        done = true;
    }
    if (!done) children.insert(children.end(), list.begin(), list.end());
    before.children = std::move(children);
}

// "event group A / event group B / event C / layer 1" as "A/B/C / layer 1".
QString shortPath(const QString& path) {
    QStringList parts = path.split(" / ");
    QString front;
    while (!parts.isEmpty() && (parts[0].startsWith("event group ") || parts[0].startsWith("event "))) {
        const QString name = parts[0].mid(parts[0].startsWith("event group ") ? 12 : 6);
        front += front.isEmpty() ? name : "/" + name;
        parts.removeFirst();
    }
    if (!front.isEmpty()) parts.prepend(front);
    return parts.join(" / ");
}

void each(FmodNode& a, const FmodNode& b, const std::string& kind, const QString& path, const std::function<void(FmodNode&, const FmodNode&, const QString&)>& f) {
    for (size_t i = 0; i < std::min(a.children.size(), b.children.size()); ++i) {
        const auto& c = b.children[i];
        if (c.kind == kind) f(a.children[i], c, path + text(c.name));
        else if (c.kind == "event group") each(a.children[i], c, kind, path + text(c.name) + "/", f);
    }
}

const FmodNode* childOf(const FmodNode& n, const std::string& kind, const std::string& key) {
    for (const auto& c : n.children)
        if (c.kind == kind && c.key == key) return &c;
    return nullptr;
}

std::string valueOf(const FmodNode* n, const char* field) {
    const auto* f = n ? fieldOf(*n, field) : nullptr;
    return f ? f->value : std::string();
}

// Objects of the interactive music keep their number, so they are the same ones when that is the same.
void musicChanges(const FevFile& was, const FevFile& is, ProjectChanges& out) {
    const auto only = [](const FevFile& fev) {
        FmodNode music{"interactive", "music", "music"};
        for (auto& c : fmod_tree(fev).children)
            if (c.kind == "interactive") music = c;
        FmodNode root;
        root.children.push_back(std::move(music));
        return root;
    };
    const FmodNode before = only(was), after = only(is);
    const FmodNode &a = before.children[0], &b = after.children[0];
    const auto shorter = [](const QString& path) { return path == "interactive music" ? QString("Interactive music") : path.startsWith("interactive music / ") ? path.mid(20) : path; };
    static const QStringList kinds = {"music parameter", "timeline", "segment", "theme", "scene", "link", "file", "cue"};
    std::vector<FmodChange> settings;
    for (auto& c : fmod_diff(before, after)) {
        const QString path = shorter(text(c.object)), last = path.section(" / ", -1), around = path.contains(" / ") ? path.section(" / ", 0, -2) : QString();
        QString kind;
        for (const QString& k : kinds)
            if (kind.isEmpty() && last.startsWith(k + " ")) kind = k;
        const QString name = kind.isEmpty() ? last : last.mid(kind.size() + 1);
        const bool added = c.type == FmodChange::Type::Added, gone = c.type == FmodChange::Type::Removed;
        if (c.field == "name") {
            out.objects.append({ObjectChange::Renamed, kind == "music parameter" ? "parameter of the music" : kind, text(c.after), text(c.before), text(c.after)});
        } else if ((added || gone) && c.field.empty()) {
            if (!around.startsWith("scene ")) {
                out.objects.append({added ? ObjectChange::Created : ObjectChange::Deleted, kind == "file" ? "file of a segment" : kind == "music parameter" ? "parameter of the music" : kind,
                                    kind == "file" ? around.mid(8) + " / " + name : name, {}, {}});
                continue;
            }
            // Which theme a cue plays is kept in the scene.
            const auto theme = [&](const FmodNode& music) {
                for (const auto& s : music.children)
                    if (s.kind == "scene")
                        for (const auto& q : s.children)
                            if (text(q.name) == name) return text(valueOf(&q, "plays theme"));
                return QString("none");
            };
            const auto has = [&](const FmodNode& music) {
                return std::any_of(music.children.begin(), music.children.end(), [&](const FmodNode& n) { return n.kind == "cue" && valueOf(&n, "name") == name.toStdString(); });
            };
            ShownChange s{"cue " + name, "Plays theme", theme(a), theme(b)};
            s.minor = !has(a) || !has(b);
            out.settings.append(s);
        } else {
            settings.push_back(std::move(c));
        }
    }
    // A link's place changes too when one before it comes or goes, and when it leaves another segment.
    std::map<QString, bool> stays;
    std::map<std::string, std::vector<std::pair<int, std::string>>> then, now;
    for (const auto& l : b.children) {
        const auto* old = l.kind == "link" ? childOf(a, "link", l.key) : nullptr;
        if (!old) continue;
        if (valueOf(old, "from") != valueOf(&l, "from")) {
            stays["link " + text(old->name)] = true;
            continue;
        }
        then[valueOf(old, "from")].push_back({std::stoi(valueOf(old, "order")), l.key});
        now[valueOf(&l, "from")].push_back({std::stoi(valueOf(&l, "order")), l.key});
    }
    const auto order = [](auto& all) {
        std::map<std::string, int> places;
        for (auto& [from, list] : all) {
            std::sort(list.begin(), list.end());
            for (size_t i = 0; i < list.size(); ++i) places[list[i].second] = int(i);
        }
        return places;
    };
    const auto placeThen = order(then), placeNow = order(now);
    for (const auto& l : b.children)
        if (l.kind == "link" && placeNow.count(l.key)) stays["link " + text(l.name)] = placeThen.at(l.key) == placeNow.at(l.key);
    for (auto& s : shownChanges(settings)) {
        s.object = shorter(s.object);
        if (s.object.startsWith("scene ") && s.object.contains(" / cue ")) s.object = s.object.section(" / ", 1);
        if (s.setting.startsWith("order of cue")) {
            // They are sorted by name, so it only follows.
            const auto names = [](const FmodNode& music) {
                QStringList l;
                for (const auto& n : music.children)
                    if (n.kind == "cue") l << text(n.name);
                return l.join("; ");
            };
            s.before = names(a);
            s.after = names(b);
            s.minor = true;
        }
        if (s.setting == "order" && stays[s.object]) s.minor = true;
        if (s.object.startsWith("segment ") && s.object.contains(" / file ") && s.setting == "place in bank") s.minor = true;
        if (!s.setting.isEmpty()) s.setting[0] = s.setting[0].toUpper();
        out.settings.append(s);
    }
}

} // namespace

QString wordFor(ObjectChange::Type t) {
    switch (t) {
    case ObjectChange::Created: return "created";
    case ObjectChange::Deleted: return "deleted";
    case ObjectChange::Renamed: return "renamed";
    case ObjectChange::Moved: return "moved";
    }
    return {};
}

ProjectChanges projectChanges(const FevFile& was, const FevFile& is) {
    ProjectChanges out;
    auto& list = out.objects;
    FevFile before = was, after = is;
    const Objects a(before), b(after);
    // The project before, in the form it has now: what was created is in it already, what was
    // deleted is not, and the rest has its settings from before. What then differs are settings.
    FevFile then = is;
    const Objects t(then);

    // ── sound definitions ──
    std::vector<Item<FevSoundDefinition>> da, db;
    for (auto& d : before.sound_definitions) da.push_back({&d, text(d.name)});
    for (auto& d : after.sound_definitions) db.push_back({&d, text(d.name)});
    const auto sounds = [](const Item<FevSoundDefinition>& d) {
        QString all;
        for (const auto& w : d.object->waveforms)
            if (const auto* s = std::get_if<FevWavetableParams>(&w.params)) all += text(s->bank_name) + "|" + text(s->filename) + ";";
        return all;
    };
    Match nd(db.size(), -1);
    std::vector<bool> ud(da.size());
    matchBy(nd, ud, da, db, [](const auto& d) { return d.path; });
    matchBy(nd, ud, da, db, [&](const auto& d) { const QString s = sounds(d); return s.isEmpty() ? s : s + lastPart(d.path); });
    matchBy(nd, ud, da, db, sounds);
    matchBy(nd, ud, da, db, [](const auto& d) { return lastPart(d.path); });
    std::vector<int> definitionNow(da.size(), -1);
    const uint32_t configs = uint32_t(then.sound_definition_configs.size());
    then.sound_definition_configs.insert(then.sound_definition_configs.end(), was.sound_definition_configs.begin(), was.sound_definition_configs.end());
    for (size_t i = 0; i < db.size(); ++i) {
        if (nd[i] < 0) {
            list.append({ObjectChange::Created, "sound definition", db[i].path, {}, {}});
            continue;
        }
        const auto& old = da[size_t(nd[i])];
        definitionNow[size_t(nd[i])] = int(i);
        auto& d = then.sound_definitions[i];
        d.config_index = configs + old.object->config_index;
        d.waveforms = old.object->waveforms;
        if (old.path == db[i].path) continue;
        const bool moved = around(old.path) != around(db[i].path);
        list.append({moved ? ObjectChange::Moved : ObjectChange::Renamed, "sound definition", db[i].path, old.path, db[i].path});
    }
    for (size_t i = 0; i < da.size(); ++i)
        if (!ud[i]) list.append({ObjectChange::Deleted, "sound definition", da[i].path, {}, {}});
    // For sounds of events that played one of these.
    const size_t kept = then.sound_definitions.size();
    for (size_t i = 0; i < da.size(); ++i)
        if (!ud[i]) {
            definitionNow[i] = int(then.sound_definitions.size());
            FevSoundDefinition d = *da[i].object;
            d.config_index += configs;
            then.sound_definitions.push_back(std::move(d));
        }

    // ── reverb definitions ──
    std::vector<Item<FevReverbDefinition>> ra, rb;
    for (auto& r : before.reverb_definitions) ra.push_back({&r, text(r.name)});
    for (auto& r : after.reverb_definitions) rb.push_back({&r, text(r.name)});
    Match nr(rb.size(), -1);
    std::vector<bool> ur(ra.size());
    matchBy(nr, ur, ra, rb, [](const auto& r) { return r.path; });
    FevFile blank;
    matchBy(nr, ur, ra, rb, [&](const auto& r) {
        blank.reverb_definitions = {*r.object};
        for (const auto& n : fmod_tree(blank).children)
            if (n.kind == "reverb") return contents(n);
        return QString();
    });
    std::vector<int> orderReverbs;
    for (size_t i = 0; i < rb.size(); ++i) {
        if (nr[i] < 0) {
            list.append({ObjectChange::Created, "reverb definition", rb[i].path, {}, {}});
            continue;
        }
        const auto& old = ra[size_t(nr[i])];
        orderReverbs.push_back(nr[i]);
        then.reverb_definitions[i] = *old.object;
        then.reverb_definitions[i].name = rb[i].object->name;
        if (old.path != rb[i].path) list.append({ObjectChange::Renamed, "reverb definition", rb[i].path, old.path, rb[i].path});
    }
    for (size_t i = 0; i < ra.size(); ++i)
        if (!ur[i]) list.append({ObjectChange::Deleted, "reverb definition", ra[i].path, {}, {}});
    if (reordered(orderReverbs)) list.append({ObjectChange::Moved, "reverb definition", "(all)", {}, "another order"});

    // ── events ──
    Match ne(b.events.size(), -1);
    std::vector<bool> ue(a.events.size());
    matchBy(ne, ue, a.events, b.events, [](const auto& e) { return guid(*e.object) + e.path; });
    matchBy(ne, ue, a.events, b.events, [](const auto& e) { return guid(*e.object) + text(e.object->name); });
    // Only one that no two have says that it is the same event.
    QHash<QString, int> had, have;
    for (const auto& e : a.events) ++had[guid(*e.object)];
    for (const auto& e : b.events) ++have[guid(*e.object)];
    matchBy(ne, ue, a.events, b.events, [&](const auto& e) { const QString g = guid(*e.object); return had[g] == 1 && have[g] == 1 ? g : QString(); });
    // ── groups ── by path, then by their events.
    Match ng(b.groups.size(), -1);
    std::vector<bool> ug(a.groups.size());
    matchBy(ng, ug, a.groups, b.groups, [](const auto& g) { return g.path; });
    for (size_t g = 0; g < b.groups.size(); ++g) {
        if (ng[g] >= 0) continue;
        std::map<int, int> from;
        for (size_t e = 0; e < b.events.size(); ++e) {
            if (ne[e] < 0) continue;
            int now = b.events[e].parent, then_ = a.events[size_t(ne[e])].parent;
            // As far up as it is from the event.
            while (now >= 0 && then_ >= 0 && now != int(g)) {
                now = b.groups[size_t(now)].parent;
                then_ = a.groups[size_t(then_)].parent;
            }
            if (now == int(g) && then_ >= 0 && !ug[size_t(then_)]) ++from[then_];
        }
        if (from.empty()) continue;
        ng[g] = std::max_element(from.begin(), from.end(), [](const auto& x, const auto& y) { return x.second < y.second; })->first;
        ug[size_t(ng[g])] = true;
    }
    // One without events, by its name or its place.
    matchBy(ng, ug, a.groups, b.groups, [](const auto& g) { return g.object->events.empty() && g.object->subgroups.empty() ? lastPart(g.path) : QString(); });
    // The group around one, as a place before.
    const auto groupBefore = [&](int parent) { return parent < 0 ? -1 : ng[size_t(parent)] < 0 ? -2 : ng[size_t(parent)]; };
    const auto note = [&](const QString& kind, const QString& from, const QString& to, bool moved) {
        if (moved) list.append({ObjectChange::Moved, kind, to, from, to});
        else if (lastPart(from) != lastPart(to)) list.append({ObjectChange::Renamed, kind, to, lastPart(from), lastPart(to)});
    };
    std::map<int, std::vector<int>> orderGroups, orderEvents;
    for (size_t g = 0; g < b.groups.size(); ++g) {
        if (ng[g] < 0) {
            list.append({ObjectChange::Created, "event group", b.groups[g].path, {}, {}});
            continue;
        }
        const auto& old = a.groups[size_t(ng[g])];
        t.groups[g].object->user_properties = old.object->user_properties;
        const bool moved = groupBefore(b.groups[g].parent) != old.parent;
        note("event group", old.path, b.groups[g].path, moved);
        if (!moved) orderGroups[b.groups[g].parent].push_back(ng[g]);
    }
    for (size_t g = 0; g < a.groups.size(); ++g)
        if (!ug[g]) list.append({ObjectChange::Deleted, "event group", a.groups[g].path, {}, {}});

    // ── categories ──
    Match nc(b.categories.size(), -1);
    std::vector<bool> uc(a.categories.size());
    matchBy(nc, uc, a.categories, b.categories, [](const auto& c) { return c.path; });
    // A new name: the one that its events had, or else one in the same place with the same settings.
    std::map<QString, std::map<QString, int>> eventsFrom;
    for (size_t e = 0; e < b.events.size(); ++e)
        if (ne[e] >= 0) ++eventsFrom[text(b.events[e].object->category)][text(a.events[size_t(ne[e])].object->category)];
    for (int pass = 0; pass < 2; ++pass)
        for (size_t c = 1; c < b.categories.size(); ++c) {
            if (nc[c] >= 0) continue;
            for (size_t k = 1; k < a.categories.size() && nc[c] < 0; ++k) {
                const auto &x = *a.categories[k].object, &y = *b.categories[c].object;
                const bool same = x.volume == y.volume && x.pitch == y.pitch && x.max_streams == y.max_streams && x.subcategories.size() == y.subcategories.size();
                if (uc[k] || nc[size_t(b.categories[c].parent)] != a.categories[k].parent) continue;
                if (pass ? same : eventsFrom[b.categories[c].path].count(a.categories[k].path) > 0) {
                    nc[c] = int(k);
                    uc[k] = true;
                }
            }
        }
    std::map<QString, QString> categoryNow;
    std::map<int, std::vector<int>> orderCategories;
    for (size_t c = 0; c < b.categories.size(); ++c) {
        if (nc[c] < 0) {
            list.append({ObjectChange::Created, "category", b.categories[c].path, {}, {}});
            continue;
        }
        const auto& old = a.categories[size_t(nc[c])];
        categoryNow[old.path] = b.categories[c].path;
        auto& to = *t.categories[c].object;
        to.volume = old.object->volume;
        to.pitch = old.object->pitch;
        to.max_streams = old.object->max_streams;
        to.max_playback_behavior = old.object->max_playback_behavior;
        note("category", old.path, b.categories[c].path, false);
        orderCategories[b.categories[c].parent].push_back(nc[c]);
    }
    for (size_t c = 0; c < a.categories.size(); ++c)
        if (!uc[c]) list.append({ObjectChange::Deleted, "category", a.categories[c].path, {}, {}});

    for (size_t e = 0; e < b.events.size(); ++e) {
        if (ne[e] < 0) {
            list.append({ObjectChange::Created, "event", b.events[e].path, {}, {}});
            continue;
        }
        const auto& old = a.events[size_t(ne[e])];
        FevEvent now = *old.object;
        now.name = b.events[e].object->name;
        if (const auto c = categoryNow.find(text(now.category)); c != categoryNow.end()) now.category = c->second.toStdString();
        for (auto& l : now.layers)
            for (auto& s : l.sound_instances)
                if (s.sound_definition_index < definitionNow.size()) s.sound_definition_index = uint16_t(definitionNow[s.sound_definition_index]);
        *t.events[e].object = std::move(now);
        const bool moved = groupBefore(b.events[e].parent) != old.parent;
        note("event", old.path, b.events[e].path, moved);
        if (!moved) orderEvents[b.events[e].parent].push_back(ne[e]);
    }
    for (size_t e = 0; e < a.events.size(); ++e)
        if (!ue[e]) list.append({ObjectChange::Deleted, "event", a.events[e].path, {}, {}});

    const auto orders = [&](const auto& all, const auto& groups, const QString& what) {
        for (const auto& [parent, places] : all)
            if (reordered(places)) list.append({ObjectChange::Moved, what, parent < 0 ? QString("(top)") : groups[size_t(parent)].path, {}, "another order of its " + (what == "category" ? QString("categories") : what + "s")});
    };
    orders(orderGroups, b.groups, "event group");
    orders(orderEvents, b.groups, "event");
    orders(orderCategories, b.categories, "category");

    // ── the parts of events, and settings ──
    FmodNode x = fmod_tree(then);
    const FmodNode y = fmod_tree(is);
    size_t n = 0;
    std::erase_if(x.children, [&](const FmodNode& c) { return c.kind == "sound definition" && n++ >= kept; });
    // Banks were not looked at yet.
    std::erase_if(x.children, [](const FmodNode& c) { return c.kind == "bank"; });
    std::vector<FmodNode> banks;
    for (auto& c : fmod_tree(was).children)
        if (c.kind == "bank") banks.push_back(c);
    x.children.insert(x.children.begin(), banks.begin(), banks.end());
    FmodNode eventsNow = y;
    std::erase_if(eventsNow.children, [](const FmodNode& c) { return c.kind != "event group"; });
    std::vector<FmodNode*> groups;
    for (auto& c : x.children)
        if (c.kind == "event group") groups.push_back(&c);
    for (size_t g = 0; g < groups.size(); ++g) {
        FmodNode one, other;
        one.children.push_back(std::move(*groups[g]));
        other.children.push_back(eventsNow.children[g]);
        each(one, other, "event", {}, [&](FmodNode& p, const FmodNode& q, const QString& path) {
            alignParts(p, q, "parameter", path, list);
            alignParts(p, q, "layer", path, list);
            std::vector<FmodNode*> layers;
            for (auto& c : p.children)
                if (c.kind == "layer") layers.push_back(&c);
            size_t l = 0;
            for (const auto& c : q.children)
                if (c.kind == "layer") alignParts(*layers.at(l++), c, "effect", path + " / layer " + text(c.name), list);
        });
        *groups[g] = std::move(one.children[0]);
    }
    std::vector<FmodChange> settings;
    for (auto& c : fmod_diff(x, y)) {
        if (!c.field.empty() || (c.type != FmodChange::Type::Added && c.type != FmodChange::Type::Removed)) {
            settings.push_back(std::move(c));
            continue;
        }
        const QString path = text(c.object), last = path.mid(path.lastIndexOf(" / ") + (path.contains(" / ") ? 3 : 0));
        const QString kind = last.section(' ', 0, 0);
        list.append({c.type == FmodChange::Type::Added ? ObjectChange::Created : ObjectChange::Deleted, kind,
                     path == last ? last.mid(kind.size() + 1) : shortPath(path), {}, {}});
    }
    out.settings = shownChanges(settings);
    for (auto& s : out.settings) s.object = shortPath(s.object);
    musicChanges(was, is, out);
    return out;
}

} // namespace audio_editor
