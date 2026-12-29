#pragma once
// Plays interactive music as the game's FMOD does: cues ask for themes, and segments follow each
// other by the links. No sound output of its own.
//
// Everything here was measured with that FMOD, except what says "our choice".

#include "audio_source.h"
#include "event_playback.h"

#include "fmod/fdp/fdp_music.h"

#include <deque>
#include <mutex>
#include <set>

namespace audio_editor {

// The sounds of the segments' files, by bank and place. A file without one is silent.
using MusicSounds = std::map<std::pair<std::string, uint32_t>, std::shared_ptr<const BankSound>>;

// What can play once this theme was asked for: its start segments and all that links lead to.
std::set<uint32_t> segmentsFrom(const lu::assets::FdpMusic& music, uint32_t theme);

class MusicPlayback : public AudioSource {
public:
    MusicPlayback(std::shared_ptr<const lu::assets::FdpMusic> music, uint32_t rate, Random random);

    void addSounds(const MusicSounds& sounds);

    void beginCue(uint32_t cue);   // nothing if it is active already
    void endCue(uint32_t cue);
    void promptCue(uint32_t cue);  // begins and ends it at once
    void setParameter(uint32_t parameter, float value);  // 0 until then

    // One segment that sounds.
    struct Playing {
        uint32_t segment = 0, theme = 0;
        double seconds = 0, length = 0;
        double volume = 1;             // of its fade
        bool concurrent = false;
        uint32_t next = 0, link = 0;   // decided already; link 0: a transition between themes
        double nextIn = 0;             // seconds
        QString file;
    };
    struct State {
        double seconds = 0;
        std::vector<Playing> playing;
        std::vector<uint32_t> cues;    // active, in the order they began
        uint32_t target = 0;           // the sequenced theme asked for last
        uint32_t waiting = 0;          // a theme that has not begun yet
        std::map<uint32_t, float> parameters;
    };
    State state() const;

    struct Step {
        int64_t frame;                 // when it starts to sound
        uint32_t segment, link;
        size_t file;                   // place in the segment's list
        double from;                   // seconds into the segment
    };
    std::vector<Step> steps() const;   // the last ones

    void render(float* stereo, size_t frames) override;
    bool playing() const override { return true; }  // a cue can start it again at any time

private:
    using Frames = int64_t;
    struct Segment {
        const lu::assets::FdpMusicSegment* data = nullptr;
        Frames length = 0;
        // Where links can leave it: frames and which kinds of link. The last one is its end.
        std::vector<std::pair<Frames, uint32_t>> points;
        std::vector<const lu::assets::FdpMusicLink*> links;  // by priority
        bool ends = false;             // an end segment of its theme
    };
    struct Theme {
        const lu::assets::FdpMusicTheme* data = nullptr;
        bool concurrent = false;
    };
    // A segment at a time: the start is where its first frame would be.
    struct Go {
        uint32_t segment = 0, link = 0;
        Frames start = 0, from = 0;
        std::shared_ptr<PlayList> list;
        size_t file = 0;
        const BankSound* sound = nullptr;
        bool scheduled = false;
    };
    // Segments one after another.
    struct Line {
        uint32_t theme = 0;            // of a concurrent one: the theme it is for; else 0
        Go now, next;
        size_t point = 0;              // the next one to decide at
        double volume = 1, change = 0; // a fade: per frame
    };
    // For the theme's default transition. One that is not armed yet can be called off.
    struct Waiting { uint32_t theme = 0; Frames armed = 0; };

    uint32_t themeOf(uint32_t segment) const;
    const Theme* themeOfCue(uint32_t cue) const;
    void begin(uint32_t cue);
    void end(uint32_t cue);
    void setTarget(uint32_t before);
    uint32_t target() const;             // the last active cue's sequenced theme; 0: none
    uint32_t target(const Line& line) const;
    bool holds(const std::vector<lu::assets::FdpMusicCondition>& condition, uint32_t target) const;
    uint32_t startOf(uint32_t theme, uint32_t target) const;  // 0: no start segment's condition holds
    Go go(uint32_t segment, uint32_t link, Frames at);
    Frames soon(uint32_t segment) const;  // the earliest it can start
    Frames nextPoint(const Line& line, Frames from, lu::assets::FevThemeQuantization quantization) const;
    Frames changesAt(const Line& line) const;
    void transition();
    void decide(Line& line);
    void update();
    Line* main();                        // the sequenced one that began last
    void mix(Line& line, float* stereo, size_t frames);
    Frames frames(double seconds) const;

    mutable std::mutex mutex_;
    std::shared_ptr<const lu::assets::FdpMusic> music_;
    const double rate_;
    Random random_;
    MusicSounds sounds_;
    std::map<uint32_t, Segment> segments_;
    std::map<uint32_t, Theme> themes_;
    std::map<uint32_t, float> parameters_;
    std::map<uint32_t, std::shared_ptr<PlayList>> shared_;  // of play modes that go on for ever
    std::map<uint32_t, Frames> timelines_;                  // where those in use began
    std::vector<uint32_t> cues_;
    std::vector<Line> lines_, coming_;
    Waiting waiting_;
    uint32_t queued_ = 0;              // the segment that comes at the next end, in place of links
    std::deque<Step> steps_;
    double volume_ = 1;
    Frames now_ = 0;
};

} // namespace audio_editor
