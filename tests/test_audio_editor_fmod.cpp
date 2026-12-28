// Tests of FMOD projects in the LU Audio Editor, on a project the test makes itself. With
// LU_FMOD_DIR set to a client's root or its res/audio they also open every .fev and .fsb below it,
// decode every sample and play every event. LU_FMOD_PART=2/4 takes the second of four parts, so
// that they can run side by side; LU_FMOD_LOG names a file for one line about each event.

#include "event_playback.h"
#include "fmod_document.h"
#include "fmod_samples.h"
#include "player.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <random>

using namespace audio_editor;
using namespace fmod_samples;

namespace {

void put(const QString& path, const QByteArray& data) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    ASSERT_EQ(f.write(data), data.size());
}

Random half() { return [] { return 0.5; }; }

class Fmod : public testing::Test {
protected:
    void SetUp() override {
        put(dir.filePath("test_bank.fsb"), bank(readFile(TEST_DATA "/tone.mp2")));
        load(project());
    }
    void load(const FevFile& f) {
        put(dir.filePath("Test.fev"), fev(f));
        doc = FmodDocument::open(dir.filePath("Test.fev"));
    }
    const FevEvent& ev(size_t i) { return doc->fev().event_groups[0].subgroups[0].events[i]; }
    // At 8000 frames a second a flat sample comes out as it went in.
    std::unique_ptr<EventPlayback> playback(const FevEvent& e, Random random = half()) {
        plan = planEvent(*doc, e);
        return std::make_unique<EventPlayback>(plan, lists, 8000, std::move(random));
    }
    static std::vector<float> take(EventPlayback& p, size_t frames) {
        std::vector<float> both(frames * 2), left;
        p.render(both.data(), frames);
        for (size_t i = 0; i < frames; ++i) left.push_back(both[i * 2]);
        return left;
    }
    static float peak(const std::vector<float>& v) {
        float most = 0;
        for (float x : v) most = std::max(most, std::abs(x));
        return most;
    }

    QTemporaryDir dir;
    std::unique_ptr<FmodDocument> doc;
    std::shared_ptr<const EventPlan> plan;
    std::shared_ptr<PlayLists> lists = std::make_shared<PlayLists>();
};

} // namespace

TEST_F(Fmod, OpensAndWritesTheSameBytes) {
    auto d = Document::open(dir.filePath("Test.fev"));
    EXPECT_FALSE(d->canEdit());
    EXPECT_FALSE(d->modified());
    EXPECT_EQ(d->bytes(), readFile(dir.filePath("Test.fev")));
    EXPECT_EQ(d->duplicate()->bytes(), d->bytes());
}

TEST_F(Fmod, ReadsBanksWithoutTheirAudio) {
    const auto& h = doc->banks().header("Test_Bank");  // another case than the file's name
    ASSERT_EQ(h.samples.size(), 3u);
    EXPECT_EQ(h.samples[2].name, "Tone");
    EXPECT_THROW(doc->banks().header("Other"), std::runtime_error);
    put(dir.filePath("broken.fsb"), QByteArray(200, 'x'));
    put(dir.filePath("short.fsb"), "FSB4");
    FsbBanks banks(dir.path());
    EXPECT_THROW(banks.header("broken"), std::exception);
    EXPECT_THROW(banks.header("short"), std::exception);
    put(dir.filePath("open.fsb"), bank(readFile(TEST_DATA "/tone.mp2"), false));
    EXPECT_EQ(FsbBanks(dir.path()).header("open").samples.size(), 3u);
}

TEST_F(Fmod, DecodesPcmAndMpeg) {
    const auto flat = doc->banks().sound("Test_Bank", 0);
    EXPECT_EQ(flat->pcm->frames(), 8000u);
    EXPECT_FLOAT_EQ(flat->pcm->samples[0], 0.5f);
    EXPECT_FLOAT_EQ(flat->pcm->samples[1], 0.5f);
    const auto tone = doc->banks().sound("Test_Bank", 2, 500);
    EXPECT_EQ(tone->pcm->rate, 22050u);
    EXPECT_NEAR(double(tone->end) / 22050, 0.5, 0.06);
    float most = 0;
    int crossings = 0;
    for (size_t i = 2000; i < 2000 + 4410; ++i) {  // 0.2 s
        most = std::max(most, std::abs(tone->pcm->samples[i * 2]));
        crossings += (tone->pcm->samples[i * 2] < 0) != (tone->pcm->samples[i * 2 + 2] < 0);
    }
    EXPECT_GT(most, 0.2f);
    EXPECT_NEAR(crossings, 176, 3);  // 440 Hz
    EXPECT_THROW(doc->banks().sound("Test_Bank", 3), std::runtime_error);
}

TEST_F(Fmod, SimpleEventPlaysOnceWithItsCategorysVolume) {
    auto p = playback(ev(0));
    EXPECT_TRUE(plan->problems.isEmpty());
    EXPECT_TRUE(plan->notPlayed.isEmpty()) << plan->notPlayed.join("; ").toStdString();
    EXPECT_TRUE(plan->approximated.isEmpty()) << plan->approximated.join("; ").toStdString();
    auto a = take(*p, 7900);
    EXPECT_NEAR(a[100], 0.25f, 1e-4);
    EXPECT_NEAR(a[7800], 0.25f, 1e-4);
    EXPECT_TRUE(p->playing());
    EXPECT_EQ(p->state().sounds, QStringList{"Flat"});
    take(*p, 400);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, LoopFollowsTheDistanceAndFadesOut) {
    auto p = playback(ev(1));
    EXPECT_DOUBLE_EQ(plan->farthest, 50);
    EXPECT_TRUE(plan->notPlayed.contains("Effect: FMOD Lowpass Simple"));
    take(*p, 1000);
    const float near = peak(take(*p, 8000));
    EXPECT_GT(near, 0.1f);
    EXPECT_TRUE(p->playing());
    p->setDistance(25);
    take(*p, 1000);
    EXPECT_NEAR(peak(take(*p, 4000)), near / 2, near * 0.05);
    p->setDistance(50);
    take(*p, 1000);
    EXPECT_LT(peak(take(*p, 1000)), 1e-3f);
    p->setDistance(0);
    take(*p, 1000);
    p->stop();
    take(*p, 1000);
    EXPECT_TRUE(p->playing());  // 0.2 s are 1600
    take(*p, 800);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, RolloffOfFmodsOwn) {
    FevEvent e = ev(0);
    e.threed_flags.mode_3d = true;
    setWord(e.threed_flags.raw, 0x00180010);
    auto p = playback(e);
    p->setDistance(20);
    EXPECT_NEAR(take(*p, 100)[50], 0.125f, 1e-3);
    setWord(e.threed_flags.raw, 0x00280010);
    p = playback(e);
    p->setDistance(55);
    EXPECT_NEAR(take(*p, 100)[50], 0.125f, 1e-3);
}

TEST_F(Fmod, ParameterStartsAndCutsSounds) {
    FevEvent e = event("Two");
    e.category.clear();
    e.event_flags = {};
    e.parameters.push_back(parameter("Speed", 100, 9));
    FevLayer l = layer(0);
    l.sound_instances.push_back(instance(0, FevSoundLoopMode::LOOP_AND_CUTOFF, 0, 0.5f));
    l.sound_instances.push_back(instance(1, FevSoundLoopMode::ONESHOT, 0.6f, 0.4f));
    e.layers.push_back(l);
    auto p = playback(e);
    EXPECT_NEAR(take(*p, 9000)[8500], 0.5f, 1e-4);  // over the loop's seam
    p->setParameter(0, 55);
    take(*p, 200);
    EXPECT_EQ(peak(take(*p, 800)), 0);
    EXPECT_TRUE(p->playing());
    EXPECT_TRUE(p->state().waiting);
    p->setParameter(0, 70);
    EXPECT_NEAR(take(*p, 1000)[500], 0.5f, 1e-4);
    EXPECT_DOUBLE_EQ(p->state().parameters[0], 70);
    take(*p, 8000);
    p->setParameter(0, 55);
    take(*p, 100);
    p->setParameter(0, 70);  // the next sound of the list
    EXPECT_NEAR(take(*p, 1000)[500], 0.25f, 1e-4);
}

TEST_F(Fmod, ParameterMovesByItself) {
    FevEvent e = event("Time");
    e.category.clear();
    e.parameters.push_back(parameter("Time", 2, 9, 0.5f));  // two seconds
    FevLayer l = layer(0);
    l.sound_instances.push_back(instance(1, FevSoundLoopMode::ONESHOT, 0.5f, 0.1f));
    e.layers.push_back(l);
    auto p = playback(e);
    EXPECT_EQ(peak(take(*p, 7800)), 0);
    EXPECT_TRUE(p->playing());
    EXPECT_NEAR(take(*p, 1000)[600], 0.5f, 1e-4);
    take(*p, 9000);
    EXPECT_FALSE(p->playing());
    // The same, but the event ends with the parameter.
    setWord(e.parameters[0].flags.raw, 5);
    e.parameters[0].velocity = 0.8f;
    p = playback(e);
    take(*p, 9900);
    EXPECT_TRUE(p->playing());
    take(*p, 400);
    EXPECT_FALSE(p->playing());
    // In a loop, and waiting at a sustain point.
    setWord(e.parameters[0].flags.raw, 3);
    e.parameters[0].velocity = 1;
    e.parameters[0].sustain_points = {0.25f};
    p = playback(e);
    take(*p, 8000);
    EXPECT_TRUE(p->state().sustained);
    EXPECT_NEAR(p->state().parameters[0], 0.5, 1e-6);
    p->keyOff();
    take(*p, 2600);
    EXPECT_FALSE(p->state().sustained);
    EXPECT_EQ(p->state().sounds.size(), 1);
}

TEST_F(Fmod, ChanceStaysInItsRange) {
    FevFile f = project();
    f.sound_definition_configs[0].volume_randomization = 0.25f;
    f.sound_definition_configs[0].pitch_randomization = 0.25f;  // an octave
    load(f);
    FevEvent e = ev(0);
    e.category.clear();
    auto p = playback(e, [] { return 0.0; });
    EXPECT_NEAR(take(*p, 100)[50], 0.5f, 1e-4);
    take(*p, 15000);
    EXPECT_TRUE(p->playing());  // half the speed
    p = playback(e, [] { return 1.0; });
    EXPECT_NEAR(take(*p, 100)[50], 0.125f, 1e-4);
    take(*p, 4000);
    EXPECT_FALSE(p->playing());
    EXPECT_FALSE(plan->approximated.isEmpty());
}

TEST_F(Fmod, PlayModesAndWeights) {
    FevFile f = project();
    auto& c = f.sound_definition_configs[0];
    auto& waves = f.sound_definitions[1].waveforms;
    waves[0].weight = 0;
    FevEvent e = event("Pick");
    e.category.clear();
    e.layers.push_back(layer());
    e.layers[0].sound_instances.push_back(instance(1, FevSoundLoopMode::ONESHOT));
    auto first = [&](Random r) { return take(*playback(e, std::move(r)), 100)[50]; };
    c.play_mode = FevPlayMode::RANDOM;
    load(f);
    for (double r : {0.0, 0.5, 0.99}) EXPECT_NEAR(first([r] { return r; }), 0.25f, 1e-4);
    waves[0].weight = 100;
    c.play_mode = FevPlayMode::RANDOM_NO_REPEAT;
    load(f);
    lists->clear();
    const float a = first(half()), b = first(half());
    EXPECT_NE(a, b);
    EXPECT_EQ(a, first(half()));
    c.play_mode = FevPlayMode::SEQUENTIAL;  // goes on at the next play
    load(f);
    lists->clear();
    EXPECT_NEAR(first(half()), 0.5f, 1e-4);
    EXPECT_NEAR(first(half()), 0.25f, 1e-4);
    c.play_mode = FevPlayMode::SEQUENTIAL_EVENT_RESTART;
    load(f);
    for (int i = 0; i < 2; ++i) EXPECT_NEAR(first(half()), 0.5f, 1e-4);
    c.play_mode = FevPlayMode::SHUFFLE;
    load(f);
    lists->clear();
    EXPECT_NE(first(half()), first(half()));
}

TEST_F(Fmod, SpawnsSounds) {
    FevFile f = project();
    auto& c = f.sound_definition_configs[0];
    c.spawn_time_min = c.spawn_time_max = 250;
    c.maximum_spawned_sounds = 2;
    c.spawn_count = 3;
    load(f);
    FevEvent e = event("Many");
    e.category.clear();
    e.layers.push_back(layer());
    e.layers[0].sound_instances.push_back(instance(0, FevSoundLoopMode::ONESHOT));
    auto p = playback(e);
    const auto v = take(*p, 6000);
    EXPECT_NEAR(v[1000], 0.5f, 1e-4);
    EXPECT_NEAR(v[3000], 1.0f, 1e-4);
    EXPECT_NEAR(v[5500], 1.0f, 1e-4);  // no more than two
    take(*p, 30000);
    EXPECT_FALSE(p->playing());
}

TEST_F(Fmod, SaysWhatIsMissing) {
    FevFile f = project();
    std::get<FevWavetableParams>(f.sound_definitions[0].waveforms[0].params).bank_name = "Gone";
    f.banks[0].name = "Gone";
    f.sound_definitions[2].waveforms[0].type = FevWaveformType::OSCILLATOR;
    f.sound_definitions[2].waveforms[0].params = FevOscillatorParams{};
    f.sound_definitions[1].waveforms.clear();
    load(f);
    auto p = playback(ev(0));
    ASSERT_EQ(plan->problems.size(), 1);
    EXPECT_TRUE(plan->problems[0].contains("Gone.fsb"));
    EXPECT_EQ(plan->sounds, 0);
    take(*p, 200);
    EXPECT_FALSE(p->playing());
    p = playback(ev(1));
    EXPECT_TRUE(plan->notPlayed.contains("Oscillator in /Tone"));
}

TEST_F(Fmod, PlayerTakesAnEvent) {
    Player player;
    auto sound = doc->banks().sound("Test_Bank", 1);
    auto p = std::make_shared<EventPlayback>(planSample(sound, false), lists, Player::rate(), half());
    player.play(p);
    for (int i = 0; i < 100 && p->playing(); ++i) { player.poll(); QThread::msleep(30); }
    EXPECT_FALSE(p->playing());
    auto loop = std::make_shared<EventPlayback>(planSample(sound, true), lists, Player::rate(), half());
    player.play(loop);
    QThread::msleep(700);
    EXPECT_TRUE(loop->playing());
    player.stop();
}

// ── a client's own files ────────────────────────────────────────────────────

namespace {

// The files of this part. The largest go round first, so that the parts take about as long.
QStringList clientFiles(const char* pattern) {
    const QString root = qEnvironmentVariable("LU_FMOD_DIR");
    QList<QPair<qint64, QString>> all;
    QDirIterator it(root, {pattern}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        all.append({-QFileInfo(f).size(), f});
    }
    std::sort(all.begin(), all.end());
    const QStringList part = qEnvironmentVariable("LU_FMOD_PART", "1/1").split('/');
    QStringList mine;
    for (qsizetype i = 0; i < all.size(); ++i)
        if (i % part.value(1).toInt() == part[0].toInt() - 1) mine << all[i].second;
    return mine;
}

} // namespace

TEST(RealFmod, EverySampleDecodes) {
    if (!qEnvironmentVariableIsSet("LU_FMOD_DIR")) GTEST_SKIP() << "LU_FMOD_DIR is not set";
    int banks = 0, samples = 0, silent = 0, failed = 0;
    for (const QString& path : clientFiles("*.fsb")) {
        FsbBanks set(QFileInfo(path).absolutePath());
        const std::string name = QFileInfo(path).completeBaseName().toStdString();
        ++banks;
        try {
            const auto count = set.header(name).samples.size();
            for (uint32_t i = 0; i < count; ++i) {
                ++samples;
                try {
                    const auto s = set.sound(name, i);
                    float most = 0;
                    for (float v : s->pcm->samples) {
                        ASSERT_TRUE(std::isfinite(v));
                        most = std::max(most, std::abs(v));
                    }
                    if (most == 0) { ++silent; printf("  silent: %s %u %s\n", name.c_str(), i, qPrintable(s->name)); }
                } catch (const std::exception& e) {
                    ++failed;
                    printf("  failed: %s %u: %s\n", name.c_str(), i, e.what());
                }
            }
        } catch (const std::exception& e) {
            ++failed;
            printf("  failed: %s: %s\n", name.c_str(), e.what());
        }
    }
    printf("  SAMPLES banks %d samples %d silent %d failed %d\n", banks, samples, silent, failed);
    EXPECT_EQ(failed, 0);
}

TEST(RealFmod, EveryEventPlays) {
    if (!qEnvironmentVariableIsSet("LU_FMOD_DIR")) GTEST_SKIP() << "LU_FMOD_DIR is not set";
    QFile log(qEnvironmentVariable("LU_FMOD_LOG"));
    if (!log.fileName().isEmpty()) { ASSERT_TRUE(log.open(QIODevice::WriteOnly)); }
    int files = 0, events = 0, exact = 0, approximated = 0, parts = 0, silent = 0, empty = 0, broken = 0, segments = 0, noFile = 0;
    std::mt19937 engine(1);
    const Random random = [&] { return std::uniform_real_distribution<double>(0, 1)(engine); };
    for (const QString& path : clientFiles("*.fev")) {
        ++files;
        auto doc = FmodDocument::open(path);
        EXPECT_EQ(doc->bytes(), readFile(path)) << path.toStdString();
        auto lists = std::make_shared<PlayLists>();
        std::vector<float> buffer(2 * 4800);
        // True once something is heard; nothing may be off the scale or endless.
        auto run = [&](EventPlayback& p, int blocks) {
            bool heard = false;
            for (int i = 0; i < blocks && p.playing(); ++i) {
                p.render(buffer.data(), 4800);
                for (float v : buffer) {
                    if (!std::isfinite(v) || std::abs(v) > 64) { ADD_FAILURE() << "bad number"; return heard; }
                    heard |= std::abs(v) > 1e-5f;
                }
            }
            return heard;
        };
        std::function<void(const FevEventGroup&, const QString&)> walk = [&](const FevEventGroup& g, const QString& at) {
            const QString here = at + "/" + QString::fromStdString(g.name);
            for (const auto& s : g.subgroups) walk(s, here);
            for (const auto& e : g.events) {
                ++events;
                SCOPED_TRACE((here + "/" + QString::fromStdString(e.name)).toStdString());
                const auto plan = planEvent(*doc, e);
                EventPlayback p(plan, lists, 48000, random);
                bool heard = run(p, 30);
                // Then as someone would try it: every parameter from end to end.
                for (int step = 0; step <= 10 && p.playing(); ++step) {
                    for (size_t i = 0; i < plan->parameters.size(); ++i) {
                        const auto& q = plan->parameters[i];
                        if (!q.distance) p.setParameter(int(i), q.minimum + (q.maximum - q.minimum) * step / 10);
                    }
                    p.keyOff();
                    heard |= run(p, 3);
                }
                p.setDistance(plan->farthest);
                run(p, 2);
                if (p.playing()) p.stop();
                run(p, int(plan->fadeOut * 10) + 3);
                EXPECT_FALSE(p.playing());
                int sounds = 0;
                for (const auto& l : plan->layers) sounds += int(l.sounds.size());
                const char* what = !plan->problems.isEmpty() ? "broken" : !sounds ? "empty" : !heard ? "silent"
                                   : !plan->notPlayed.isEmpty() ? "parts not played" : !plan->approximated.isEmpty() ? "approximated" : "exact";
                ++(!plan->problems.isEmpty() ? broken : !sounds ? empty : !heard ? silent
                   : !plan->notPlayed.isEmpty() ? parts : !plan->approximated.isEmpty() ? approximated : exact);
                if (log.isOpen())
                    log.write((QString(what) + "\t" + QFileInfo(path).fileName() + here + "/" + plan->name + "\t" + plan->problems.join(" | ") +
                               "\t" + plan->notPlayed.join(" | ") + "\t" + plan->approximated.join(" | ") + "\n").toUtf8());
            }
        };
        for (const auto& g : doc->fev().event_groups) walk(g, "");
        for (const auto& s : doc->music().segments) {
            ++segments;
            if (s.samples.empty()) ++noFile;
            for (const auto& f : s.samples) {
                try {
                    EventPlayback p(planSample(doc->banks().sound(f.bank_name, f.index), false), lists, 48000, random);
                    EXPECT_TRUE(run(p, 100000));
                    EXPECT_FALSE(p.playing());
                } catch (const std::exception& e) {
                    ADD_FAILURE() << "segment " << s.sgmd.segment_id << ": " << e.what();
                }
            }
        }
    }
    printf("  EVENTS files %d events %d exact %d approximated %d parts-not-played %d silent %d empty %d broken %d; segments %d without-file %d\n",
           files, events, exact, approximated, parts, silent, empty, broken, segments, noFile);
    EXPECT_GT(files, 0);
}
