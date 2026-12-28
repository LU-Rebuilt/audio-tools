// Tests of the LU Audio Editor, on files they make themselves. With LU_SEQ_DIR set to a folder
// of real .seq files they also run on those.

#include "document.h"
#include "mixer.h"
#include "player.h"
#include "seq_document.h"
#include "seq_timing.h"
#include "sound_file.h"
#include "sound_library.h"

#include "netdevil/audio/seq/seq_reader.h"
#include "netdevil/audio/seq/seq_writer.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

using namespace audio_editor;
using lu::assets::SeqFile;

namespace {

void put(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    ASSERT_EQ(f.write(data), data.size());
}

QByteArray bytesOf(const SeqFile& f) {
    const auto d = lu::assets::seq_write(f);
    return {reinterpret_cast<const char*>(d.data()), qsizetype(d.size())};
}

// As the original editor saves: addresses, filler behind the name, state of the moment.
SeqFile sample(const char* sound = "Tone") {
    SeqFile f;
    f.saved_pointer_04 = 0x0012fe40;
    f.saved_pointer_48 = 0x003d5a10;
    f.saved_next_start = 1.5f;
    f.saved_state_28 = {1, 2, 3, 4};
    f.length = 0.5f;
    f.inner_cone = 20;
    f.outer_cone = 100;
    f.sounds.emplace_back();
    f.sounds[0].set_name(sound);
    for (size_t i = std::strlen(sound) + 1; i < 64; ++i) f.sounds[0].name_raw[i] = 0xfdfd;
    return f;
}

// 16-bit mono; every frame has the same value.
QByteArray wav(uint32_t rate, uint32_t frames, int16_t value = 16384) {
    QByteArray d;
    auto le = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) d.append(char(v >> (8 * i))); };
    d += "RIFF"; le(36 + frames * 2, 4); d += "WAVEfmt "; le(16, 4); le(1, 2); le(1, 2); le(rate, 4); le(rate * 2, 4);
    le(2, 2); le(16, 2); d += "data"; le(frames * 2, 4);
    for (uint32_t i = 0; i < frames; ++i) le(uint16_t(value), 2);
    return d;
}

std::shared_ptr<const Pcm> flat(uint32_t rate, size_t frames, float value = 0.5f) {
    auto p = std::make_shared<Pcm>();
    p->rate = rate;
    p->samples.assign(frames * 2, value);
    return p;
}

Random always(double v) { return [v] { return v; }; }

} // namespace

TEST(SeqDocument, UneditedFileSavesByteForByte) {
    QTemporaryDir dir;
    SeqFile f = sample();
    f.sounds.emplace_back();  // some files have empty records at the end
    put(dir.filePath("a.seq"), bytesOf(f));
    auto doc = Document::open(dir.filePath("a.seq"));
    EXPECT_FALSE(doc->modified());
    EXPECT_EQ(doc->title(), "a.seq");
    doc->save(dir.filePath("b.seq"));
    EXPECT_EQ(readFile(dir.filePath("b.seq")), bytesOf(f));
    EXPECT_EQ(doc->title(), "b.seq");
}

TEST(SeqDocument, EditKeepsEverythingElse) {
    QTemporaryDir dir;
    put(dir.filePath("a.seq"), bytesOf(sample()));
    auto doc = SeqDocument::open(dir.filePath("a.seq"));
    SeqFile next = doc->file();
    next.sounds[0].volume = 40;
    doc->edit("Volume", next);
    EXPECT_TRUE(doc->modified());
    QByteArray expected = bytesOf(sample());
    const float v = 40;
    std::memcpy(expected.data() + 76 + 0x8c, &v, 4);
    doc->save(dir.filePath("a.seq"));
    EXPECT_EQ(readFile(dir.filePath("a.seq")), expected);
    EXPECT_FALSE(doc->modified());
}

TEST(SeqDocument, UndoAndRedo) {
    auto doc = SeqDocument::create();
    const QByteArray start = doc->bytes();
    int changes = 0;
    QObject::connect(doc.get(), &Document::changed, [&] { ++changes; });
    doc->edit("Nothing", doc->file());
    EXPECT_EQ(doc->undoStack().count(), 0);
    SeqFile next = doc->file();
    next.loop = 1;
    doc->edit("Loop", next);
    EXPECT_GT(changes, 0);
    const QByteArray edited = doc->bytes();
    doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), start);
    EXPECT_FALSE(doc->modified());
    doc->undoStack().redo();
    EXPECT_EQ(doc->bytes(), edited);
    EXPECT_TRUE(doc->modified());
}

TEST(SeqDocument, SoundBringsItsLength) {
    auto doc = SeqDocument::create();
    SeqFile next = doc->file();
    next.sounds[0].start_time = 0.6f;
    doc->edit("Start", next);
    doc->setSound("Lego_Drop", 0.917);
    EXPECT_FLOAT_EQ(doc->file().length, 1.51f);
    EXPECT_EQ(doc->file().sounds[0].name(), "Lego_Drop");
    doc->undoStack().undo();  // one step for both
    EXPECT_EQ(doc->file().sounds[0].name(), "");
    EXPECT_FLOAT_EQ(doc->file().length, 0);
    doc->setSound("Not there", {});
    EXPECT_FLOAT_EQ(doc->file().length, 0);
    EXPECT_THROW(doc->setSound(QString(64, 'x'), 1.0), std::exception);
}

TEST(SeqDocument, SameSoundKeepsTheFillerBehindItsName) {
    QTemporaryDir dir;
    put(dir.filePath("a.seq"), bytesOf(sample()));
    auto doc = SeqDocument::open(dir.filePath("a.seq"));
    doc->setSound("Tone", 0.5);
    EXPECT_FALSE(doc->modified());
}

TEST(SeqDocument, FileWithoutSoundGetsOne) {
    QTemporaryDir dir;
    SeqFile f = sample();
    f.sounds.clear();
    put(dir.filePath("a.seq"), bytesOf(f));
    auto doc = SeqDocument::open(dir.filePath("a.seq"));
    doc->setSound("Tone", 2.0);
    ASSERT_EQ(doc->file().sounds.size(), 1u);
    EXPECT_FLOAT_EQ(doc->file().length, 2.0f);
    doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), bytesOf(f));
}

TEST(SeqDocument, DuplicateIsUnsaved) {
    QTemporaryDir dir;
    put(dir.filePath("a.seq"), bytesOf(sample()));
    auto doc = Document::open(dir.filePath("a.seq"));
    auto copy = doc->duplicate();
    EXPECT_TRUE(copy->path().isEmpty());
    EXPECT_EQ(copy->title(), "a copy");
    EXPECT_TRUE(copy->modified());
    EXPECT_EQ(copy->bytes(), doc->bytes());
    copy->save(dir.filePath("b.seq"));
    EXPECT_FALSE(copy->modified());
}

TEST(SeqDocument, RefusesOtherFiles) {
    QTemporaryDir dir;
    put(dir.filePath("game.fev.seq"), QByteArray(4, '\1'));
    put(dir.filePath("a.txt"), "text");
    EXPECT_THROW(Document::open(dir.filePath("game.fev.seq")), std::exception);
    EXPECT_THROW(Document::open(dir.filePath("a.txt")), std::exception);
    EXPECT_THROW(Document::open(dir.filePath("none.seq")), std::exception);
}

TEST(SeqDocument, FailedSaveKeepsTheDocumentAsItIs) {
    auto doc = SeqDocument::create();
    doc->setSound("Tone", 1.0);
    QTemporaryDir dir;
    EXPECT_THROW(doc->save(dir.filePath("no/such/folder/a.seq")), std::runtime_error);
    EXPECT_TRUE(doc->modified());
    EXPECT_TRUE(doc->path().isEmpty());
}

TEST(SoundLibrary, FindsSoundsBelowTheAudioFolder) {
    QTemporaryDir dir;
    const QString audio = dir.filePath("res/audio");
    put(audio + "/scripts/a.seq", bytesOf(sample()));
    put(audio + "/UI/Deep/tone.wav", wav(8000, 8000));
    put(audio + "/UI/Tone.ogg", readFile(TEST_DATA "/tone.ogg"));
    put(audio + "/._Other.ogg", "Mac leftovers");
    put(audio + "/Char.Select.wav", wav(8000, 4000));
    EXPECT_EQ(SoundLibrary::rootFor(audio + "/scripts/a.seq"), QDir(audio).absolutePath());
    SoundLibrary lib;
    lib.setRoot(SoundLibrary::rootFor(audio + "/scripts"));
    EXPECT_EQ(lib.count(), 2);
    ASSERT_EQ(lib.files("TONE").size(), 2);
    EXPECT_TRUE(lib.file("TONE").endsWith("/UI/Tone.ogg"));
    EXPECT_TRUE(lib.file("Other").isEmpty());
    ASSERT_TRUE(lib.seconds("Char.Select"));
    EXPECT_NEAR(*lib.seconds("Char.Select"), 0.5, 1e-6);
    EXPECT_NEAR(lib.seconds("Tone").value_or(0), 0.5, 1e-3);
    EXPECT_FALSE(lib.seconds("Other"));
}

TEST(SoundLibrary, OtherFoldersAreNotSearchedInDepth) {
    QTemporaryDir dir;
    put(dir.filePath("own/a.seq"), bytesOf(sample()));
    put(dir.filePath("own/Tone.wav"), wav(8000, 10));
    put(dir.filePath("own/more/Deep.wav"), wav(8000, 10));
    SoundLibrary lib;
    lib.setRoot(SoundLibrary::rootFor(dir.filePath("own/a.seq")));
    EXPECT_EQ(lib.names(), QStringList{"Tone"});
    lib.setRoot(dir.filePath("own"), true);
    EXPECT_EQ(lib.names(), (QStringList{"Deep", "Tone"}));
}

TEST(SoundFile, DecodesOggAndWav) {
    auto ogg = decodeSound(TEST_DATA "/tone.ogg");
    EXPECT_EQ(ogg->rate, 22050u);
    EXPECT_NEAR(ogg->seconds(), 0.5, 1e-3);
    float peak = 0;
    for (float v : ogg->samples) peak = std::max(peak, std::abs(v));
    EXPECT_GT(peak, 0.05f);
    QTemporaryDir dir;
    put(dir.filePath("a.wav"), wav(8000, 800));
    auto w = decodeSound(dir.filePath("a.wav"));
    EXPECT_EQ(w->frames(), 800u);
    EXPECT_NEAR(w->samples[0], 0.5f, 1e-4);
    EXPECT_NEAR(w->samples[1], 0.5f, 1e-4);  // mono on both sides
    put(dir.filePath("bad.ogg"), "not a sound");
    EXPECT_THROW(decodeSound(dir.filePath("bad.ogg")), std::runtime_error);
    EXPECT_FALSE(soundSeconds(dir.filePath("bad.ogg")));
}

TEST(Timing, PassFollowsTheFields) {
    SeqFile f = sample();
    auto& s = f.sounds[0];
    s.start_time = 0.5f;
    s.frequency = 80;
    s.frequency_random = 10;
    s.volume = 50;
    s.volume_random = 20;
    f.loop_restart_delay = 7;
    f.loop_random_delay = 10;
    Pass p = planPass(f, 2, always(0.5));
    EXPECT_DOUBLE_EQ(p.wait, 0.5);
    EXPECT_NEAR(p.rate, 0.8, 1e-6);
    EXPECT_NEAR(p.sound, 2.5, 1e-6);
    EXPECT_NEAR(p.volume, 0.5, 1e-6);
    EXPECT_DOUBLE_EQ(p.pause, 0);  // it does not loop
    f.loop = 1;
    p = planPass(f, 2, always(0));
    EXPECT_NEAR(p.rate, 0.7, 1e-6);
    EXPECT_NEAR(p.volume, 0.3, 1e-6);
    EXPECT_DOUBLE_EQ(p.pause, 7);
    p = planPass(f, 2, always(1));
    EXPECT_NEAR(p.rate, 0.9, 1e-6);
    EXPECT_NEAR(p.volume, 0.7, 1e-6);
    EXPECT_DOUBLE_EQ(p.pause, 17);
}

TEST(Timing, DamagedValuesStayPlayable) {
    SeqFile f = sample();
    f.loop = 1;
    f.sounds[0].frequency = 0;
    f.sounds[0].volume = 500;
    f.sounds[0].start_time = NAN;
    f.loop_restart_delay = -3;
    const Pass p = planPass(f, 1, always(0.5));
    EXPECT_DOUBLE_EQ(p.rate, 0.01);
    EXPECT_DOUBLE_EQ(p.volume, 1);
    EXPECT_DOUBLE_EQ(p.wait, 0);
    EXPECT_DOUBLE_EQ(p.pause, 0);
}

TEST(Timing, Cones) {
    SeqFile f = sample();
    EXPECT_DOUBLE_EQ(distanceVolume(f, 0), 1);
    EXPECT_DOUBLE_EQ(distanceVolume(f, 20), 1);
    EXPECT_DOUBLE_EQ(distanceVolume(f, 60), 0.5);
    EXPECT_DOUBLE_EQ(distanceVolume(f, 100), 0);
    f.outer_cone = 10;  // inside the inner one
    EXPECT_DOUBLE_EQ(distanceVolume(f, 20), 1);
    EXPECT_DOUBLE_EQ(distanceVolume(f, 21), 0);
}

TEST(Mixer, WaitsPlaysAndStops) {
    SeqFile f = sample();
    f.sounds[0].start_time = 0.1f;
    f.sounds[0].frequency = 200;
    f.sounds[0].volume = 50;
    Mixer m(1000);
    m.play(flat(500, 200), f, always(0.5));  // 0.4 s, at twice the speed 0.2 s
    std::vector<float> out(2 * 1000);
    m.render(out.data(), 1000);
    EXPECT_FALSE(m.state().playing);
    EXPECT_EQ(out[2 * 99], 0);
    for (int i = 100; i < 299; ++i) ASSERT_NEAR(out[2 * i + 1], 0.25f, 1e-4) << i;
    EXPECT_EQ(out[2 * 300], 0);
}

TEST(Mixer, LoopsWithPause) {
    SeqFile f = sample();
    f.loop = 1;
    f.loop_restart_delay = 0.1f;
    f.loop_random_delay = 0.2f;
    Mixer m(1000);
    m.play(flat(1000, 100), f, always(0.5));  // 100 on, 200 off
    std::vector<float> out(2 * 650);
    for (int i = 0; i < 650; i += 50) m.render(out.data() + 2 * i, 50);
    for (int i : {0, 50, 98, 300, 398, 600}) EXPECT_NEAR(out[2 * i], 0.5f, 1e-4) << i;
    for (int i : {100, 200, 299, 400, 599}) EXPECT_EQ(out[2 * i], 0) << i;
    EXPECT_TRUE(m.state().playing);
    EXPECT_EQ(m.state().number, 3);
    f.loop = 0;
    m.update(f);
    m.render(out.data(), 200);
    EXPECT_FALSE(m.state().playing);
}

TEST(Mixer, LoopWithoutPauseHasNoGap) {
    SeqFile f = sample();
    f.loop = 1;
    f.sounds[0].frequency = 97;
    Mixer m(48000);
    m.play(flat(44100, 441), f, always(0.5));
    std::vector<float> out(2 * 48000);
    m.render(out.data(), 48000);
    for (float v : out) ASSERT_NEAR(v, 0.5f, 1e-4);
    EXPECT_GT(m.state().number, 90);
}

TEST(Mixer, DistanceAndVolume) {
    Mixer m(1000);
    m.setDistance(60);
    m.setVolume(0.5);
    SeqFile f = sample();
    m.play(flat(1000, 1000), f, always(0.5));
    std::vector<float> out(2 * 500);
    m.render(out.data(), 500);
    EXPECT_NEAR(out[0], 0.125f, 1e-4);
    m.setDistance({});
    m.render(out.data(), 500);
    EXPECT_NEAR(out[2 * 499], 0.25f, 1e-4);
}

TEST(Mixer, NothingToPlay) {
    Mixer m(1000);
    SeqFile f = sample();
    f.sounds.clear();
    m.play(flat(1000, 10), f, always(0));
    EXPECT_FALSE(m.state().playing);
    m.play(flat(1000, 0), sample(), always(0));
    EXPECT_FALSE(m.state().playing);
}

TEST(Player, RunsWithoutADevice) {
    Player p;
    p.play(flat(48000, 4800), sample());
    EXPECT_TRUE(p.poll().playing);
    for (int i = 0; i < 100 && p.poll().playing; ++i) QThread::msleep(50);
    EXPECT_FALSE(p.poll().playing);
}

TEST(RealFiles, SaveByteForByteAndPlay) {
    const QString dir = qEnvironmentVariable("LU_SEQ_DIR");
    if (dir.isEmpty()) GTEST_SKIP() << "LU_SEQ_DIR is not set";
    QTemporaryDir out;
    SoundLibrary lib;
    lib.setRoot(SoundLibrary::rootFor(dir));
    int read = 0, refused = 0, empty = 0, missing = 0, played = 0, asLong = 0, doubled = 0;
    QDirIterator it(dir, {"*.seq"}, QDir::Files);
    while (it.hasNext()) {
        const QString path = it.next();
        std::unique_ptr<SeqDocument> doc;
        try {
            doc = SeqDocument::open(path);
        } catch (const std::exception& e) {
            ++refused;
            printf("  refused: %s: %s\n", qPrintable(QFileInfo(path).fileName()), e.what());
            continue;
        }
        ++read;
        const QByteArray original = readFile(path);
        const SeqFile f = doc->file();
        doc->save(out.filePath("a.seq"));
        ASSERT_EQ(readFile(out.filePath("a.seq")), original) << path.toStdString();
        SeqFile next = f;
        next.length += 1;
        doc->edit("Length", next);
        doc->undoStack().undo();
        ASSERT_EQ(doc->bytes(), original) << path.toStdString();
        if (f.sounds.empty()) { ++empty; continue; }
        const QString sound = lib.file(QString::fromStdString(f.sounds[0].name()));
        if (sound.isEmpty()) { ++missing; continue; }
        const auto pcm = decodeSound(sound);
        const auto seconds = lib.seconds(QString::fromStdString(f.sounds[0].name()));
        ASSERT_TRUE(seconds) << sound.toStdString();
        ASSERT_NEAR(*seconds, pcm->seconds(), 0.001) << sound.toStdString();
        const float len = lengthFor(f.sounds[0].start_time, *seconds);
        if (std::abs(f.length - len) < 0.021) ++asLong;
        else if (std::abs(f.length - f.sounds[0].start_time - 2 * *seconds) < 0.03) ++doubled;
        Mixer m(48000);
        m.play(pcm, f, always(0.5));
        ASSERT_TRUE(m.state().playing);
        const Pass p = m.state().pass;
        std::vector<float> buffer(2 * 4800);
        const int blocks = int(std::ceil((p.wait + p.sound) * 10)) + 1;
        for (int i = 0; i < blocks; ++i) m.render(buffer.data(), 4800);
        ASSERT_EQ(m.state().playing, f.loop != 0) << path.toStdString();
        ++played;
    }
    printf("  %d files, %d refused, %d without a sound, %d with a missing sound, %d played;"
           " length as we would write it in %d, doubled in %d\n", read, refused, empty, missing, played, asLong, doubled);
    EXPECT_GT(read, 0);
}

int main(int argc, char** argv) {
    // For running it by hand too: no window, no sound.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("LU_AUDIO_OUTPUT", "none");
    testing::InitGoogleTest(&argc, argv);
    QApplication app(argc, argv);
    return RUN_ALL_TESTS();
}
