#include "music_objects.h"

#include "fmod_objects.h"

#include "fmod/fdp/fdp_music_edit.h"

#include <algorithm>
#include <bit>
#include <functional>
#include <stdexcept>

namespace audio_editor {

using namespace lu::assets;

namespace {

std::runtime_error failure(const QString& text) { return std::runtime_error(text.toStdString()); }
QString text(const std::string& s) { return QString::fromStdString(s); }
FmodPlace at(FmodPlace::Kind kind, uint32_t id, int part = -1) { return {kind, int(id), part}; }

template <class List> QString nameIn(const List& list, uint32_t id) {
    for (const auto& [i, name] : list)
        if (i == id) return text(name);
    return QString::number(id);
}

template <class List> void needFree(const List& list, const QString& name, const char* what, uint32_t but = 0) {
    if (const QString wrong = wrongName(name); !wrong.isEmpty()) throw failure(wrong);
    for (const auto& [i, n] : list)
        if (i != but && text(n).compare(name, Qt::CaseInsensitive) == 0) throw failure(QString("There is already a %1 with the name %2.").arg(what, name));
}

// The music of a copy of the project, changed and put back.
void edit(FmodDocument& doc, const QString& what, const FmodPlace& before, const std::function<FmodPlace(FdpMusic&)>& change) {
    if (!doc.fev().music_data.unparsed.empty()) throw failure("The interactive music of this project could not be read, so it cannot be changed.");
    if (doc.fev().version < 0x3b0000) throw failure("This project is from an older FMOD Designer, whose interactive music this program does not change.");
    doc.edit(what, before, [&](FevFile& fev) {
        FdpMusic m = fdp_music_model(fev);
        if (!m.present) {
            m.has_settings = true;
            m.settings = {1, 1};
        }
        const FmodPlace now = change(m);
        fdp_set_music(fev, std::move(m));
        return now;
    });
}

// The object, or a message.
template <class T> T& there(T* object) {
    if (!object) throw failure("The music does not have this object any more.");
    return *object;
}

template <class List> size_t placeIn(const List& list, uint32_t id) { return size_t(std::find(list.begin(), list.end(), id) - list.begin()); }

bool canMove(size_t place, size_t count, int by) { return place < count && int(place) + by >= 0 && int(place) + by < int(count); }

// How the project calls the file of a sample.
std::string fileOf(FmodDocument& doc, const std::string& bank, uint32_t sample) {
    for (const auto& s : doc.music().segments)
        for (size_t i = 0; i < s.samples.size() && i < s.files.size(); ++i)
            if (s.samples[i].index == sample && text(s.samples[i].bank_name).compare(text(bank), Qt::CaseInsensitive) == 0) return s.files[i];
    const auto w = waveformFor(doc, bank, sample);
    return std::get<FevWavetableParams>(w.params).filename;
}

FevMdSmp sampleOf(const FmodDocument& doc, const std::string& bank, uint32_t sample) {
    for (const auto& b : doc.fev().banks)
        if (text(b.name).compare(text(bank), Qt::CaseInsensitive) == 0) return {b.name, sample};
    throw failure("The project does not have the bank " + text(bank) + ".");
}

void putFile(FdpMusicSegment& s, size_t place, bool insert, const FevMdSmp& sample, const std::string& file) {
    if (insert) {
        s.samples.insert(s.samples.begin() + ptrdiff_t(place), sample);
        s.files.insert(s.files.begin() + ptrdiff_t(place), file);
    } else {
        s.samples.at(place) = sample;
        s.files.at(place) = file;
    }
}

} // namespace

// ── names ───────────────────────────────────────────────────────────────────

QString cueName(const FdpMusic& m, uint32_t cue) { return nameIn(m.cues, cue); }
QString musicParameterName(const FdpMusic& m, uint32_t parameter) { return nameIn(m.parameters, parameter); }

QString segmentName(const FdpMusic& m, uint32_t segment) {
    const auto* s = fdp_segment(m, segment);
    QString file = !s || s->files.empty() ? QString("no file") : text(s->files[0]);
    file = file.mid(std::max(file.lastIndexOf('/'), file.lastIndexOf('\\')) + 1);
    if (const qsizetype dot = file.lastIndexOf('.'); dot > 0) file.truncate(dot);
    return QString("%1 (%2)").arg(file).arg(segment);
}

QString themeName(const FdpMusic& m, uint32_t theme) {
    QStringList cues;
    for (const auto& s : m.scenes)
        for (const auto& c : s.cue_instances)
            if (c.theme_id == theme) cues << cueName(m, c.cue_id);
    return QString("%1 (%2)").arg(cues.isEmpty() ? QString("no cue") : cues.join(", ")).arg(theme);
}

QString conditionText(const FdpMusic& m, const std::vector<FdpMusicCondition>& list) {
    static const char* tests[] = {"=", ">", ">=", "<", "<=", "between", "from"};
    QStringList all;
    for (const auto& c : list) {
        if (c.is_parameter) {
            const auto t = size_t(c.cprm.condition_type);
            QString s = QString("%1%2 %3 %4").arg(c.cprm.negated ? "not " : "", musicParameterName(m, c.cprm.param_id), t < std::size(tests) ? tests[t] : "?")
                            .arg(double(std::bit_cast<float>(c.cprm.value_1)));
            if (c.cprm.condition_type >= FevConditionType_Cprm::BETWEEN) s += QString(c.cprm.condition_type == FevConditionType_Cprm::BETWEEN ? " and %1" : " to %1").arg(double(std::bit_cast<float>(c.cprm.value_2)));
            all << s;
        } else {
            all << (c.cms.condition_type == FevConditionType_Cms::ON_THEME ? "target theme is " + themeName(m, c.cms.theme_id)
                    : c.cms.condition_type == FevConditionType_Cms::ON_CUE ? "cue " + cueName(m, c.cms.cue_id) + " is active"
                                                                           : QString("no target theme"));
        }
    }
    return all.isEmpty() ? QString("none") : all.join(" and ");
}

QString stepsText(const FevMdSgmd& s) {
    QStringList beats;
    for (int i = 0; i < std::min(s.time_signature_beats * 2, 32); ++i)
        if (s.step_sequence >> i & 1) beats << QString::number(i / 2 + 1) + (i % 2 ? QString(QChar(0xBD)) : QString());
    return beats.join(", ");
}

QStringList musicUsers(const FdpMusic& m, const FmodPlace& p) {
    QStringList out;
    const uint32_t id = uint32_t(p.index);
    const auto asks = [&](const std::vector<FdpMusicCondition>& list) {
        return std::any_of(list.begin(), list.end(), [&](const FdpMusicCondition& c) {
            if (p.kind == FmodPlace::MusicParameter) return c.is_parameter && c.cprm.param_id == id;
            if (p.kind == FmodPlace::Theme) return !c.is_parameter && c.cms.condition_type == FevConditionType_Cms::ON_THEME && c.cms.theme_id == id;
            return p.kind == FmodPlace::Cue && !c.is_parameter && c.cms.condition_type == FevConditionType_Cms::ON_CUE && c.cms.cue_id == id;
        });
    };
    const auto linkText = [&](const FdpMusicLink& l) { return QString("Link %1 → %2").arg(segmentName(m, fdp_link_start(m, l.lnkd.link_id)), segmentName(m, l.lnkd.end_segment_id)); };
    const QString lost = p.kind == FmodPlace::MusicParameter ? ": loses its condition" : ": is deleted, as its condition could never be met";
    for (const auto& s : m.scenes)
        for (const auto& c : s.cue_instances) {
            if (p.kind == FmodPlace::Theme && c.theme_id == id) out << "Cue " + cueName(m, c.cue_id) + ": plays nothing any more";
        }
    for (const auto& s : m.segments) {
        if (p.kind == FmodPlace::Theme && s.sgmd.theme_id == id) out << "Segment " + segmentName(m, s.sgmd.segment_id) + ": is deleted";
        if (p.kind == FmodPlace::Timeline && s.sgmd.timeline_id == id) out << "Segment " + segmentName(m, s.sgmd.segment_id) + ": is on no timeline any more";
    }
    for (const auto& l : m.links) {
        const auto *a = fdp_segment(m, fdp_link_start(m, l.lnkd.link_id)), *b = fdp_segment(m, l.lnkd.end_segment_id);
        if (asks(l.condition)) out << linkText(l) + lost;
        else if (p.kind == FmodPlace::Theme && a && b && a->sgmd.theme_id != id && b->sgmd.theme_id == id) out << linkText(l) + ": is deleted";
        else if (p.kind == FmodPlace::Segment && l.lnkd.end_segment_id == id && fdp_link_start(m, l.lnkd.link_id) != id) out << linkText(l) + ": is deleted";
    }
    for (const auto& t : m.themes) {
        for (size_t i = 0; i < t.start_conditions.size(); ++i)
            if (asks(t.start_conditions[i]))
                out << QString("Start of theme %1 at %2").arg(themeName(m, t.thmd.theme_id), segmentName(m, t.thmd.start_sequence_ids[i])) +
                           (p.kind == FmodPlace::MusicParameter ? ": loses its condition" : ": is no start segment any more");
        if (p.kind == FmodPlace::Segment && placeIn(t.thmd.start_sequence_ids, id) < t.thmd.start_sequence_ids.size()) out << "Theme " + themeName(m, t.thmd.theme_id) + ": can start with it";
    }
    return out;
}

// ── cues, parameters and timelines ──────────────────────────────────────────

void createCue(FmodDocument& doc, const QString& name, uint32_t theme) {
    needFree(doc.music().cues, name, "cue");
    edit(doc, "New cue " + name, at(FmodPlace::Music, 0), [&](FdpMusic& m) { return at(FmodPlace::Cue, fdp_add_cue(m, name.toStdString(), theme)); });
}

void renameCue(FmodDocument& doc, uint32_t cue, const QString& name) {
    needFree(doc.music().cues, name, "cue", cue);
    edit(doc, "Rename cue to " + name, at(FmodPlace::Cue, cue), [&](FdpMusic& m) {
        for (auto& c : m.cues)
            if (c.first == cue) c.second = name.toStdString();
        return at(FmodPlace::Cue, cue);
    });
}

void duplicateCue(FmodDocument& doc, uint32_t cue) {
    const auto& cues = doc.music().cues;
    QString name;
    for (int i = 2; name.isEmpty(); ++i) {
        name = cueName(doc.music(), cue) + QString(" %1").arg(i);
        if (std::any_of(cues.begin(), cues.end(), [&](const auto& c) { return text(c.second).compare(name, Qt::CaseInsensitive) == 0; })) name.clear();
    }
    edit(doc, "Duplicate cue " + cueName(doc.music(), cue), at(FmodPlace::Cue, cue),
         [&](FdpMusic& m) { return at(FmodPlace::Cue, fdp_add_cue(m, name.toStdString(), fdp_cue_theme(m, cue))); });
}

void deleteCue(FmodDocument& doc, uint32_t cue) {
    edit(doc, "Delete cue " + cueName(doc.music(), cue), at(FmodPlace::Cue, cue), [&](FdpMusic& m) {
        fdp_remove_cue(m, cue);
        return at(FmodPlace::Music, 0);
    });
}

void setCueTheme(FmodDocument& doc, uint32_t cue, uint32_t theme) {
    edit(doc, "Theme of cue " + cueName(doc.music(), cue), at(FmodPlace::Cue, cue), [&](FdpMusic& m) {
        fdp_set_cue_theme(m, cue, theme);
        return at(FmodPlace::Cue, cue);
    });
}

void createMusicParameter(FmodDocument& doc, const QString& name) {
    needFree(doc.music().parameters, name, "parameter");
    edit(doc, "New parameter " + name, at(FmodPlace::Music, 0), [&](FdpMusic& m) { return at(FmodPlace::MusicParameter, fdp_add_parameter(m, name.toStdString())); });
}

void renameMusicParameter(FmodDocument& doc, uint32_t parameter, const QString& name) {
    needFree(doc.music().parameters, name, "parameter", parameter);
    edit(doc, "Rename parameter to " + name, at(FmodPlace::MusicParameter, parameter), [&](FdpMusic& m) {
        for (auto& p : m.parameters)
            if (p.first == parameter) p.second = name.toStdString();
        return at(FmodPlace::MusicParameter, parameter);
    });
}

void deleteMusicParameter(FmodDocument& doc, uint32_t parameter) {
    edit(doc, "Delete parameter " + musicParameterName(doc.music(), parameter), at(FmodPlace::MusicParameter, parameter), [&](FdpMusic& m) {
        fdp_remove_parameter(m, parameter);
        return at(FmodPlace::Music, 0);
    });
}

void createTimeline(FmodDocument& doc) {
    edit(doc, "New timeline", at(FmodPlace::Music, 0), [&](FdpMusic& m) { return at(FmodPlace::Timeline, fdp_add_timeline(m)); });
}

void deleteTimeline(FmodDocument& doc, uint32_t timeline) {
    edit(doc, QString("Delete timeline %1").arg(timeline), at(FmodPlace::Timeline, timeline), [&](FdpMusic& m) {
        fdp_remove_timeline(m, timeline);
        return at(FmodPlace::Music, 0);
    });
}

// ── themes ──────────────────────────────────────────────────────────────────

void createTheme(FmodDocument& doc) {
    edit(doc, "New theme", at(FmodPlace::Music, 0), [&](FdpMusic& m) { return at(FmodPlace::Theme, fdp_add_theme(m)); });
}

void duplicateTheme(FmodDocument& doc, uint32_t theme) {
    edit(doc, "Duplicate theme " + themeName(doc.music(), theme), at(FmodPlace::Theme, theme), [&](FdpMusic& m) { return at(FmodPlace::Theme, fdp_copy_theme(m, theme)); });
}

void deleteTheme(FmodDocument& doc, uint32_t theme) {
    edit(doc, "Delete theme " + themeName(doc.music(), theme), at(FmodPlace::Theme, theme), [&](FdpMusic& m) {
        fdp_remove_theme(m, theme);
        return at(FmodPlace::Music, 0);
    });
}

namespace {
const FdpMusicTheme* themeAround(const FdpMusic& m, uint32_t segment) {
    const auto* s = fdp_segment(m, segment);
    return s ? fdp_theme(m, s->sgmd.theme_id) : nullptr;
}
FdpMusicTheme& themeOf(FdpMusic& m, uint32_t segment) { return there(fdp_theme(m, there(fdp_segment(m, segment)).sgmd.theme_id)); }
}

bool canMoveStart(const FmodDocument& doc, uint32_t segment, int by) {
    const auto* t = themeAround(doc.music(), segment);
    return t && canMove(placeIn(t->thmd.start_sequence_ids, segment), t->thmd.start_sequence_ids.size(), by);
}

void moveStart(FmodDocument& doc, uint32_t segment, int by) {
    if (!canMoveStart(doc, segment, by)) return;
    edit(doc, "Priority of start segment " + segmentName(doc.music(), segment), at(FmodPlace::Segment, segment), [&](FdpMusic& m) {
        auto& t = themeOf(m, segment);
        const size_t i = placeIn(t.thmd.start_sequence_ids, segment), k = size_t(int(i) + by);
        std::swap(t.thmd.start_sequence_ids[i], t.thmd.start_sequence_ids[k]);
        std::swap(t.start_conditions.at(i), t.start_conditions.at(k));
        return at(FmodPlace::Segment, segment);
    });
}

void setStartCondition(FmodDocument& doc, uint32_t segment, const std::vector<FdpMusicCondition>& condition) {
    edit(doc, "Condition of start segment " + segmentName(doc.music(), segment), at(FmodPlace::Segment, segment), [&](FdpMusic& m) {
        auto& t = themeOf(m, segment);
        const size_t i = placeIn(t.thmd.start_sequence_ids, segment);
        if (i >= t.start_conditions.size()) throw failure("The segment is no start segment of its theme.");
        t.start_conditions[i] = condition;
        return at(FmodPlace::Segment, segment);
    });
}

// ── segments ────────────────────────────────────────────────────────────────

void createSegment(FmodDocument& doc, uint32_t theme, const std::string& bank, uint32_t sample) {
    const bool file = !bank.empty();
    const FevMdSmp smp = file ? sampleOf(doc, bank, sample) : FevMdSmp{};
    const std::string name = file ? fileOf(doc, bank, sample) : std::string();
    edit(doc, "New segment", at(FmodPlace::Theme, theme), [&](FdpMusic& m) {
        const uint32_t id = fdp_add_segment(m, theme);
        auto& s = *fdp_segment(m, id);
        if (file) {
            putFile(s, 0, true, smp, name);
            s.sgmd.length_seconds = doc.segmentLength(s);
        }
        // Without one a theme could never start.
        if (there(fdp_theme(m, theme)).thmd.start_sequence_ids.empty()) fdp_set_start_segment(m, id, true);
        return at(FmodPlace::Segment, id);
    });
}

void duplicateSegment(FmodDocument& doc, uint32_t segment) {
    edit(doc, "Duplicate segment " + segmentName(doc.music(), segment), at(FmodPlace::Segment, segment), [&](FdpMusic& m) { return at(FmodPlace::Segment, fdp_copy_segment(m, segment)); });
}

namespace {
QString several(const FmodDocument& doc, const QList<uint32_t>& segments) {
    return segments.size() == 1 ? "segment " + segmentName(doc.music(), segments[0]) : QString("%1 segments").arg(segments.size());
}
}

void deleteSegments(FmodDocument& doc, const QList<uint32_t>& segments) {
    if (segments.isEmpty()) return;
    const auto* theme = themeAround(doc.music(), segments[0]);
    const FmodPlace then = theme ? at(FmodPlace::Theme, theme->thmd.theme_id) : at(FmodPlace::Music, 0);
    edit(doc, "Delete " + several(doc, segments), at(FmodPlace::Segment, segments[0]), [&](FdpMusic& m) {
        for (const uint32_t s : segments) fdp_remove_segment(m, s);
        return then;
    });
}

void moveSegments(FmodDocument& doc, const QList<uint32_t>& segments, uint32_t theme) {
    if (segments.isEmpty()) return;
    edit(doc, "Move " + several(doc, segments), at(FmodPlace::Segment, segments[0]), [&](FdpMusic& m) {
        for (const uint32_t s : segments)
            if (there(fdp_segment(m, s)).sgmd.theme_id != theme) fdp_move_segment(m, s, theme);
        return at(FmodPlace::Segment, segments[0]);
    });
}

void setStart(FmodDocument& doc, uint32_t segment, bool start) {
    edit(doc, QString(start ? "Start with %1" : "Do not start with %1").arg(segmentName(doc.music(), segment)), at(FmodPlace::Segment, segment), [&](FdpMusic& m) {
        fdp_set_start_segment(m, segment, start);
        return at(FmodPlace::Segment, segment);
    });
}

void setEnd(FmodDocument& doc, uint32_t segment, bool end) {
    edit(doc, QString(end ? "End with %1" : "Do not end with %1").arg(segmentName(doc.music(), segment)), at(FmodPlace::Segment, segment), [&](FdpMusic& m) {
        fdp_set_end_segment(m, segment, end);
        return at(FmodPlace::Segment, segment);
    });
}

void setTimeline(FmodDocument& doc, const QList<uint32_t>& segments, uint32_t timeline) {
    if (segments.isEmpty()) return;
    edit(doc, "Timeline of " + several(doc, segments), at(FmodPlace::Segment, segments[0]), [&](FdpMusic& m) {
        for (const uint32_t s : segments) there(fdp_segment(m, s)).sgmd.timeline_id = timeline;
        return at(FmodPlace::Segment, segments[0]);
    });
}

void setSteps(FmodDocument& doc, uint32_t segment, uint32_t steps) {
    edit(doc, "Beats of " + segmentName(doc.music(), segment), at(FmodPlace::Segment, segment), [&](FdpMusic& m) {
        there(fdp_segment(m, segment)).sgmd.step_sequence = steps;
        return at(FmodPlace::Segment, segment);
    });
}

namespace {
void changeFiles(FmodDocument& doc, uint32_t segment, int file, const QString& what, const std::function<int(FdpMusicSegment&)>& change) {
    edit(doc, what + " " + segmentName(doc.music(), segment), at(FmodPlace::Segment, segment, file), [&](FdpMusic& m) {
        auto& s = there(fdp_segment(m, segment));
        // A file without a stored name has none to keep in step with.
        s.files.resize(s.samples.size());
        const int now = change(s);
        s.sgmd.length_seconds = doc.segmentLength(s);
        return at(FmodPlace::Segment, segment, now);
    });
}
}

void addSegmentFile(FmodDocument& doc, uint32_t segment, const std::string& bank, uint32_t sample) {
    const auto smp = sampleOf(doc, bank, sample);
    const auto name = fileOf(doc, bank, sample);
    changeFiles(doc, segment, -1, "Add file to", [&](FdpMusicSegment& s) {
        putFile(s, s.samples.size(), true, smp, name);
        return int(s.samples.size()) - 1;
    });
}

void setSegmentFile(FmodDocument& doc, uint32_t segment, int file, const std::string& bank, uint32_t sample) {
    const auto smp = sampleOf(doc, bank, sample);
    const auto name = fileOf(doc, bank, sample);
    changeFiles(doc, segment, file, "Other file in", [&](FdpMusicSegment& s) {
        putFile(s, size_t(file), false, smp, name);
        return file;
    });
}

bool canMoveFile(const FmodDocument& doc, uint32_t segment, int file, int by) {
    const auto* s = fdp_segment(doc.music(), segment);
    return s && file >= 0 && canMove(size_t(file), s->samples.size(), by);
}

void moveSegmentFile(FmodDocument& doc, uint32_t segment, int file, int by) {
    if (!canMoveFile(doc, segment, file, by)) return;
    edit(doc, "Order of the files in " + segmentName(doc.music(), segment), at(FmodPlace::Segment, segment, file), [&](FdpMusic& m) {
        auto& s = there(fdp_segment(m, segment));
        std::swap(s.samples[size_t(file)], s.samples[size_t(file + by)]);
        std::swap(s.files.at(size_t(file)), s.files.at(size_t(file + by)));
        return at(FmodPlace::Segment, segment, file + by);
    });
}

void removeSegmentFile(FmodDocument& doc, uint32_t segment, int file) {
    changeFiles(doc, segment, file, "Remove file from", [&](FdpMusicSegment& s) {
        s.samples.erase(s.samples.begin() + file);
        s.files.erase(s.files.begin() + file);
        return -1;
    });
}

// ── links ───────────────────────────────────────────────────────────────────

void createLink(FmodDocument& doc, uint32_t from, uint32_t to) {
    edit(doc, QString("Link %1 to %2").arg(segmentName(doc.music(), from), segmentName(doc.music(), to)), at(FmodPlace::Segment, from), [&](FdpMusic& m) { return at(FmodPlace::Link, fdp_add_link(m, from, to)); });
}

void setLinkEnd(FmodDocument& doc, uint32_t link, uint32_t to) {
    edit(doc, "Link to " + segmentName(doc.music(), to), at(FmodPlace::Link, link), [&](FdpMusic& m) {
        there(fdp_link(m, link)).lnkd.end_segment_id = to;
        return at(FmodPlace::Link, link);
    });
}

void setLinkStart(FmodDocument& doc, uint32_t link, uint32_t from) {
    edit(doc, "Link from " + segmentName(doc.music(), from), at(FmodPlace::Link, link), [&](FdpMusic& m) {
        fdp_set_link_start(m, link, from);
        return at(FmodPlace::Link, link);
    });
}

void setLinkCondition(FmodDocument& doc, uint32_t link, const std::vector<FdpMusicCondition>& condition) {
    edit(doc, "Condition of link", at(FmodPlace::Link, link), [&](FdpMusic& m) {
        there(fdp_link(m, link)).condition = condition;
        return at(FmodPlace::Link, link);
    });
}

bool canMoveLink(const FmodDocument& doc, uint32_t link, int by) {
    const auto from = doc.music().links_from.find(fdp_link_start(doc.music(), link));
    return from != doc.music().links_from.end() && canMove(placeIn(from->second, link), from->second.size(), by);
}

void moveLink(FmodDocument& doc, uint32_t link, int by) {
    if (!canMoveLink(doc, link, by)) return;
    edit(doc, "Priority of link", at(FmodPlace::Link, link), [&](FdpMusic& m) {
        auto& list = m.links_from.at(fdp_link_start(m, link));
        const size_t i = placeIn(list, link);
        std::swap(list[i], list[size_t(int(i) + by)]);
        return at(FmodPlace::Link, link);
    });
}

void deleteLink(FmodDocument& doc, uint32_t link) {
    const uint32_t from = fdp_link_start(doc.music(), link);
    edit(doc, "Delete link", at(FmodPlace::Link, link), [&](FdpMusic& m) {
        fdp_remove_link(m, link);
        return at(FmodPlace::Segment, from);
    });
}

} // namespace audio_editor
