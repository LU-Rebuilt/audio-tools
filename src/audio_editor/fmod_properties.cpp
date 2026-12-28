#include "fmod_properties.h"

#include "event_plan.h"

#include <QHash>
#include <QSet>

#include <cmath>

namespace audio_editor {

using lu::assets::FmodNode;

namespace {

QString number(double v) { return QString::number(v, 'g', 6); }
QString decibels(double gain) { return gain > 0 ? number(20 * std::log10(gain)) + " dB" : "silent"; }

enum class As { Text, Gain, Loss, Octaves, Decibels, Ms, Seconds, Degrees, Hertz, Percent };

struct Rule { const char* kind; const char* field; const char* name; As as; };
const Rule kRules[] = {
    {"event", "volume", "Volume", As::Gain}, {"event", "volume randomization", "Volume randomization", As::Loss},
    {"event", "pitch", "Pitch", As::Octaves}, {"event", "pitch randomization", "Pitch randomization", As::Octaves},
    {"event", "cone outside volume", "Cone outside volume", As::Gain},
    {"event", "cone inside angle", "Cone inside angle", As::Degrees}, {"event", "cone outside angle", "Cone outside angle", As::Degrees},
    {"event", "reverb wet level", "Reverb wet level", As::Decibels}, {"event", "reverb dry level", "Reverb dry level", As::Decibels},
    {"event", "fade in (ms)", "Fade in time", As::Ms}, {"event", "fade out (ms)", "Fade out time", As::Ms},
    {"event", "speaker LR", "Speaker LB", As::Text}, {"event", "speaker RR", "Speaker RB", As::Text},
    {"event", "distance filter frequency", "Distance filter centre frequency", As::Hertz},
    {"category", "volume", "Volume", As::Gain}, {"category", "pitch", "Pitch", As::Octaves},
    {"sound definition", "volume", "Volume", As::Gain}, {"sound definition", "volume randomization", "Volume randomization", As::Gain},
    {"sound definition", "volume random min", "Volume random min", As::Gain}, {"sound definition", "volume random max", "Volume random max", As::Gain},
    {"sound definition", "pitch", "Pitch", As::Octaves}, {"sound definition", "pitch randomization", "Pitch randomization", As::Octaves},
    {"sound definition", "pitch random min", "Pitch random min", As::Octaves}, {"sound definition", "pitch random max", "Pitch random max", As::Octaves},
    {"sound definition", "spawn time min", "Spawn time min", As::Ms}, {"sound definition", "spawn time max", "Spawn time max", As::Ms},
    {"sound definition", "trigger delay min", "Trigger delay min", As::Ms}, {"sound definition", "trigger delay max", "Trigger delay max", As::Ms},
    {"sound definition", "max spawned sounds", "Maximum spawned sounds", As::Text},
    {"waveform", "length (ms)", "Length", As::Ms}, {"waveform", "frequency", "Frequency", As::Hertz},
    {"theme", "timeout", "Timeout", As::Ms}, {"theme", "crossfade (ms)", "Crossfade length", As::Ms},
    {"segment", "length (seconds)", "Length", As::Seconds}, {"segment", "tempo (BPM)", "Beats per minute", As::Text},
};

QString convert(const QString& text, As as) {
    bool ok = false;
    const double v = text.toDouble(&ok);
    if (!ok) return text;
    switch (as) {
    case As::Text: return text;
    case As::Gain: return decibels(v);
    case As::Loss: return decibels(1 - v);
    case As::Octaves: return number(v * 4) + " octaves";
    case As::Decibels: return number(v) + " dB";
    case As::Ms: return text + " ms";
    case As::Seconds: return text + " s";
    case As::Degrees: return text + "°";
    case As::Hertz: return text + " Hz";
    case As::Percent: return text + " %";
    }
    return text;
}

// "08001800", the bytes as they are in the file, as a number.
uint32_t littleEndian(const QString& hex) {
    const QByteArray b = QByteArray::fromHex(hex.toLatin1());
    uint32_t v = 0;
    for (qsizetype i = std::min<qsizetype>(b.size(), 4) - 1; i >= 0; --i) v = v << 8 | uint8_t(b[i]);
    return v;
}

} // namespace

Property describe(const FmodNode& node) {
    static const QSet<QString> stored = {
        "mode flags", "event flags", "flags", "flags 2", "simple event word", "category count", "effect index", "fade in flag",
        "fade out flag", "volume randomization method", "pitch randomization method", "envelopes", "checksum (its list of samples)",
        "max instances", "parent effect", "enabled"};
    const QString kind = QString::fromStdString(node.kind);
    Property p{kind.left(1).toUpper() + kind.mid(1) + ": " + QString::fromStdString(node.name), {}, {}};
    Property raw{"As stored in the file", {}, {}};
    if (kind == "layer") p.name = "Layer " + QString::fromStdString(node.name);
    for (const auto& f : node.fields) {
        const QString name = QString::fromStdString(f.name);
        const QString value = QString::fromStdString(f.value);
        if (stored.contains(name)) {
            // Settings that are bits of such a number.
            if (kind == "event" && name == "mode flags") {
                const uint32_t m = littleEndian(value);
                p.children.append({"Rolloff", (m & 0x04000000) ? "Custom" : (m & 0x00200000) ? "Linear" : "Logarithmic", {}});
                p.children.append({"3D position", (m & 0x00040000) ? "Head relative" : "World relative", {}});
                p.children.append({"Ignore geometry", (m & 0x40000000) ? "yes" : "no", {}});
            } else if (kind == "event" && name == "event flags") {
                const uint32_t m = littleEndian(value);
                p.children.append({"Pitch randomization units", (m & 0x80000000u) ? "Tones" : (m & 0x40000000u) ? "Semitones" : "Octaves", {}});
            } else if (kind == "parameter" && name == "flags") {
                const uint32_t m = littleEndian(value);
                p.children.append({"Primary", (m & 1) ? "yes" : "no", {}});
                p.children.append({"Loop mode", (m & 4) ? "Oneshot and stop event" : (m & 8) ? "Oneshot" : "Loop", {}});
                p.children.append({"Key off on silence", (m & 0x40) ? "yes" : "no", {}});
            } else if (kind == "effect" && name == "flags") {
                const uint32_t m = value.toUInt();
                if (const QString target = effectTarget(m); !target.isEmpty()) p.name = "Effect: " + target;
                p.children.append({"Mute", (m & 1) ? "yes" : "no", {}});
            }
            raw.children.append({name, value, {}});
            continue;
        }
        if (kind == "sound" && name == "loop mode") {
            static const char* modes[] = {"loop and cutoff", "oneshot", "loop and play to end"};
            // A bare number has the autopitch bit in it.
            bool bits = false;
            const uint32_t m = value.toUInt(&bits);
            p.children.append({"Loop mode", bits && (m & 0xff) < 3 ? modes[m & 0xff] : value, {}});
            p.children.append({"Autopitch parameter", bits && (m & 0x200) ? "the layer's" : "the event's primary", {}});
            continue;
        }
        if (kind == "sound" && name == "autopitch parameter") {
            raw.children.append({name, value, {}});
            continue;
        }
        // Designer has no such settings for a sound on a layer.
        if (kind == "sound" && (name == "volume randomization" || name == "pitch")) {
            raw.children.append({name, value, {}});
            continue;
        }
        if (name == "parameter" && value == "-1") {
            p.children.append({"Parameter", "none", {}});
            continue;
        }
        const Rule* rule = nullptr;
        for (const auto& r : kRules)
            if (kind == r.kind && name == r.field) rule = &r;
        p.children.append({rule ? QString(rule->name) : name.left(1).toUpper() + name.mid(1), rule ? convert(value, rule->as) : value, {}});
    }
    // What belongs to an event or a sound definition; the rest are objects of their own.
    static const QSet<QString> parts = {"parameter", "layer", "sound", "effect", "waveform", "file"};
    for (const auto& c : node.children)
        if (parts.contains(QString::fromStdString(c.kind)) || kind == "scene") p.children.append(describe(c));
    if (!raw.children.isEmpty()) p.children.append(raw);
    return p;
}

} // namespace audio_editor
