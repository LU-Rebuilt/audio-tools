#pragma once
// Plays an event's plan into a buffer.

#include "audio_source.h"
#include "event_plan.h"
#include "seq_timing.h"  // Random

#include "fmod/effects/fmod_effects.h"

#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace audio_editor {

// Where the sound definitions' lists are; some modes go on from there at the next play.
struct PlayList {
    size_t next = 0;
    int last = -1;
    std::vector<size_t> order;  // for shuffle
};
using PlayLists = std::map<uint32_t, PlayList>;  // by sound definition

// The next one of `count` (at least one) by the play mode; `weight` counts for random ones.
size_t pickNext(PlayList& list, lu::assets::FevPlayMode mode, size_t count, const std::function<double(size_t)>& weight, const Random& random);

class EventPlayback : public AudioSource {
public:
    // `lists` lives on between plays; it may be shared, as only one playback runs at a time.
    EventPlayback(std::shared_ptr<const EventPlan> plan, std::shared_ptr<PlayLists> lists, uint32_t rate, Random random);

    void setParameter(int index, double value);  // in the parameter's own unit
    void setDistance(double distance);
    void setDirection(double degrees);  // where a 3D event is: 0 ahead, 90 to the right
    void keyOff();     // on from a sustain point
    void stop();       // with the event's fade out

    struct State {
        bool playing = false;
        bool waiting = false;     // nothing sounds, but a parameter could start something
        bool sustained = false;
        double seconds = 0;
        std::vector<double> parameters;  // in their own units
        QStringList sounds;       // heard now
    };
    State state() const;

    void render(float* stereo, size_t frames) override;
    bool playing() const override;

private:
    struct Voice {
        const BankSound* sound = nullptr;
        std::optional<lu::assets::FmodOscillator> tone;  // neither: silence
        double hertz = 0;
        float last = 0, next = 0;          // of the tone
        int begun = 0;                     // frames of it that were heard
        bool sounds() const { return sound || tone; }
        QString name;
        double position = 0;               // frames of the sound
        double wait = 0;                   // seconds: a delay, or what is left of the silence
        double volume = 1, octaves = 0;    // drawn by chance
        bool loop = false, ending = false, done = false;
        bool fresh = true;                 // without a last piece
        double end = 1;                    // what is left of it while it is cut off
        Sides gain;                        // of the last piece
    };
    struct Running {
        bool inside = false;
        bool spawning = false;
        double nextSpawn = 0;
        int spawned = 0;
        double octaves = 0;  // by chance, for all its sounds
        std::vector<Voice> voices;
    };
    struct Parameter { double x = 0, target = 0; size_t passed = 0; bool sustained = false, seeking = false; };

    void piece(float* stereo, size_t frames);
    void moveParameters(double dt);
    Voice newVoice(const EventLayer& layer, const EventSound& s);
    const EventChoice* pick(const EventSound& s);
    void play(Voice& v, float* stereo, size_t frames, const Sides& gain, double speed, double fineTune);
    double valueOf(const std::vector<EventCurve>& curves, double otherwise) const;  // of the last one
    std::pair<double, double> twoSpeakers(const EventLayer& layer) const;  // left and right
    Sides sides(const EventLayer& layer, bool mono) const;
    bool mayGoOn() const;

    mutable std::mutex mutex_;
    std::shared_ptr<const EventPlan> plan_;
    std::shared_ptr<PlayLists> lists_;
    PlayLists own_;  // those that start over with the event
    const double rate_;
    Random random_;
    std::vector<Parameter> parameters_;
    std::vector<std::vector<Running>> layers_;
    double volume_ = 1, octaves_ = 0;
    std::vector<std::vector<std::unique_ptr<lu::assets::FmodEffect>>> effects_;  // of each layer
    double ringing_ = 0;  // seconds until an echo or the like can be thought over
    std::vector<float> layerSound_;
    double distance_ = 0, direction_ = 0;
    double seconds_ = 0;
    double fade_ = 1;
    bool playing_ = true, stopping_ = false, waiting_ = false;
    bool endsWhenSilent_ = false;
};

} // namespace audio_editor
