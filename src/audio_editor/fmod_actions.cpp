// What FmodView offers to do with the objects of a project: creating, copying, moving and deleting them.

#include "fmod_view.h"

#include "fmod/fev/fev_edit.h"

#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QTreeWidget>

#include <algorithm>

namespace audio_editor {

using namespace lu::assets;

namespace {

const char* kGuidNote = "The game knows events by their GUID, which stays the same: this is safe for the ones it uses.";
const char* kNewEvent = "It is heard once something in the game names its GUID: right-click it, then Copy GUID.";
const char* kCategoryNote = "The game finds categories by their exact name, upper and lower case included. Under another name its own volume and effects do nothing for one.";

const char* kReverbNote = "It is only heard when the game asks FMOD for a reverb definition by this name. The 1.10.64 client never does.";

QString lastPart(const QString& path) { return path.mid(path.lastIndexOf('/') + 1); }

QString nameOf(const std::string& s) { return QString::fromStdString(s); }

} // namespace

void FmodView::attempt(const std::function<void()>& run) {
    try {
        run();
    } catch (const std::exception& e) {
        emit failed(QString::fromUtf8(e.what()));
    }
}

QStringList FmodView::groupPaths() const {
    QStringList all;
    for (size_t i = 0; i < doc_.groupCount(); ++i) all << doc_.groupPath(int(i));
    return all;
}

QStringList FmodView::definitionPaths() const {
    QStringList all;
    for (const auto& d : doc_.fev().sound_definitions) all << nameOf(d.name);
    return all;
}

int FmodView::chooseDefinition(const QString& title, int now) {
    const auto all = definitionPaths();
    if (all.isEmpty()) throw std::runtime_error("The project has no sound definition yet. Create one first.");
    return askChoice(title, "Sound definition", all, now);
}

QList<int> FmodView::selectedEvents() const {
    QList<int> events;
    for (const auto& p : places())
        if (p.kind == FmodPlace::Event && !events.contains(p.index)) events << p.index;
    std::sort(events.begin(), events.end());
    return events;
}

void FmodView::chooseCategory(const QList<int>& events) {
    if (events.isEmpty() || !needCategory()) return;
    const auto all = eventCategories(doc_);
    QStringList names;
    for (const int i : all) names << doc_.categoryPath(i);
    const int to = askChoice("Category", "Category", names, int(names.indexOf(nameOf(doc_.event(events[0]).category))));
    if (to >= 0) attempt([&] { setCategory(doc_, events, all[to]); });
}

bool FmodView::needCategory() {
    if (hasCategory(doc_)) return true;
    const auto name = askName("New category", "Name", "SFX",
                              "The project has no category below master, and with an event directly in master the game has no sound at all. So create one first.");
    if (name) attempt([&] { createCategory(doc_, 0, *name); });
    return hasCategory(doc_);
}

void FmodView::removeCategory(int category) {
    const auto users = categoryUsers(doc_, category);
    if (!askWarning("Delete category", QString(kCategoryNote) + (users.isEmpty() ? "" : " These events need another one:"), users, "Delete")) return;
    int to = -1;
    if (!users.isEmpty()) {
        auto all = eventCategories(doc_, category);
        if (all.isEmpty()) {
            const auto name = askName("New category", "Name", {}, "There is no other category below master, and with an event directly in master the game has no sound at all. "
                                                                  "So create one for the events.");
            if (!name) return;
            createCategory(doc_, 0, *name);  // comes last: the others keep their places
            all = eventCategories(doc_, category);
        }
        QStringList names;
        for (const int i : all) names << doc_.categoryPath(i);
        const qsizetype around = names.indexOf(doc_.categoryPath(category).section('/', 0, -2));
        const int chosen = all.size() == 1 ? 0 : askChoice("Delete category", "Category for its events", names, around >= 0 ? int(around) : int(all.indexOf(usualCategory(doc_, all))));
        if (chosen < 0) return;
        to = all[chosen];
    }
    deleteCategory(doc_, category, to);
}

void FmodView::editUserProperties(const FmodPlace& p) {
    const auto& now = p.kind == FmodPlace::Group ? doc_.group(p.index).user_properties : doc_.event(p.index).user_properties;
    if (const auto next = askUserProperties("User properties", now)) attempt([&] { setUserProperties(doc_, {p.kind, p.index}, *next); });
}

void FmodView::editCurve(const FmodPlace& p, int effect) {
    if (const QString why = fixedCurve(doc_, p.index, p.part, effect); !why.isEmpty()) {
        emit failed(why);
        return;
    }
    const auto& e = doc_.event(p.index);
    const auto& all = e.layers.at(size_t(p.part)).effect_envelopes;
    const auto& v = all.at(size_t(effect));
    CurveQuestion q;
    q.curve = fev_effect_curve(v, all);
    q.scale = uint32_t(v.enabled);
    q.title = nameOf(fev_effect_name(v, all));
    q.value = q.curve->name;
    if (q.title != q.value) q.title += ": " + q.value;
    if (*q.curve->unit) q.value += QString(" (%1)").arg(q.curve->unit);
    if (v.control_parameter_index >= 0 && size_t(v.control_parameter_index) < e.parameters.size()) {
        const auto& parameter = e.parameters[size_t(v.control_parameter_index)];
        q.parameter = QString("The position follows the parameter %1: 0 is %2, 1 is %3.").arg(nameOf(parameter.name)).arg(double(parameter.minimum_value)).arg(double(parameter.maximum_value));
    }
    q.points = v.points;
    if (const auto next = askCurve(q)) attempt([&] { setCurve(doc_, p.index, p.part, effect, *next); });
}

QString FmodView::encoded(const QString& file, const std::string& bank, std::unique_ptr<QTemporaryFile>& made) {
    if (ffmpeg.isEmpty()) return file;
    // Of a new bank: as most sounds of the project are.
    std::vector<FsbSampleHeader> samples;
    for (const auto& b : doc_.fev().banks)
        if (bank.empty() || nameOf(b.name).compare(nameOf(bank), Qt::CaseInsensitive) == 0) try {
            const auto& header = doc_.banks().header(b.name).samples;
            samples.insert(samples.end(), header.begin(), header.end());
        } catch (const std::exception&) {
            // A bank that is not there has no say.
        }
    const auto usual = usualEncoding(samples);
    const auto mpeg = [](const FsbSampleHeader& s) { return (s.mode & 0x200) != 0; };
    if (!usual || (!bank.empty() && !std::all_of(samples.begin(), samples.end(), mpeg))) return file;
    QStringList notes;
    if (soundFor(file, QFileInfo(file).fileName(), [](const FsbSound&) { return true; }, notes).mpeg_layer) return file;
    MpegSettings settings = *usual;
    switch (askEncoding(QFileInfo(file).fileName(), bank.empty() ? "project" : nameOf(bank), settings)) {
    case Encode::Cancel: return {};
    case Encode::Pcm: return file;
    case Encode::Mpeg: break;
    }
    const QByteArray data = encodeMpeg(ffmpeg, file, settings);
    made = std::make_unique<QTemporaryFile>();
    if (!made->open() || made->write(data) != data.size() || !made->flush()) throw std::runtime_error("Cannot write a temporary file.");
    return made->fileName();
}

void FmodView::addSound(const std::string& bank) {
    const QString path = askSound();
    if (path.isEmpty()) return;
    std::unique_ptr<QTemporaryFile> made;
    const QString file = encoded(path, bank, made);
    if (file.isEmpty()) return;
    const auto plan = planAddition(doc_, bank, file, QFileInfo(path).fileName());
    QString definition = "/" + plan.name;
    if (askAddition(plan, definition)) audio_editor::addSound(doc_, plan, definition);
}

void FmodView::addBank() {
    BankQuestion q;
    if (!askBank(q)) return;
    if (const QString wrong = wrongName(q.name); !wrong.isEmpty()) throw std::runtime_error(wrong.toStdString());
    const QString path = askSound();
    if (path.isEmpty()) return;
    std::unique_ptr<QTemporaryFile> made;
    const QString file = encoded(path, {}, made);
    if (file.isEmpty()) return;
    const auto plan = planBank(doc_, q.name, q.mode, file, QFileInfo(path).fileName());
    QString definition = "/" + plan.name;
    if (askAddition(plan, definition)) audio_editor::addSound(doc_, plan, definition);
}

QList<FmodView::Action> FmodView::actions(const QTreeWidgetItem* item) {
    if (!item) return {};
    QList<Action> list;
    if (item->treeWidget() == properties_) {
        // A setting belongs to the object around it.
        for (const auto* i = item; i; i = i->parent())
            if (const QString kind = i->data(0, kKind).toString(); !kind.isEmpty()) {
                list = partActions(i->data(0, kPlace).value<FmodPlace>(), kind, i->data(0, kEffect).toInt());
                break;
            }
        if (list.isEmpty()) return actions(tree_->currentItem());
    } else {
        list = projectActions(item);
    }
    // All of them can find that something is in the way.
    for (auto& a : list)
        if (a.run) a.run = [this, run = a.run] { attempt(run); };
    return list;
}

QList<FmodView::Action> FmodView::partActions(const FmodPlace& p, const QString& kind, int effect) {
    QList<Action> list;
    const auto& e = p.kind == FmodPlace::Event ? doc_.event(p.index) : FevEvent{};
    const int event = p.index, part = p.part, sound = p.sound;
    auto add = [&](const QString& text, std::function<void()> run, bool enabled = true) { list.append({text, std::move(run), enabled}); };
    auto line = [&] { list.append(Action{}); };
    if (p.ofMusic()) return musicActions(p);
    auto upDown = [&] {
        for (const int by : {-1, 1})
            add(by < 0 ? "Move up" : "Move down", [=, this] { moveBy(doc_, p, kind, effect, by); }, canMoveBy(doc_, p, kind, effect, by));
    };
    auto parameters = [](const FevEvent& ev) {
        QStringList names;
        for (const auto& x : ev.parameters) names << nameOf(x.name);
        return names;
    };
    if (kind == "layer") {
        add("Add sound…", [=, this] {
            if (const int d = chooseDefinition("Add sound"); d >= 0) createSound(doc_, event, part, d);
        });
        add("Add effect…", [=, this] {
            const auto& now = doc_.event(event);
            QStringList names;
            QList<int> types;
            for (int t = 0; t < int(fev_effect_types().size()); ++t)
                if (fev_effect_types()[size_t(t)].in_designer && wrongEffect(now, t).isEmpty()) {
                    names << fev_effect_types()[size_t(t)].name;
                    types << t;
                }
            const int chosen = askChoice("Add effect", "Effect", names, 0);
            if (chosen < 0) return;
            const int type = types[chosen];
            const int parameter = now.parameters.size() == 1 ? 0 : askChoice("Add effect", "Parameter that its curve follows", parameters(now), fev_primary(now));
            if (parameter >= 0) createEffect(doc_, event, part, type, parameter);
        }, !e.parameters.empty());
        add("Parameter…", [=, this] {
            const auto& now = doc_.event(event);
            const int to = askChoice("Parameter", "Parameter that the layer follows", QStringList{"none"} + parameters(now), now.layers[size_t(part)].control_parameter_index + 1);
            if (to >= 0) setLayerParameter(doc_, event, part, to - 1);
        }, !e.parameters.empty());
        line();
        add("Duplicate layer", [=, this] { duplicateLayer(doc_, event, part); });
        upDown();
        add("Delete layer", [=, this] { deleteLayer(doc_, event, part); }, e.layers.size() > 1);
    } else if (kind == "sound") {
        add("Sound definition…", [=, this] {
            const int now = doc_.event(event).layers[size_t(part)].sound_instances[size_t(sound)].sound_definition_index;
            if (const int d = chooseDefinition("Sound definition", now); d >= 0) setSoundDefinition(doc_, event, part, sound, d);
        });
        add("Move to layer…", [=, this] {
            QStringList layers;
            for (size_t i = 0; i < doc_.event(event).layers.size(); ++i) layers << QString("Layer %1").arg(i + 1);
            if (const int to = askChoice("Move sound", "Layer", layers, part); to >= 0 && to != part) moveSound(doc_, event, part, sound, to);
        }, e.layers.size() > 1);
        add("Duplicate sound", [=, this] { duplicateSound(doc_, event, part, sound); });
        upDown();
        add("Delete sound", [=, this] { deleteSound(doc_, event, part, sound); });
    } else if (kind == "effect") {
        add("Edit curve…", [=, this] { editCurve(p, effect); }, fixedCurve(doc_, event, part, effect).isEmpty());
        const auto& envelopes = e.layers.at(size_t(part)).effect_envelopes;
        const auto& v = envelopes.at(size_t(effect));
        if (const auto* curve = fev_effect_curve(v, envelopes); curve && curve->octaves)
            add(v.enabled == 1 ? "Even steps" : "Steps of octaves", [=, this, octaves = v.enabled != 1] { setCurveScale(doc_, event, part, effect, octaves); });
        add("Parameter…", [=, this] {
            const auto& now = doc_.event(event);
            const int to = askChoice("Parameter", "Parameter that the effect follows", parameters(now),
                                     now.layers[size_t(part)].effect_envelopes[size_t(effect)].control_parameter_index);
            if (to >= 0) setEffectParameter(doc_, event, part, effect, to);
        }, !e.parameters.empty());
        const bool muted = e.layers.at(size_t(part)).effect_envelopes.at(size_t(effect)).envelope_flags & 1;
        add(muted ? "Unmute" : "Mute", [=, this] { setEffectMuted(doc_, event, part, effect, !muted); });
        upDown();
        add("Delete effect", [=, this] { deleteEffect(doc_, event, part, effect); });
    } else if (kind == "parameter") {
        add("Rename…", [=, this] {
            const auto name = askName("Rename parameter", "Name", nameOf(doc_.event(event).parameters[size_t(part)].name), "The game sets parameters by their name, so one that it uses has to keep it.");
            if (name) renameParameter(doc_, event, part, *name);
        });
        add("Make primary", [=, this] { makePrimary(doc_, event, part); }, fev_primary(e) != part);
        upDown();
        add("Delete parameter", [=, this] {
            const auto& now = doc_.event(event);
            QStringList users;
            for (size_t l = 0; l < now.layers.size(); ++l) {
                if (now.layers[l].control_parameter_index == part) users << QString("Layer %1 follows it, and then the primary parameter").arg(l + 1);
                for (const auto& v : now.layers[l].effect_envelopes)
                    if (v.control_parameter_index == part)
                        users << QString("Layer %1: effect %2, which is deleted too").arg(l + 1).arg(nameOf(fev_effect_name(v, now.layers[l].effect_envelopes)));
            }
            if (users.isEmpty() || askWarning("Delete parameter", "The parameter is in use:", users, "Delete")) deleteParameter(doc_, event, part);
        });
    } else if (kind == "waveform") {
        const FmodPlace here{FmodPlace::Definition, p.index, p.part};
        for (const int by : {-1, 1})
            add(by < 0 ? "Move up" : "Move down", [=, this] { moveBy(doc_, here, {}, -1, by); }, canMoveBy(doc_, here, {}, -1, by));
        add("Delete waveform", [=, this] { deleteWaveform(doc_, here.index, here.part); });
    }
    return list;
}

QList<FmodView::Action> FmodView::projectActions(const QTreeWidgetItem* item) {
    QList<Action> list;
    auto add = [&](const QString& text, std::function<void()> run, bool enabled = true) { list.append({text, std::move(run), enabled}); };
    auto line = [&] { list.append(Action{}); };
    const FmodPlace p = place(item);
    const int i = p.index;
    auto upDown = [&] {
        for (const int by : {-1, 1}) add(by < 0 ? "Move up" : "Move down", [=, this] { moveBy(doc_, p, {}, -1, by); }, canMoveBy(doc_, p, {}, -1, by));
    };
    auto newDefinition = [this](const QString& folder) {
        const auto path = askName("New sound definition", "Path", folder + "new", "Folders are part of it: /folder/name.");
        if (path) createDefinition(doc_, *path, {});
    };
    if (p.ofMusic()) return musicActions(p);
    if (p.kind == FmodPlace::Group) {
        if (i >= 0) {
            add("New simple event…", [=, this] {
                const auto name = askName("New simple event", "Name", {}, QString("It plays one sound definition. ") + kNewEvent);
                if (!name || !needCategory()) return;
                if (const int d = chooseDefinition("New simple event"); d >= 0) createEvent(doc_, i, *name, d);
            });
            add("New multi-track event…", [=, this] {
                if (const auto name = askName("New multi-track event", "Name", {}, QString("It has layers, parameters and effects. ") + kNewEvent); name && needCategory()) createEvent(doc_, i, *name, -1);
            });
        }
        add("New group…", [=, this] { if (const auto name = askName("New group", "Name", {}, {})) createGroup(doc_, i, *name); });
        if (i < 0) return list;
        line();
        add("Rename…", [=, this] {
            if (const auto name = askName("Rename group", "Name", nameOf(doc_.group(i).name), kGuidNote)) renameGroup(doc_, i, *name);
        });
        add("Duplicate", [=, this] {
            bool master = false;
            for (int k = 0; k < int(doc_.eventCount()); ++k) master |= doc_.eventPath(k).startsWith(doc_.groupPath(i) + "/") && inMaster(doc_, k);
            if (!master || needCategory()) duplicateGroup(doc_, i);
        });
        add("Move to…", [=, this] {
            const int to = askChoice("Move group", QString("Into the group. ") + kGuidNote, QStringList{"(top)"} + groupPaths(), 0);
            if (to >= 0) moveGroup(doc_, i, to - 1);
        });
        upDown();
        add("User properties…", [=, this] { editUserProperties(p); });
        line();
        add("Delete…", [=, this] {
            QStringList events;
            for (size_t k = 0; k < doc_.eventCount(); ++k)
                if (doc_.eventPath(int(k)).startsWith(doc_.groupPath(i) + "/")) events << doc_.eventPath(int(k));
            if (events.isEmpty() || askWarning("Delete group", QString("%1 events are deleted with it. Wherever the game uses their GUIDs, nothing is heard any more.").arg(events.size()), events, "Delete"))
                deleteGroup(doc_, i);
        });
    } else if (p.kind == FmodPlace::Event) {
        auto events = item == tree_->currentItem() || item->isSelected() ? selectedEvents() : QList<int>{i};
        if (!events.contains(i)) events = {i};
        if (events.size() == 1) {
            add("New layer", [=, this] { createLayer(doc_, i); });
            add("New parameter…", [=, this] {
                const auto name = askName("New parameter", "Name", QString("param%1").arg(doc_.event(i).parameters.size(), 2, 10, QChar('0')),
                                          "(distance), (event angle) and (listener angle) are set by FMOD.");
                if (name) createParameter(doc_, i, *name);
            });
            line();
            add("Rename…", [=, this] { if (const auto name = askName("Rename event", "Name", nameOf(doc_.event(i).name), kGuidNote)) renameEvent(doc_, i, *name); });
            add("Duplicate", [=, this] { if (!inMaster(doc_, i) || needCategory()) duplicateEvent(doc_, i); });
        }
        add("Move to…", [=, this] {
            const int to = askChoice("Move event", QString("Into the group. ") + kGuidNote, groupPaths(), int(groupPaths().indexOf(doc_.eventPath(i).section('/', 0, -2))));
            if (to >= 0) moveEvents(doc_, events, to);
        });
        if (events.size() == 1) upDown();
        add("Category…", [=, this] { chooseCategory(events); });
        add(events.size() == 1 ? "Copy GUID" : "Copy GUIDs", [=, this] {
            QStringList guids;
            for (const int k : events) guids << QString::fromStdString(fev_guid_text(doc_.event(k).guid));
            QGuiApplication::clipboard()->setText(guids.join("\n"));
        });
        if (events.size() == 1) add("User properties…", [=, this] { editUserProperties(p); });
        line();
        add("Delete…", [=, this] {
            QStringList paths;
            for (const int k : events) paths << doc_.eventPath(k);
            if (askWarning("Delete event", "Wherever the game uses its GUID, nothing is heard any more:", paths, "Delete")) deleteEvents(doc_, events);
        });
    } else if (p.kind == FmodPlace::Definition && p.part >= 0) {
        return partActions(p, "waveform", -1);
    } else if (p.kind == FmodPlace::Definition) {
        QList<int> all;
        if (item->isSelected())
            for (const auto& x : places())
                if (x.kind == FmodPlace::Definition && x.part < 0) all << x.index;
        if (!all.contains(i)) all = {i};
        if (all.size() == 1) {
            add("Add waveform…", [=, this] {
                QStringList names;
                QList<QPair<std::string, uint32_t>> samples;
                for (const auto& b : doc_.fev().banks) try {
                    const auto& header = doc_.banks().header(b.name).samples;
                    for (uint32_t k = 0; k < header.size(); ++k) {
                        names << nameOf(b.name) + " / " + nameOf(header[k].name);
                        samples.append({b.name, k});
                    }
                } catch (const std::exception&) {
                    // A missing bank has nothing to choose from.
                }
                if (const int k = askChoice("Add waveform", "Sound of a bank. A new one is added at the bank.", names, 0); k >= 0)
                    createWaveform(doc_, i, samples[k].first, samples[k].second);
            });
            add("Add silence", [=, this] { createSilence(doc_, i); });
            add("Add oscillator…", [=, this] {
                const int shape = askChoice("Add oscillator", "Shape of the tone that FMOD makes. Its frequency can be changed afterwards.",
                                            {"sine", "square", "saw up", "saw down", "triangle", "noise"}, 0);
                if (shape >= 0) createOscillator(doc_, i, FevOscillatorType(shape), 440);
            });
            add("Add programmer sound", [=, this] {
                if (askWarning("Add programmer sound", "The game has to hand FMOD the sound when the event plays. The 1.10.64 client never does, "
                                                       "so it stays silent there, and here too.", {}, "Add"))
                    createProgrammerSound(doc_, i);
            });
            add("New event playing it…", [=, this] {
                const auto groups = groupPaths();
                if (groups.isEmpty()) throw std::runtime_error("The project has no event group yet. Create one first.");
                const int group = askChoice("New simple event", "Event group", groups, 0);
                if (group < 0) return;
                if (const auto name = askName("New simple event", "Name", lastPart(nameOf(doc_.fev().sound_definitions[size_t(i)].name)), kNewEvent); name && needCategory()) createEvent(doc_, group, *name, i);
            });
            line();
            add("Rename…", [=, this] {
                if (const auto path = askName("Rename sound definition", "Path", nameOf(doc_.fev().sound_definitions[size_t(i)].name), "Folders are part of it: /folder/name."))
                    renameDefinition(doc_, i, *path);
            });
            add("Duplicate", [=, this] { duplicateDefinition(doc_, i); });
        }
        add("Move to folder…", [=, this] {
            const QString now = nameOf(doc_.fev().sound_definitions[size_t(i)].name);
            if (const auto folder = askName("Move sound definition", "Folder", now.left(now.lastIndexOf('/') + 1), {})) moveDefinitions(doc_, all, *folder);
        });
        line();
        add("Delete…", [=, this] {
            const auto users = definitionUsers(doc_, all);
            if (users.isEmpty() || askWarning("Delete sound definition", "It is in use. These events lose their sounds that play it:", users, "Delete")) deleteDefinitions(doc_, all);
        });
    } else if (p.kind == FmodPlace::Reverb) {
        QStringList presets;
        for (const auto& r : fev_reverb_presets()) presets << nameOf(r.name);
        if (i < 0) {
            add("New reverb definition…", [=, this] {
                const int preset = askChoice("New reverb definition", "Preset with its first settings", presets, 1);
                if (preset < 0) return;
                if (const auto name = askName("New reverb definition", "Name", presets[preset], kReverbNote)) createReverb(doc_, *name, preset);
            });
            return list;
        }
        add("Preset…", [=, this] {
            const int preset = askChoice("Preset", "Replaces all settings of " + nameOf(doc_.fev().reverb_definitions[size_t(i)].name), presets, 1);
            if (preset >= 0) setReverbPreset(doc_, i, preset);
        });
        line();
        add("Rename…", [=, this] {
            if (const auto name = askName("Rename reverb definition", "Name", nameOf(doc_.fev().reverb_definitions[size_t(i)].name), kReverbNote)) renameReverb(doc_, i, *name);
        });
        add("Duplicate", [=, this] { duplicateReverb(doc_, i); });
        upDown();
        add("Delete", [=, this] { deleteReverb(doc_, i); });
    } else if (p.kind == FmodPlace::Category) {
        add("New category…", [=, this] { if (const auto name = askName("New category", "Name", {}, {})) createCategory(doc_, i, *name); });
        const bool fixed = isFixedCategory(doc_, i);
        add("Rename…", [=, this] {
            if (const auto name = askName("Rename category", "Name", nameOf(doc_.category(i).name), kCategoryNote)) renameCategory(doc_, i, *name);
        }, !fixed);
        upDown();
        add("Delete…", [=, this] { removeCategory(i); }, !fixed);
    } else if (const QString folder = item->data(0, kFolder).toString(); !folder.isEmpty()) {
        add("New sound definition…", [=] { newDefinition(folder); });
        if (folder == "/") return list;
        add("Rename folder…", [=, this] {
            if (auto to = askName("Rename folder", "Path", folder.chopped(1), {})) renameFolder(doc_, folder, to->endsWith('/') ? *to : *to + "/");
        });
        add("Delete…", [=, this] {
            const auto all = definitionsIn(doc_, folder);
            const auto users = definitionUsers(doc_, all);
            const QString text = QString("%1 sound definitions are deleted.").arg(all.size()) + (users.isEmpty() ? "" : " These events lose their sounds that play them:");
            if (askWarning("Delete folder", text, users, "Delete")) deleteDefinitions(doc_, all);
        });
    } else if (item->data(0, kBank).isValid()) {
        const std::string bank = item->data(0, kBank).toString().toStdString();
        if (bank.empty()) {
            add("New bank…", [this] { addBank(); });
            return list;
        }
        add("Add sound…", [=, this] { addSound(bank); });
        add("Delete bank", [=, this] { deleteBank(doc_, bank); });
    } else if (Plays(item->data(0, kPlays).toInt()) == Plays::Sample) {
        const Sample s = samples_.at(size_t(item->data(0, kIndex).toInt()));
        add("Replace sound…", [this] { replaceSound(); }, item == tree_->currentItem());
        add("New sound definition playing it…", [=, this] {
            if (const auto path = askName("New sound definition", "Path", "/" + nameOf(doc_.banks().header(s.bank).samples.at(s.index).name), "Folders are part of it: /folder/name."))
                createDefinition(doc_, *path, {waveformFor(doc_, s.bank, s.index)});
        });
        add("Delete sound", [=, this] { deleteSample(doc_, s.bank, s.index); }, !item->parent()->data(0, kBank).toString().isEmpty());
    }
    return list;
}

} // namespace audio_editor
