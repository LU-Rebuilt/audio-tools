#pragma once
// What an FMOD event plays, taken out of the project: every sound is decoded, every number is
// in the unit it is used in. Playing it (event_playback.h) then needs no document.
//
// The .fev holds settings, not rules. Where neither the format's description in lu-assets nor
// the values themselves say how FMOD uses one, the plan follows FMOD Designer's wording and
// says so in `approximated`. What is not heard at all is in `notPlayed`.

#include "fsb_banks.h"

#include "fmod/fev/fev_types.h"

#include <QStringList>

namespace audio_editor {

class FmodDocument;

struct EventChoice {  // one waveform of a sound definition
    std::shared_ptr<const BankSound> sound;  // nothing: "don't play", or what cannot be played
    uint32_t weight = 0;
};

struct EventSound {  // one sound on a layer
    // Where on the layer's parameter it sounds, 0 to 1.
    double from = 0, to = 1;
    // Where it fades against the sounds it overlaps with; fadeInEnd = from: not at all.
    double fadeInEnd = 0, fadeOutStart = 1;
    bool loop = false;       // else it plays once each time the parameter comes in
    bool cutOff = false;     // a loop ends when the parameter leaves, not at its end
    double volume = 1;       // of the sound and its definition
    double octaves = 0;
    double volumeRandom = 1;   // the lowest factor
    double octavesRandom = 0;  // more or less
    double delayMin = 0, delayMax = 0;   // seconds before it starts
    double spawnMin = 0, spawnMax = 0;   // seconds between sounds; 0: one sound, no spawning
    int spawnVoices = 1, spawnCount = 0; // at the same time; in all, 0 without end
    int pitchParameter = -1;             // speed follows this parameter
    double pitchReference = 1, pitchAtZero = 0;
    lu::assets::FevPlayMode mode = lu::assets::FevPlayMode::RANDOM;
    uint32_t definition = 0;
    QString name;
    std::vector<EventChoice> choices;
};

struct EventCurve {
    int parameter = 0;
    std::vector<lu::assets::FevEffectEnvelopePoint> points;  // by position
    double at(double x) const;
};

struct EventLayer {
    int parameter = -1;  // none: always on
    std::vector<EventSound> sounds;
    std::vector<EventCurve> volume, pitch;
};

struct EventParameter {
    QString name;
    double minimum = 0, maximum = 1;
    double velocity = 0, seek = 0;  // of the whole range, a second
    enum class AtEnd { Stay, Loop, StopEvent } atEnd = AtEnd::Stay;
    bool distance = false;          // set by the distance to the listener
    std::vector<double> sustain;    // waits here until the key is let go
};

struct EventPlan {
    QString name;
    double volume = 1, volumeRandom = 0;     // loses up to this share
    double octaves = 0, octavesRandom = 0;
    double fadeIn = 0, fadeOut = 0;          // seconds
    bool oneshot = false;
    enum class Rolloff { None, Logarithmic, Linear } rolloff = Rolloff::None;
    double minDistance = 0, maxDistance = 0;
    double farthest = 0;                     // for a slider; 0: distance changes nothing
    std::vector<EventParameter> parameters;
    std::vector<EventLayer> layers;
    QStringList notPlayed, approximated;
    QStringList problems;                    // missing banks and samples
    int sounds = 0;                          // that could be read
};

// A single sound, once or in a loop.
std::shared_ptr<const EventPlan> planSample(std::shared_ptr<const BankSound> sound, bool loop);

std::shared_ptr<const EventPlan> planEvent(FmodDocument& document, const lu::assets::FevEvent& event);

} // namespace audio_editor
