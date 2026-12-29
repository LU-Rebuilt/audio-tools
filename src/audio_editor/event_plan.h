#pragma once
// What an FMOD event plays, taken out of the project: every sound is decoded, every number is
// in the unit it is used in. Playing it (event_playback.h) then needs no document.
//
// The rules are those of the client's FMOD (4.32.06), heard from it with one event for each and
// compared with what event_playback.h makes of the same events. Where this program is simpler, or
// a rule could not be heard, `approximated` says so. What is not heard at all is in `notPlayed`.

#include "fsb_banks.h"

#include "fmod/fdp/fdp_music.h"
#include "fmod/fev/fev_edit.h"

#include <QStringList>

namespace audio_editor {

class FmodDocument;

struct EventChoice {  // one waveform of a sound definition
    std::shared_ptr<const BankSound> sound;  // nothing: "don't play", or what cannot be played
    uint32_t weight = 0;
    int tone = -1;     // else FMOD's own tone of this shape, which never ends by itself
    double hertz = 0;
};

struct EventSound {  // one sound on a layer
    // Where on the layer's parameter it sounds, 0 to 1.
    double from = 0, to = 1;
    // Where it fades against the sounds it overlaps with; fadeInEnd = from: not at all.
    double fadeInEnd = 0, fadeOutStart = 1;
    uint32_t fadeInType = 2, fadeOutType = 2;
    bool loop = false;       // else it plays once each time the parameter comes in
    bool cutOff = false;     // a loop ends when the parameter leaves, not at its end
    double volume = 1;       // of the sound and its definition
    double octaves = 0;
    double volumeLow = 1, volumeHigh = 1;    // chance: a factor between these, for every sound
    double octavesLow = 0, octavesHigh = 0;  // and a pitch between these
    enum class PitchChance { EverySound, WhenTriggered, EventStart } pitchChance = PitchChance::EverySound;
    double fineTune = 0;                     // Hz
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

// One of FMOD's effect units, which works on all sounds of a layer together.
struct EventEffect {
    struct Setting {
        int number;
        EventCurve curve;
        const lu::assets::FevEffectCurve* range;
        uint32_t mapping;
    };
    std::string name;
    std::vector<Setting> settings;
};

struct EventLayer {
    int parameter = -1;  // none: always on
    std::vector<EventSound> sounds;
    std::vector<EventCurve> volume, pitch;
    std::vector<EventCurve> occlusion;  // how much quieter: 1 is silent
    std::vector<EventCurve> panLevel;   // in place of the event's
    std::vector<EventCurve> pan;        // 0 right, 1 left
    std::vector<EventCurve> front, center, rear;     // Speaker Level, in place of the event's levels
    std::vector<EventCurve> toTheSide, toTheFront;   // Surround pan: 0 left or back, 1 right or front
    std::vector<EventCurve> gains;                   // Channel Mix and the dry part of Reverb Balance
    std::vector<EventCurve> startAt;                 // Time offset
    std::vector<EventCurve> intensity;               // of spawning, 1: four times as often
    std::vector<EventEffect> effects;                // one after the other
};

// How much of a sound's left and right side comes out left and right.
struct Sides {
    double leftToLeft = 1, leftToRight = 0, rightToLeft = 0, rightToRight = 1;
};

// How loud each speaker is, before two of them have to do.
struct Speakers {
    double left = 1, right = 1, center = 0, rearLeft = 0, rearRight = 0;
};

struct EventParameter {
    QString name;
    double minimum = 0, maximum = 1;
    double velocity = 0, seek = 0;  // of the whole range, a second
    // StopEvent: stays too, and the event ends as soon as nothing sounds.
    enum class AtEnd { Stay, Loop, StopEvent } atEnd = AtEnd::Stay;
    bool distance = false;          // set by the distance to the listener
    std::vector<double> sustain;    // waits here until the key is let go
};

struct EventPlan {
    QString name;
    double volume = 1, volumeRandom = 0;     // loses up to this share
    double octaves = 0, octavesRandom = 0;
    double octavesStep = 0;                  // chance goes by steps of this from the lowest; 0: any value
    double fadeIn = 0, fadeOut = 0;          // seconds
    bool oneshot = false;
    enum class Rolloff { None, Logarithmic, Linear } rolloff = Rolloff::None;
    double minDistance = 0, maxDistance = 0;
    bool inSpace = false;                    // 3D: its direction is heard as far as the pan level says
    double panLevel = 1;                     // 1: all of it, 0: none, as a 2D event
    Speakers speakers;                       // of a 2D event, or the 2D share in space
    double intensity = 1;                    // spawns this many times as often
    double farthest = 0;                     // for a slider; 0: distance changes nothing
    std::vector<EventParameter> parameters;
    std::vector<EventLayer> layers;
    double nearest = 0;                      // no sound of it is nearer than this
    QStringList notPlayed, approximated;
    // What its place in the world does besides the volume over the distance. None of it is heard,
    // and only what the settings make audible is here.
    QStringList position;
    QStringList problems;                    // missing banks and samples
    int sounds = 0;                          // that could be read
};

// A single sound, once or in a loop.
std::shared_ptr<const EventPlan> planSample(std::shared_ptr<const BankSound> sound, bool loop);

// `Look` only checks that the banks are there: quick, for showing the notes. It plays nothing.
enum class Sounds { Look, Decode };
std::shared_ptr<const EventPlan> planEvent(FmodDocument& document, const lu::assets::FevEvent& event, Sounds sounds = Sounds::Decode);

// One go of a sound definition, as if an event without settings of its own played it.
std::shared_ptr<const EventPlan> planDefinition(FmodDocument& document, uint16_t index, Sounds sounds = Sounds::Decode);

// One file of a music segment, picked by its play mode.
std::shared_ptr<const EventPlan> planSegment(FmodDocument& document, const lu::assets::FdpMusicSegment& segment, Sounds sounds = Sounds::Decode);

} // namespace audio_editor
