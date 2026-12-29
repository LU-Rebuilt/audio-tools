#include "fmod_properties.h"

#include "event_plan.h"

#include <QHash>
#include <QSet>

#include <algorithm>

namespace audio_editor {

using lu::assets::FmodNode;

namespace {

// "08001800", the bytes as they are in the file, as a number.
uint32_t littleEndian(const QString& hex) {
    const QByteArray b = QByteArray::fromHex(hex.toLatin1());
    uint32_t v = 0;
    for (qsizetype i = std::min<qsizetype>(b.size(), 4) - 1; i >= 0; --i) v = v << 8 | uint8_t(b[i]);
    return v;
}

const QSet<QString>& storedNumbers() {
    static const QSet<QString> names = {
        "mode flags", "event flags", "flags", "flags 2", "simple event word", "category count", "effect index", "fade in flag",
        "fade out flag", "volume randomization method", "pitch randomization method", "envelopes", "checksum (its list of samples)",
        "max instances", "parent effect", "enabled", "own transition",
        // Of a reverb definition: Designer has no settings for them.
        "room rolloff", "instance", "environment", "environment size", "environment diffusion", "room LF (2)", "decay LF ratio", "echo time",
        "echo depth", "modulation time", "modulation depth", "air absorption HF", "LF reference (2)", "reflections pan 0", "reflections pan 1",
        "reflections pan 2", "reverb pan 0", "reverb pan 1", "reverb pan 2"};
    return names;
}

// The mode of a sound's loop, whose number also has the autopitch bit.
QString loopMode(const QString& value) {
    static const char* modes[] = {"loop and cutoff", "oneshot", "loop and play to end"};
    bool number = false;
    const uint32_t m = value.toUInt(&number);
    return number && (m & 0xff) < 3 ? modes[m & 0xff] : value;
}

Property describe(const FmodNode& node, int part, int sound, int effect = -1) {
    auto entry = [&](const QString& kind, const char* field, const QString& value) {
        const Setting* s = findSetting(kind, field);
        return Property{s->name, value, {}, s, part, sound};
    };
    auto yesNo = [](bool yes) { return QString(yes ? "yes" : "no"); };
    const QString kind = QString::fromStdString(node.kind);
    Property p{kind.left(1).toUpper() + kind.mid(1) + ": " + QString::fromStdString(node.name), {}, {}, nullptr, part, sound, kind, effect};
    Property raw{"As stored in the file", {}, {}};
    if (kind == "layer") p.name = "Layer " + QString::fromStdString(node.name);
    for (const auto& f : node.fields) {
        const QString name = QString::fromStdString(f.name);
        const QString value = QString::fromStdString(f.value);
        if (storedNumbers().contains(name)) {
            // Settings that are bits of such a number.
            if (kind == "event" && name == "mode flags") {
                const uint32_t m = littleEndian(value);
                p.children.append(entry(kind, "rolloff", (m & 0x04000000) ? "Custom" : (m & 0x00200000) ? "Linear" : "Logarithmic"));
                p.children.append(entry(kind, "3D position", (m & 0x00040000) ? "Head relative" : "World relative"));
                p.children.append(entry(kind, "ignore geometry", yesNo(m & 0x40000000)));
            } else if (kind == "event" && name == "event flags") {
                const uint32_t m = littleEndian(value);
                p.children.append(entry(kind, "pitch randomization units", (m & 0x80000000u) ? "Tones" : (m & 0x40000000u) ? "Semitones" : "Octaves"));
            } else if (kind == "parameter" && name == "flags") {
                const uint32_t m = littleEndian(value);
                p.children.append({"Primary", (m & 1) ? "yes" : "no", {}});
                p.children.append(entry(kind, "loop mode", (m & 4) ? "Oneshot and stop event" : (m & 8) ? "Loop" : "Oneshot"));
                p.children.append(entry(kind, "key off on silence", yesNo(m & 0x40)));
            } else if (kind == "effect" && name == "flags") {
                const uint32_t m = value.toUInt();
                p.children.append({"Mute", (m & 1) ? "yes" : "no", {}});
            }
            raw.children.append({name, value, {}});
            continue;
        }
        if (kind == "sound" && name == "loop mode") {
            bool bits = false;
            const uint32_t m = value.toUInt(&bits);
            p.children.append(entry(kind, "loop mode", loopMode(value)));
            p.children.append(entry(kind, "autopitch follows", bits && (m & 0x200) ? "the layer's" : "the event's primary"));
            continue;
        }
        if (kind == "segment" && name == "time signature") {
            p.children.append(entry(kind, "beats", value.section('/', 0, 0)));
            p.children.append(entry(kind, "beat value", value.section('/', 1)));
            continue;
        }
        if (kind == "sound" && name == "autopitch parameter") {
            raw.children.append({name, value, {}});
            continue;
        }
        // They follow from where the sounds lie.
        if (kind == "sound" && name.startsWith("fade ") && name.endsWith(" length")) {
            raw.children.append({name, value, {}});
            continue;
        }
        if (name == "parameter" && value == "-1") {
            p.children.append({"Parameter", "none", {}});
            continue;
        }
        if (name == "GUID") {
            p.children.prepend({name, value, {}});  // what the game knows the event by
            continue;
        }
        const Setting* setting = findSetting(kind, name);
        p.children.append({setting ? setting->name : name.left(1).toUpper() + name.mid(1), shownValue(kind, name, value), {}, setting, part, sound});
    }
    if (kind == "waveform" && node.name == "programmer sound")
        p.children.append({"Sound", "whatever the game hands to FMOD when the event plays: the file does not say what", {}});
    // What belongs to an event or a sound definition; the rest are objects of their own.
    static const QSet<QString> parts = {"parameter", "layer", "sound", "effect", "waveform", "file"};
    QHash<QString, int> count;
    for (const auto& c : node.children) {
        const QString below = QString::fromStdString(c.kind);
        const int place = count[below]++;
        if (parts.contains(below) || kind == "scene") p.children.append(below == "sound" ? describe(c, part, place) : below == "effect" ? describe(c, part, -1, place) : describe(c, place, -1));
    }
    if (!raw.children.isEmpty()) p.children.append(raw);
    return p;
}

} // namespace

// A waveform stands for itself in the project's tree; the view knows which one it is.
Property describe(const FmodNode& node) { return describe(node, -1, -1); }

QString shownValue(const QString& kind, const QString& field, const QString& value) {
    const Setting* s = findSetting(kind, field);
    if (!s || s->unit == Unit::Text || s->unit == Unit::Choice) return value;
    bool ok = false;
    const double v = value.toDouble(&ok);
    return ok ? s->text(v) : value;
}

QList<ShownChange> shownChanges(const std::vector<lu::assets::FmodChange>& changes) {
    static const QStringList kinds = [] {
        QStringList k;
        for (const Setting& s : allSettings())
            if (!k.contains(s.kind)) k << s.kind;
        // "sound definition x" is no "sound".
        std::sort(k.begin(), k.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
        return k;
    }();
    QList<ShownChange> out;
    for (const auto& c : changes) {
        ShownChange s;
        s.object = QString::fromStdString(c.object);
        const QString field = QString::fromStdString(c.field), before = QString::fromStdString(c.before), after = QString::fromStdString(c.after);
        const QString last = s.object.mid(s.object.lastIndexOf(" / ") + (s.object.contains(" / ") ? 3 : 0));
        QString kind;
        for (const QString& k : kinds)
            if (kind.isEmpty() && last.startsWith(k + " ")) kind = k;
        if (field.isEmpty()) {
            s.setting = c.type == lu::assets::FmodChange::Type::Added ? "added" : c.type == lu::assets::FmodChange::Type::Removed ? "removed" : "moved";
            out.append(s);
            continue;
        }
        const Setting* setting = findSetting(kind, field);
        s.setting = setting ? setting->name : field;
        s.before = shownValue(kind, field, before);
        s.after = shownValue(kind, field, after);
        // Samples only get another number when one before them is added or deleted.
        if (field == "parameter")
            for (QString* v : {&s.before, &s.after})
                if (*v == "-1") *v = "none";
        s.minor = storedNumbers().contains(field) || c.editor_only || (kind == "waveform" && field == "place in bank") ||
                  // These follow from what is in the event, and where.
                  (kind == "event" && field == "type") || (kind == "sound" && field.startsWith("fade ") && field.endsWith(" length"));
        if (kind == "sound" && field == "loop mode") {
            s.before = loopMode(before);
            s.after = loopMode(after);
            if (s.before == s.after) continue;  // "autopitch parameter" is in the list too
        }
        out.append(s);
        for (const Setting& b : allSettings()) {
            if (b.kind != kind || b.bitsOf != field) continue;
            auto text = [&](const QString& hex) {
                lu::assets::FevEvent e;
                e.parameters.emplace_back();
                auto& raw = field == "mode flags" ? e.threed_flags.raw : field == "event flags" ? e.event_flags.raw : e.parameters[0].flags.raw;
                const uint32_t v = littleEndian(hex);
                for (int i = 0; i < 4; ++i) raw[i] = uint8_t(v >> (8 * i));
                FmodObject o;
                o.event = &e;
                o.part = 0;
                return b.text(b.get(o));
            };
            if (const QString x = text(before), y = text(after); x != y) out.append({s.object, b.name, x, y, false});
        }
    }
    return out;
}

} // namespace audio_editor
