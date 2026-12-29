// Tests of changing and saving FMOD projects in the LU Audio Editor. With LU_FMOD_DIR set they
// also change and save copies of every project and bank below it (in the folder for temporary
// files); LU_FMOD_PART is explained in test_audio_editor_fmod.cpp.

#include "fmod_dialogs.h"
#include "fmod_document.h"
#include "fmod_properties.h"
#include "fmod_samples.h"
#include "fmod_view.h"
#include "main_window.h"
#include "safe_files.h"

#include "fmod/fev/fev_reader.h"

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <limits>
#include <set>

using namespace audio_editor;
using namespace fmod_samples;

namespace {

void put(const QString& path, const QByteArray& data) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly)) << path.toStdString();
    ASSERT_EQ(f.write(data), data.size());
}

std::span<const uint8_t> bytesOf(const QByteArray& d) { return {reinterpret_cast<const uint8_t*>(d.constData()), size_t(d.size())}; }
FsbSound mpeg(const char* name) { return fsb_sound_from_mpeg(bytesOf(readFile(QString(TEST_DATA "/") + name))); }

// 16-bit samples that no encoder would give back.
Pcm16 noise(uint32_t frames, uint16_t channels = 1, uint32_t rate = 32000) {
    Pcm16 p;
    p.rate = rate;
    p.channels = channels;
    uint32_t x = 12345;
    for (size_t i = 0; i < size_t(frames) * channels; ++i) p.samples.push_back(int16_t((x = x * 1664525 + 1013904223) >> 16));
    return p;
}

// Every event, category and sound definition, and their parts.
QList<FmodPlace> allPlaces(const FmodDocument& doc) {
    QList<FmodPlace> all;
    int events = 0, categories = 0;
    std::function<void(const std::vector<FevEventGroup>&)> groups = [&](const auto& list) {
        for (const auto& g : list) {
            groups(g.subgroups);
            for (const auto& e : g.events) {
                all << FmodPlace{FmodPlace::Event, events};
                for (size_t i = 0; i < std::max(e.parameters.size(), e.layers.size()); ++i) {
                    all << FmodPlace{FmodPlace::Event, events, int(i)};
                    if (i < e.layers.size())
                        for (size_t s = 0; s < e.layers[i].sound_instances.size(); ++s) all << FmodPlace{FmodPlace::Event, events, int(i), int(s)};
                }
                ++events;
            }
        }
    };
    groups(doc.fev().event_groups);
    std::function<void(const FevEventCategory&)> category = [&](const auto& c) {
        all << FmodPlace{FmodPlace::Category, categories++};
        for (const auto& s : c.subcategories) category(s);
    };
    category(doc.fev().root_category);
    for (size_t d = 0; d < doc.fev().sound_definitions.size(); ++d) {
        all << FmodPlace{FmodPlace::Definition, int(d)};
        for (size_t w = 0; w < doc.fev().sound_definitions[d].waveforms.size(); ++w) all << FmodPlace{FmodPlace::Definition, int(d), int(w)};
    }
    return all;
}

// Settings with a place of their own: the parts of an event only for the kinds they are.
bool belongs(const Setting& s, const FmodPlace& p) {
    if (s.kind == "sound") return p.sound >= 0;
    if (s.kind == "parameter" || s.kind == "layer" || s.kind == "waveform") return p.part >= 0 && p.sound < 0;
    return p.part < 0;
}

// Changes the value to some other one that is allowed. False if there is none.
bool changeIt(FmodDocument& doc, const FmodPlace& place, const Setting& s) {
    const double was = *doc.value(place, s);
    QList<double> tries;
    if (s.unit == Unit::Choice) {
        for (const auto& c : s.choices) tries << c.second;
    } else {
        for (double part : {0.3, 0.6, 0.9, 0.1, 0.0, 1.0}) {
            const double v = s.lowest + (std::min(s.highest, s.lowest + 1000) - s.lowest) * part;
            tries << s.stored(s.whole ? std::round(v) : v);
        }
        // Close to the value, for those with a neighbour.
        for (double v : {s.shown(was) + 1, s.shown(was) - 1, s.shown(was) / 2})
            if (v >= s.lowest && v <= s.highest) tries << s.stored(s.whole ? std::round(v) : v);
    }
    for (const double v : tries) {
        const int steps = doc.undoStack().index();
        const QString wrong = doc.set({place}, s, v);
        if (doc.undoStack().index() == steps) continue;
        EXPECT_TRUE(wrong.isEmpty());
        EXPECT_NE(*doc.value(place, s), was);
        return true;
    }
    return false;
}

// Fields of fmod_tree() that say the same as another one.
bool saysTheSame(const std::string& changed, const Setting& s) {
    const QString c = QString::fromStdString(changed);
    if (c == s.field || c == s.bitsOf) return true;
    if (s.field == "mode") return c == "mode flags";
    if (s.field == "oneshot") return c == "event flags";
    if (s.field == "autopitch follows") return c == "loop mode" || c == "autopitch parameter";
    return false;
}

FevFile reopened(const QByteArray& b) { return fev_parse(bytesOf(b)); }

// A bank of three MPEG samples, or of PCM.
class Edit : public testing::Test {
protected:
    void SetUp() override {
        const auto tone = mpeg("tone.mp2");
        load(project(), {{"Flat", tone}, {"Quiet", tone}, {"Tone", tone}});
    }
    void load(FevFile f, const std::vector<std::pair<std::string, FsbSound>>& samples = {}) {
        if (!samples.empty()) {
            bankBytes = bankOf(samples);
            lengths.clear();
            for (const auto& [name, s] : samples) lengths.push_back(uint32_t(uint64_t(s.frames) * 1000 / s.rate));
        }
        // As Designer notes them.
        for (auto& d : f.sound_definitions)
            for (auto& w : d.waveforms) {
                auto& t = std::get<FevWavetableParams>(w.params);
                t.length_ms = lengths.at(t.bank_sample_index);
            }
        put(dir.filePath("test_bank.fsb"), bankBytes);
        put(dir.filePath("Test.fev"), fev(f));
        doc = FmodDocument::open(dir.filePath("Test.fev"));
        original = doc->bytes();
    }
    QString sound(const QString& name, const QByteArray& data) {
        put(sounds.filePath(name), data);
        return sounds.filePath(name);
    }
    const FevEvent& ev(size_t i) { return doc->fev().event_groups[0].subgroups[0].events[i]; }
    static FmodPlace event(int i) { return {FmodPlace::Event, i}; }
    static FmodPlace definition(int i) { return {FmodPlace::Definition, i}; }
    static const Setting& setting(const char* kind, const char* field) { return *findSetting(kind, field); }
    QStringList files() { return QDir(dir.path()).entryList(QDir::Files | QDir::Hidden, QDir::Name); }

    QTemporaryDir dir, sounds;
    QByteArray bankBytes, original;
    std::vector<uint32_t> lengths;
    std::unique_ptr<FmodDocument> doc;
};

} // namespace

TEST_F(Edit, EverySettingChangesAloneAndComesBack) {
    // Room for each value beside those it has to go with.
    FevFile f = project();
    f.sound_definition_configs[0].spawn_time_max = 1000;
    f.sound_definition_configs[0].trigger_delay_max = 1000;
    auto& e = f.event_groups[0].subgroups[0].events[1];
    e.threed_cone_inside_angle = 90;
    e.layers[0].sound_instances[0].length = 0.5f;
    load(f);
    std::set<std::string> seen;
    const auto before = fmod_tree(doc->fev());
    for (const auto& place : allPlaces(*doc))
        for (const auto& s : allSettings()) {
            if (!belongs(s, place) || !doc->value(place, s) || !changeIt(*doc, place, s)) continue;
            const std::string what = (s.kind + " " + s.field).toStdString();
            seen.insert(what);
            const QByteArray changed = doc->bytes();
            EXPECT_NE(changed, original) << what;
            const auto diff = fmod_diff(before, fmod_tree(reopened(changed)));
            EXPECT_FALSE(diff.empty()) << what;
            for (const auto& c : diff) EXPECT_TRUE(saysTheSame(c.field, s)) << what << " also changed " << c.object << ": " << c.field;
            doc->undoStack().undo();
            EXPECT_EQ(doc->bytes(), original) << what;
            doc->undoStack().redo();
            EXPECT_EQ(doc->bytes(), changed) << what;
            doc->undoStack().undo();
            EXPECT_FALSE(doc->modified());
        }
    // All but those that this version of the format does not have.
    for (const auto& s : allSettings())
        if (s.canEdit(FEV_VERSION)) EXPECT_TRUE(seen.count((s.kind + " " + s.field).toStdString())) << s.kind.toStdString() << " " << s.field.toStdString();
}

TEST_F(Edit, OneValueIsFourBytes) {
    ASSERT_EQ(doc->set({event(1)}, setting("event", "volume"), 0.25), "");
    const QByteArray now = doc->bytes();
    ASSERT_EQ(now.size(), original.size());
    qsizetype first = -1, last = -1;
    for (qsizetype i = 0; i < now.size(); ++i)
        if (now[i] != original[i]) { if (first < 0) first = i; last = i; }
    ASSERT_GE(first, 0);
    EXPECT_LT(last - first, 4);
}

TEST_F(Edit, SeveralEventsAtOnce) {
    ASSERT_EQ(doc->set({event(0), event(1)}, setting("event", "priority"), 77), "");
    EXPECT_EQ(ev(0).priority, 77);
    EXPECT_EQ(ev(1).priority, 77);
    EXPECT_EQ(doc->undoStack().count(), 1);
    doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), original);
    EXPECT_NE(doc->set({event(0), definition(0)}, setting("event", "priority"), 78), "");
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Edit, SoundDefinitionsShareTheirSettings) {
    const auto& volume = setting("sound definition", "volume");
    const auto& f = doc->fev();
    ASSERT_EQ(doc->set({definition(1)}, volume, 0.5), "");
    ASSERT_EQ(f.sound_definition_configs.size(), 2u);
    EXPECT_EQ(f.sound_definitions[0].config_index, 0u);
    EXPECT_EQ(f.sound_definitions[1].config_index, 1u);
    EXPECT_FLOAT_EQ(float(*doc->value(definition(0), volume)), 1.0f);
    // The same settings again are not written twice.
    ASSERT_EQ(doc->set({definition(2)}, volume, 0.5), "");
    EXPECT_EQ(f.sound_definition_configs.size(), 2u);
    EXPECT_EQ(f.sound_definitions[2].config_index, 1u);
    // All that share them.
    ASSERT_EQ(doc->set({definition(1), definition(2)}, volume, 0.25), "");
    EXPECT_EQ(f.sound_definition_configs.size(), 2u);
    EXPECT_FLOAT_EQ(f.sound_definition_configs[1].volume, 0.25f);
    while (doc->undoStack().canUndo()) doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Edit, RefusesWhatDoesNotGoTogether) {
    EXPECT_NE(doc->set({event(1)}, setting("event", "3D min distance"), 1000), "");  // the maximum is 100
    EXPECT_NE(doc->set({definition(0)}, setting("sound definition", "spawn time min"), 5), "");
    EXPECT_FALSE(doc->modified());
    EXPECT_EQ(doc->bytes(), original);
    // The same value again is no step.
    EXPECT_EQ(doc->set({event(0)}, setting("event", "volume"), 1), "");
    EXPECT_FALSE(doc->modified());
}

TEST_F(Edit, UnitsGoBothWays) {
    const auto& v = setting("event", "volume");
    EXPECT_EQ(v.stored(0), 1.0);
    EXPECT_EQ(v.stored(-std::numeric_limits<double>::infinity()), 0.0);
    EXPECT_NEAR(v.stored(-6.0206), 0.5, 1e-6);
    EXPECT_NEAR(v.shown(v.stored(-12.5)), -12.5, 1e-9);
    const auto& r = setting("event", "volume randomization");
    EXPECT_EQ(r.stored(0), 0.0);
    EXPECT_NEAR(r.shown(r.stored(-3)), -3, 1e-9);
    EXPECT_EQ(setting("event", "pitch").stored(1), 0.25);
}

TEST_F(Edit, WavIntoABankOfPcm) {
    auto pcm = [](const Pcm16& p) { return fsb_sound_from_pcm16(p.samples, p.channels, p.rate); };
    load(project(), {{"Flat", pcm(noise(4000))}, {"Quiet", pcm(noise(3001))}, {"Tone", pcm(noise(2000, 2))}});
    const Pcm16 n = noise(5000, 2, 44100);
    const auto swap = doc->planSwap("test_bank", 1, sound("n.wav", wavFile(n)));
    EXPECT_FALSE(swap.wholeBank);
    EXPECT_EQ(swap.differences.size(), 3) << swap.differences.join("; ").toStdString();  // channels, frequency, length
    EXPECT_TRUE(swap.users.contains("Sound definition /a/Both")) << swap.users.join("; ").toStdString();
    const auto flat = doc->banks().sample("Test_Bank", 0).audio, tone = doc->banks().sample("Test_Bank", 2).audio;
    doc->swap(swap);
    EXPECT_TRUE(doc->modified());
    auto ms = [&](size_t wave) { return std::get<FevWavetableParams>(doc->fev().sound_definitions[1].waveforms[wave].params).length_ms; };
    EXPECT_EQ(ms(1), 113u);  // 5000 / 44100 s
    EXPECT_EQ(ms(0), 125u);
    EXPECT_EQ(doc->banks().sound("Test_Bank", 1)->pcm->rate, 44100u);
    doc->save(doc->path());
    EXPECT_FALSE(doc->modified());

    const auto again = FmodDocument::open(dir.filePath("Test.fev"));
    const auto got = again->exportSample("Test_Bank", 1);
    EXPECT_EQ(got.samples, n.samples);
    EXPECT_EQ(got.channels, 2);
    EXPECT_EQ(got.rate, 44100u);
    EXPECT_EQ(again->banks().header("Test_Bank").samples[1].name, "Quiet");
    EXPECT_EQ(*again->banks().sample("Test_Bank", 0).audio, *flat);
    EXPECT_EQ(*again->banks().sample("Test_Bank", 2).audio, *tone);
    // The bank stays encrypted, and the checksum of its sample headers is right.
    const QByteArray written = readFile(dir.filePath("test_bank.fsb"));
    EXPECT_FALSE(written.startsWith("FSB"));
    std::vector<uint8_t> plain(written.begin(), written.end());
    ASSERT_FALSE(fsb_decrypt_any(plain).empty());
    const auto fsb = fsb_parse(plain);
    EXPECT_EQ(fsb.header_reserved, fsb_header_md5(fsb));

    // Back beyond the save, and saved again: the files are the old ones.
    doc->undoStack().undo();
    EXPECT_TRUE(doc->modified());
    doc->save(doc->path());
    EXPECT_EQ(readFile(dir.filePath("test_bank.fsb")), bankBytes);
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), original);
    doc->undoStack().redo();
    EXPECT_EQ(doc->exportSample("Test_Bank", 1).samples, n.samples);

    // MPEG cannot stay MPEG here.
    const auto mp3 = doc->planSwap("Test_Bank", 0, TEST_DATA "/tone.mp3");
    EXPECT_FALSE(mp3.wholeBank);
    EXPECT_EQ(mp3.sound.mpeg_layer, 0);
    EXPECT_EQ(mp3.notes.size(), 1);
}

TEST_F(Edit, WavMakesAWholeBankOfMpegPcm) {
    const Pcm16 n = noise(3000);
    for (const uint32_t at : {0u, 1u}) {
        const auto swap = doc->planSwap("Test_Bank", at, sound("n.wav", wavFile(n)));
        ASSERT_TRUE(swap.wholeBank);
        EXPECT_GT(swap.bankAfter, swap.bankBefore);
        const auto tone = doc->banks().allFrames("Test_Bank", 2);
        const auto header = doc->banks().header("Test_Bank").samples[2];
        doc->swap(swap);
        EXPECT_EQ(doc->undoStack().index(), 1);
        doc->save(doc->path());
        const auto again = FmodDocument::open(dir.filePath("Test.fev"));
        for (const auto& s : again->banks().header("Test_Bank").samples) EXPECT_EQ(s.mode & 0x210, 0x10u);
        EXPECT_EQ(again->exportSample("Test_Bank", at).samples, n.samples);
        EXPECT_EQ(again->banks().allFrames("Test_Bank", 2).samples, tone.samples);
        EXPECT_EQ(again->banks().header("Test_Bank").samples[2].length_samples, header.length_samples);
        EXPECT_EQ(again->banks().header("Test_Bank").samples[2].loop_end, header.loop_end);
        uint64_t size = 0;
        for (const auto& s : again->banks().header("Test_Bank").samples) size += s.compressed_size;
        EXPECT_EQ(size, swap.bankAfter);
        doc->undoStack().undo();
        doc->save(doc->path());
        EXPECT_EQ(readFile(dir.filePath("test_bank.fsb")), bankBytes);
        EXPECT_EQ(readFile(dir.filePath("Test.fev")), original);
    }
}

TEST_F(Edit, MpegStaysAsItIs) {
    for (const char* name : {"tone.mp2", "tone.mp3"}) {
        const auto file = mpeg(name);
        const auto swap = doc->planSwap("Test_Bank", 0, QString(TEST_DATA "/") + name);
        EXPECT_FALSE(swap.wholeBank);
        doc->swap(swap);
        EXPECT_EQ(*doc->banks().sample("Test_Bank", 0).audio, file.audio) << name;
        EXPECT_EQ(doc->banks().allFrames("Test_Bank", 0).frames(), file.frames) << name;
        // It is the tone, all along.
        const auto s = doc->banks().sound("Test_Bank", 0);
        int crossings = 0;
        const size_t part = s->pcm->rate / 10, from = part;
        for (size_t i = from; i < from + part; ++i) crossings += (s->pcm->samples[i * 2] < 0) != (s->pcm->samples[i * 2 + 2] < 0);
        EXPECT_NEAR(crossings, 88, 2) << name;
    }
    EXPECT_TRUE(doc->banks().header("Test_Bank").samples[0].mode & 0x10000000);
    EXPECT_EQ(*doc->banks().sample("Test_Bank", 1).audio, mpeg("tone.mp2").audio);
    EXPECT_TRUE(describeSample(doc->banks().header("Test_Bank").samples[0]).startsWith("MPEG Layer III"));
}

TEST_F(Edit, OggAndLoops) {
    const auto ogg = doc->planSwap("Test_Bank", 1, TEST_DATA "/tone.ogg");
    EXPECT_EQ(ogg.sound.mpeg_layer, 0);
    Pcm16 n = noise(4000);
    n.hasLoop = true;
    n.loopStart = 100;
    n.loopEnd = 2999;
    const auto swap = doc->planSwap("Test_Bank", 1, sound("loop.wav", wavFile(n)));
    EXPECT_EQ(swap.sound.loop_start, 100u);
    EXPECT_EQ(swap.sound.loop_end, 2999u);
    doc->swap(swap);
    const auto out = decodeSound16(wavFile(doc->exportSample("Test_Bank", 1)), "x");
    EXPECT_TRUE(out.hasLoop);
    EXPECT_EQ(out.loopStart, 100u);
    EXPECT_EQ(out.loopEnd, 2999u);
    EXPECT_EQ(out.samples, n.samples);
    EXPECT_THROW(doc->planSwap("Test_Bank", 1, sound("text.wav", "no sound")), std::exception);
    EXPECT_THROW(doc->planSwap("Test_Bank", 1, sound("six.wav", wavFile(noise(100, 6)))), std::exception);
    EXPECT_THROW(doc->planSwap("Test_Bank", 9, sound("n.wav", wavFile(n))), std::exception);
}

TEST_F(Edit, SavesOnlyWhatChangedAndKeepsTheOldFilesOnce) {
    ASSERT_EQ(doc->set({event(0)}, setting("event", "volume"), 0.5), "");
    auto files = doc->filesToSave(doc->path());
    ASSERT_EQ(files.size(), 1);
    EXPECT_TRUE(files[0].exists);
    doc->save(doc->path());
    EXPECT_EQ(this->files(), (QStringList{"Test.before-edits.fev", "Test.fev", "test_bank.fsb"}));
    EXPECT_EQ(readFile(dir.filePath("Test.before-edits.fev")), original);
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), doc->bytes());
    EXPECT_TRUE(doc->filesToSave(doc->path()).isEmpty());
    // The first copy stays.
    ASSERT_EQ(doc->set({event(0)}, setting("event", "volume"), 0.25), "");
    EXPECT_TRUE(doc->filesToSave(doc->path())[0].backup.isEmpty());
    doc->save(doc->path());
    EXPECT_EQ(readFile(dir.filePath("Test.before-edits.fev")), original);
    // Only the bank: the new sound is as long as the old one.
    doc->swap(doc->planSwap("Test_Bank", 2, TEST_DATA "/tone.mp2"));
    files = doc->filesToSave(doc->path());
    ASSERT_EQ(files.size(), 1);
    EXPECT_EQ(files[0].bank, "Test_Bank");
}

TEST_F(Edit, SaveAsIntoAnotherFolder) {
    QTemporaryDir other;
    doc->swap(doc->planSwap("Test_Bank", 1, sound("n.wav", wavFile(noise(5000)))));
    doc->save(other.filePath("New.fev"));
    EXPECT_EQ(QDir(other.path()).entryList(QDir::Files, QDir::Name), (QStringList{"New.fev", "test_bank.fsb"}));
    EXPECT_EQ(readFile(dir.filePath("test_bank.fsb")), bankBytes);
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), original);
    EXPECT_EQ(FmodDocument::open(other.filePath("New.fev"))->exportSample("Test_Bank", 1).samples, noise(5000).samples);

    // An unchanged bank is read from its old place, or copied.
    doc = FmodDocument::open(dir.filePath("Test.fev"));
    QTemporaryDir third, fourth;
    doc->save(third.filePath("Test.fev"));
    EXPECT_EQ(QDir(third.path()).entryList(QDir::Files), QStringList{"Test.fev"});
    EXPECT_EQ(doc->banks().header("Test_Bank").samples.size(), 3u);
    doc->saveProject(fourth.filePath("Test.fev"), true);
    EXPECT_EQ(readFile(fourth.filePath("test_bank.fsb")), bankBytes);
    EXPECT_EQ(readFile(fourth.filePath("Test.fev")), original);
}

TEST_F(Edit, FailedSaveLeavesTheFilesWhole) {
    doc->swap(doc->planSwap("Test_Bank", 1, sound("n.wav", wavFile(noise(5000)))));
    QFile bank(dir.filePath("test_bank.fsb"));
    ASSERT_TRUE(bank.setPermissions(QFile::ReadOwner));
    EXPECT_THROW(doc->save(doc->path()), std::runtime_error);  // write-protected
    EXPECT_EQ(files(), (QStringList{"Test.fev", "test_bank.fsb"}));
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), original);
    EXPECT_EQ(readFile(dir.filePath("test_bank.fsb")), bankBytes);
    EXPECT_TRUE(doc->modified());
    ASSERT_TRUE(bank.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
    doc->save(doc->path());
    EXPECT_FALSE(doc->modified());
}

TEST(SafeFiles, AllOrNothing) {
    QTemporaryDir dir;
    auto bytes = [](const char* t) { return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(t), 3); };
    auto good = [](const QString&) { return true; };
    put(dir.filePath("a"), "old");
    {
        SafeFiles s;
        s.add(dir.filePath("a"), dir.filePath("a.old"), bytes("new"), good);
        s.add(dir.filePath("b"), {}, bytes("new"), good);
        s.add(dir.filePath("c"), {}, bytes("new"), good);
        // A folder that is not empty cannot be replaced.
        ASSERT_TRUE(QDir(dir.path()).mkpath("c/d"));
        EXPECT_THROW(s.commit(), std::runtime_error);
    }
    EXPECT_EQ(readFile(dir.filePath("a")), "old");
    EXPECT_EQ(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden), QStringList{"a"});
    {
        SafeFiles s;
        EXPECT_THROW(s.add(dir.filePath("a"), {}, bytes("new"), [](const QString&) { return false; }), std::runtime_error);
    }
    EXPECT_EQ(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden), QStringList{"a"});
    SafeFiles s;
    s.add(dir.filePath("a"), dir.filePath("a.old"), bytes("new"), good);
    s.commit();
    EXPECT_EQ(readFile(dir.filePath("a")), "new");
    EXPECT_EQ(readFile(dir.filePath("a.old")), "old");
}

TEST_F(Edit, FilesChangedByAnotherProgramStay) {
    doc->swap(doc->planSwap("Test_Bank", 0, TEST_DATA "/tone.mp3"));
    const QByteArray other = bankOf({{"Other", mpeg("tone.mp3")}, {"Quiet", mpeg("tone.mp3")}, {"Tone", mpeg("tone.mp3")}});
    put(dir.filePath("test_bank.fsb"), other);
    EXPECT_THROW(doc->save(doc->path()), std::runtime_error);
    EXPECT_EQ(readFile(dir.filePath("test_bank.fsb")), other);
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), original);
    EXPECT_EQ(files(), (QStringList{"Test.fev", "test_bank.fsb"}));

    put(dir.filePath("test_bank.fsb"), bankBytes);
    doc = FmodDocument::open(dir.filePath("Test.fev"));
    ASSERT_EQ(doc->set({event(0)}, setting("event", "volume"), 0.5), "");
    put(dir.filePath("Test.fev"), original + "x");
    EXPECT_THROW(doc->save(doc->path()), std::runtime_error);
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), original + "x");
}

TEST_F(Edit, ListsWhatChanged) {
    ASSERT_EQ(doc->set({event(1)}, setting("event", "rolloff"), 0x200000), "");
    ASSERT_EQ(doc->set({event(0)}, setting("event", "volume"), 0.5), "");
    doc->swap(doc->planSwap("Test_Bank", 1, sound("n.wav", wavFile(noise(5000)))));
    const auto list = shownChanges(doc->changes());
    QStringList main, minor;
    for (const auto& c : list) (c.minor ? minor : main) << c.setting + ": " + c.before + " > " + c.after;
    EXPECT_TRUE(main.contains("Rolloff: Custom > Linear")) << main.join("; ").toStdString();
    EXPECT_TRUE(main.contains("Volume: 0 dB > -6.0206 dB")) << main.join("; ").toStdString();
    EXPECT_EQ(minor.size(), 1) << minor.join("; ").toStdString();  // the number with the rolloff in it
    EXPECT_EQ(main.size(), 3) << main.join("; ").toStdString();    // and the length of Quiet
    ASSERT_EQ(doc->sampleChanges().size(), 3u);  // the others as PCM too
    EXPECT_EQ(doc->sampleChanges()[1].after.length_samples, 5000u);
    EXPECT_FALSE(doc->sampleChanges()[1].reencoded);
    EXPECT_TRUE(doc->sampleChanges()[2].reencoded);
}

TEST_F(Edit, KnowsAGameFolder) {
    QDir d(dir.path());
    ASSERT_TRUE(d.mkpath("client/res/audio/x"));
    EXPECT_FALSE(inGameFolder(dir.filePath("Test.fev")));
    EXPECT_TRUE(inGameFolder(dir.filePath("client/res/audio/x/Test.fev")));
    put(dir.filePath("legouniverse.exe"), "x");
    EXPECT_TRUE(inGameFolder(dir.filePath("client/Test.fev")));
}

TEST_F(Edit, DuplicateKeepsTheNewSounds) {
    doc->swap(doc->planSwap("Test_Bank", 1, sound("n.wav", wavFile(noise(5000)))));
    auto copy = doc->duplicate();
    QTemporaryDir other;
    copy->save(other.filePath("Copy.fev"));
    EXPECT_EQ(FmodDocument::open(other.filePath("Copy.fev"))->exportSample("Test_Bank", 1).samples, noise(5000).samples);
    EXPECT_TRUE(doc->modified());
}

namespace {

class EditWindow : public Edit {
protected:
    void SetUp() override {
        qputenv("LU_AUDIO_OUTPUT", "none");
        Edit::SetUp();
        w = std::make_unique<MainWindow>();
        w->showError = [this](const QString& t) { errors << t; };
        w->show();
        w->open(dir.filePath("Test.fev"));
        view()->askReview = [this](const QString&, bool&) { ++reviews; return review; };
    }
    FmodView* view() { return static_cast<FmodView*>(w->view()); }
    FmodDocument& document() { return static_cast<FmodDocument&>(view()->document()); }
    QTreeWidget* properties() { return view()->findChild<QTreeWidget*>("Properties"); }
    QTreeWidgetItem* item(const QString& top, const QString& name) {
        std::function<QTreeWidgetItem*(QTreeWidgetItem*)> look = [&](QTreeWidgetItem* at) -> QTreeWidgetItem* {
            if (at->text(0) == name) return at;
            for (int i = 0; i < at->childCount(); ++i)
                if (auto* f = look(at->child(i))) return f;
            return nullptr;
        };
        for (int i = 0; i < view()->tree()->topLevelItemCount(); ++i)
            if (view()->tree()->topLevelItem(i)->text(0).startsWith(top)) return look(view()->tree()->topLevelItem(i));
        return nullptr;
    }
    QTreeWidgetItem* property(const QString& name) { return properties()->findItems(name, Qt::MatchExactly | Qt::MatchRecursive).value(0); }
    // The editor of a value, as a double click opens it.
    template <class T> T* edit(const QString& name) {
        QApplication::processEvents();
        properties()->setCurrentItem(property(name), 1);
        properties()->editItem(property(name), 1);
        return properties()->findChild<T*>();
    }
    void done(QWidget* editor) {
        emit properties()->itemDelegate()->commitData(editor);
        emit properties()->itemDelegate()->closeEditor(editor);
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    std::unique_ptr<MainWindow> w;
    QStringList errors;
    int reviews = 0;
    bool review = true;
};

} // namespace

TEST_F(EditWindow, ChangesAValueInTheList) {
    view()->tree()->setCurrentItem(item("Events", "Bang"));
    auto* box = edit<QDoubleSpinBox>("Volume");
    ASSERT_TRUE(box);
    EXPECT_EQ(box->suffix(), " dB");
    EXPECT_EQ(box->maximum(), 0);
    box->setValue(-6);
    done(box);
    EXPECT_EQ(property("Volume")->text(1), "-6 dB");
    EXPECT_NEAR(document().fev().event_groups[0].subgroups[0].events[0].volume, 0.501187, 1e-5);
    EXPECT_TRUE(document().modified());
    EXPECT_EQ(properties()->currentItem(), property("Volume"));
    EXPECT_TRUE(view()->findChild<QLabel*>("Unsaved")->text().contains("Test.fev"));
    // Opened and left alone: the value stays, though the editor rounds it.
    box = edit<QDoubleSpinBox>("Volume");
    ASSERT_TRUE(box);
    const QByteArray before = document().bytes();
    done(box);
    EXPECT_EQ(document().bytes(), before);
    EXPECT_EQ(document().undoStack().count(), 1);
    // The lowest one is silence.
    box = edit<QDoubleSpinBox>("Volume");
    box->setValue(box->minimum());
    done(box);
    EXPECT_EQ(property("Volume")->text(1), "silent");
    EXPECT_EQ(document().fev().event_groups[0].subgroups[0].events[0].volume, 0);
    document().undoStack().undo();
    document().undoStack().undo();
    QApplication::processEvents();
    EXPECT_EQ(property("Volume")->text(1), "0 dB");
    EXPECT_FALSE(view()->findChild<QLabel*>("Unsaved")->isVisible());
}

TEST_F(EditWindow, ChoosesAndRefuses) {
    view()->tree()->setCurrentItem(item("Events", "Hum"));
    auto* box = edit<QComboBox>("Rolloff");
    ASSERT_TRUE(box);
    EXPECT_EQ(box->currentText(), "Custom");
    box->setCurrentIndex(1);
    done(box);
    EXPECT_EQ(property("Rolloff")->text(1), "Linear");
    auto* number = edit<QDoubleSpinBox>("3D min distance");
    ASSERT_TRUE(number);
    number->setValue(5000);
    done(number);
    ASSERT_EQ(errors.size(), 1);
    EXPECT_EQ(property("3D min distance")->text(1), "10");
    // What has no editor.
    EXPECT_FALSE(property("Category")->flags() & Qt::ItemIsEditable);
}

TEST_F(EditWindow, ChangesSeveralEvents) {
    auto* t = view()->tree();
    t->setCurrentItem(item("Events", "Bang"));
    item("Events", "Hum")->setSelected(true);
    EXPECT_TRUE(property("Fade out time")->text(1).contains("others differ"));
    auto* box = edit<QDoubleSpinBox>("Priority");
    ASSERT_TRUE(box);
    box->setValue(12);
    done(box);
    const auto& events = document().fev().event_groups[0].subgroups[0].events;
    EXPECT_EQ(events[0].priority, 12);
    EXPECT_EQ(events[1].priority, 12);
    EXPECT_EQ(document().undoStack().count(), 1);
    t->setCurrentItem(item("Events", "Bang"), 0, QItemSelectionModel::ClearAndSelect);
    EXPECT_FALSE(property("Fade out time")->text(1).contains("others differ"));
}

TEST_F(EditWindow, ReplacesAndExportsASound) {
    const Pcm16 n = noise(4000);
    view()->tree()->setCurrentItem(item("Sound definitions", "Quiet.wav"));
    view()->askSound = [&] { return sound("n.wav", wavFile(n)); };
    bool yes = false;
    SoundSwap asked;
    view()->askSwap = [&](const SoundSwap& s) { asked = s; return yes; };
    auto* replace = view()->findChild<QPushButton*>("Replace");
    ASSERT_TRUE(replace->isVisible());
    replace->click();
    EXPECT_EQ(asked.name, "Quiet");
    EXPECT_FALSE(document().modified());
    yes = true;
    replace->click();
    QApplication::processEvents();
    EXPECT_TRUE(document().modified());
    EXPECT_EQ(property("Encoding")->text(1), "16-bit PCM");
    EXPECT_TRUE(item("Banks", "Test_Bank (3) *"));
    view()->askExport = [&](const QString& name) { return sounds.filePath(name + ".wav"); };
    view()->findChild<QPushButton*>("Export")->click();
    EXPECT_EQ(readFile(sounds.filePath("Quiet.wav")), wavFile(n));
    view()->askSound = [&] { return sound("bad.wav", "nothing"); };
    replace->click();
    QApplication::processEvents();
    EXPECT_EQ(errors.size(), 1);

    review = false;
    EXPECT_FALSE(w->save());
    EXPECT_EQ(readFile(dir.filePath("test_bank.fsb")), bankBytes);
    review = true;
    EXPECT_TRUE(w->save());
    EXPECT_EQ(reviews, 2);
    QApplication::processEvents();
    EXPECT_TRUE(item("Banks", "Test_Bank (3)"));
    EXPECT_NE(readFile(dir.filePath("test_bank.fsb")), bankBytes);
    EXPECT_TRUE(w->save());  // nothing to write, nothing to ask
    EXPECT_EQ(reviews, 2);
}

TEST_F(EditWindow, AsksBeforeClosing) {
    ASSERT_EQ(document().set({event(0)}, setting("event", "volume"), 0.5), "");
    QString asked;
    w->askSave = [&](const QString& t) { asked = t; return QMessageBox::Cancel; };
    EXPECT_FALSE(w->closeTab(0));
    EXPECT_EQ(asked, "Test.fev");
    w->askSave = [&](const QString&) { return QMessageBox::Save; };
    EXPECT_TRUE(w->closeTab(0));
    EXPECT_NE(readFile(dir.filePath("Test.fev")), original);
}

TEST_F(EditWindow, TheReviewListsEverything) {
    ASSERT_EQ(document().set({event(1)}, setting("event", "rolloff"), 0x200000), "");
    document().swap(document().planSwap("Test_Bank", 1, sound("n.wav", wavFile(noise(5000)))));
    QStringList groups;
    bool minorOpen = true, all = false;
    QString note;
    QTimer::singleShot(0, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        ASSERT_TRUE(dialog);
        auto* t = dialog->findChild<QTreeWidget*>("Changes");
        for (int i = 0; i < t->topLevelItemCount(); ++i) groups << t->topLevelItem(i)->text(0) + QString(" %1").arg(t->topLevelItem(i)->childCount());
        minorOpen = t->topLevelItem(t->topLevelItemCount() - 1)->isExpanded();
        note = dialog->findChild<QLabel*>("Overwrites")->text();
        dialog->accept();
    });
    EXPECT_TRUE(askReview(nullptr, document(), document().path(), all));
    EXPECT_EQ(groups, (QStringList{"Files 2", "Settings (2) 2", "Sounds (1) 1", "Minor: the same sounds, stored as PCM like the new one (2) 2",
                                    "Minor: the same changes as the file stores them (1) 1"}));
    EXPECT_FALSE(minorOpen);
    EXPECT_TRUE(note.contains("are kept"));
    QTimer::singleShot(0, [] { qobject_cast<QDialog*>(QApplication::activeModalWidget())->reject(); });
    EXPECT_FALSE(askSwap(nullptr, document().planSwap("Test_Bank", 0, TEST_DATA "/tone.mp3")));
}

namespace {

QStringList clientFiles(const char* pattern) {
    QList<QPair<qint64, QString>> all;
    QDirIterator it(qEnvironmentVariable("LU_FMOD_DIR"), {pattern}, QDir::Files, QDirIterator::Subdirectories);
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

void copyWritable(const QString& from, const QString& to) {
    ASSERT_TRUE(QFile::copy(from, to));
    ASSERT_TRUE(QFile::setPermissions(to, QFile::ReadOwner | QFile::WriteOwner));
}

#define NEEDS_CLIENT() if (!qEnvironmentVariableIsSet("LU_FMOD_DIR")) GTEST_SKIP() << "LU_FMOD_DIR is not set"

} // namespace

TEST(RealFmodEdit, UnchangedProjectsSaveByteForByte) {
    NEEDS_CLIENT();
    int projects = 0, copied = 0, banks = 0;
    for (const QString& path : clientFiles("*.fev")) {
        QTemporaryDir dir;
        auto doc = FmodDocument::open(path);
        doc->saveProject(dir.filePath(QFileInfo(path).fileName()), true);
        EXPECT_FALSE(doc->modified());
        for (const QFileInfo& f : QDir(dir.path()).entryInfoList(QDir::Files)) {
            EXPECT_EQ(readFile(f.filePath()), readFile(QFileInfo(path).absolutePath() + "/" + f.fileName())) << path.toStdString();
            copied += f.suffix() == "fsb";
        }
        ++projects;
    }
    for (const QString& path : clientFiles("*.fsb")) {
        const auto b = FsbBanks(QFileInfo(path).absolutePath()).bytes(QFileInfo(path).completeBaseName().toStdString());
        const QByteArray file = readFile(path);
        EXPECT_TRUE(std::equal(b.begin(), b.end(), bytesOf(file).begin(), bytesOf(file).end())) << path.toStdString();
        ++banks;
    }
    printf("  UNCHANGED projects %d with banks %d, all banks %d\n", projects, copied, banks);
}

TEST(RealFmodEdit, EverySettingChangesAndComesBack) {
    NEEDS_CLIENT();
    int projects = 0, alone = 0;
    long changes = 0, unchangeable = 0;
    for (const QString& path : clientFiles("*.fev")) {
        ++projects;
        auto doc = FmodDocument::open(path);
        const QByteArray original = doc->bytes();
        const auto before = fmod_tree(doc->fev());
        std::set<const Setting*> tried;
        QList<const Setting*> settings;
        for (const auto& s : allSettings()) settings << &s;
        for (const auto& place : allPlaces(*doc))
            for (const Setting* s : settings) {
                if (!belongs(*s, place) || !doc->value(place, *s)) continue;
                if (!changeIt(*doc, place, *s)) {
                    ++unchangeable;
                    continue;
                }
                ++changes;
                // The first of each file: the bytes and what a comparison says.
                if (tried.insert(s).second) {
                    ++alone;
                    const QByteArray changed = doc->bytes();
                    const auto diff = fmod_diff(before, fmod_tree(reopened(changed)));
                    EXPECT_FALSE(diff.empty()) << path.toStdString() << " " << s->field.toStdString();
                    for (const auto& c : diff)
                        EXPECT_TRUE(saysTheSame(c.field, *s)) << path.toStdString() << " " << s->field.toStdString() << " also changed " << c.object << ": " << c.field;
                    doc->undoStack().undo();
                    EXPECT_EQ(doc->bytes(), original) << path.toStdString() << " " << s->field.toStdString();
                    doc->undoStack().redo();
                    EXPECT_EQ(doc->bytes(), changed);
                }
                doc->undoStack().undo();
            }
        EXPECT_EQ(doc->bytes(), original) << path.toStdString();
    }
    printf("  SETTINGS projects %d changes %ld compared %d without another value %ld\n", projects, changes, alone, unchangeable);
}

TEST(RealFmodEdit, OneChangeSavedAndReopened) {
    NEEDS_CLIENT();
    int projects = 0;
    for (const QString& path : clientFiles("*.fev")) {
        QTemporaryDir dir;
        const QString copy = dir.filePath(QFileInfo(path).fileName());
        copyWritable(path, copy);
        auto doc = FmodDocument::open(copy);
        const auto before = fmod_tree(doc->fev());
        const Setting& volume = *findSetting("event", "volume");
        const Setting& category = *findSetting("category", "volume");
        const bool events = allPlaces(*doc)[0].kind == FmodPlace::Event;  // two projects have none
        const Setting& s = events ? volume : category;
        ASSERT_TRUE(changeIt(*doc, {events ? FmodPlace::Event : FmodPlace::Category, 0}, s)) << path.toStdString();
        doc->save(copy);
        const auto diff = fmod_diff(before, fmod_tree(FmodDocument::open(copy)->fev()));
        ASSERT_EQ(diff.size(), 1u) << path.toStdString();
        EXPECT_EQ(diff[0].field, "volume");
        EXPECT_EQ(readFile(backupPath(copy)), readFile(path));
        ++projects;
    }
    printf("  SAVED projects %d\n", projects);
}

TEST(RealFmodEdit, OneSoundOfEveryBankReplaced) {
    NEEDS_CLIENT();
    QTemporaryDir sounds;
    const Pcm16 n = noise(40000, 2, 44100);
    put(sounds.filePath("n.wav"), wavFile(n));
    int projects = 0, pcm = 0, whole = 0, layer2 = 0, layer3 = 0, others = 0, segments = 0, missing = 0, large = 0;
    for (const QString& path : clientFiles("*.fev")) {
        ++projects;
        std::set<QString> done;
        const auto source = FmodDocument::open(path);
        for (const auto& b : source->fev().banks) {
            const QString file = source->banks().file(b.name);
            if (file.isEmpty()) { ++missing; continue; }
            if (!done.insert(file).second) continue;
            const QByteArray bankBefore = readFile(file);
            for (const QString& sound : {sounds.filePath("n.wav"), QString(TEST_DATA "/tone.mp2"), QString(TEST_DATA "/tone.mp3")}) {
                QTemporaryDir dir;
                const QString fevCopy = dir.filePath(QFileInfo(path).fileName()), fsbCopy = dir.filePath(QFileInfo(file).fileName());
                copyWritable(path, fevCopy);
                copyWritable(file, fsbCopy);
                // Music segments ask the other banks for their files' lengths.
                for (const auto& o : source->fev().banks)
                    if (const QString f = source->banks().file(o.name); !f.isEmpty() && !QFile::exists(dir.filePath(QFileInfo(f).fileName())))
                        ASSERT_TRUE(QFile::link(f, dir.filePath(QFileInfo(f).fileName())));
                auto doc = FmodDocument::open(fevCopy);
                const uint32_t last = uint32_t(doc->banks().header(b.name).samples.size() - 1);
                const auto old = doc->banks().header(b.name).samples;
                SoundSwap swap;
                try {
                    swap = doc->planSwap(b.name, last, sound);
                } catch (const std::exception& e) {
                    // As PCM the largest banks would become larger than the program makes them.
                    EXPECT_TRUE(sound.endsWith(".wav") && std::string(e.what()).find("1 GB") != std::string::npos) << file.toStdString() << ": " << e.what();
                    printf("  too large as PCM: %s, %lld bytes now\n", b.name.c_str(), static_cast<long long>(bankBefore.size()));
                    ++large;
                    continue;
                }
                const auto treeBefore = fmod_tree(doc->fev());
                doc->swap(swap);
                doc->save(fevCopy);

                const auto again = FmodDocument::open(fevCopy);
                const auto& now = again->banks().header(b.name).samples;
                ASSERT_EQ(now.size(), old.size());
                EXPECT_EQ(now[last].name, old[last].name);
                if (sound.endsWith(".wav")) {
                    EXPECT_EQ(again->banks().allFrames(b.name, last).samples, n.samples) << file.toStdString();
                    ++pcm;
                    whole += swap.wholeBank;
                } else {
                    EXPECT_EQ(*again->banks().sample(b.name, last).audio, swap.sound.audio) << file.toStdString();
                    EXPECT_EQ(again->banks().allFrames(b.name, last).frames(), swap.sound.frames);
                    EXPECT_FALSE(swap.wholeBank);
                    ++(sound.endsWith("2") ? layer2 : layer3);
                }
                for (uint32_t i = 0; i < last; ++i) {
                    if (swap.wholeBank) {
                        ASSERT_EQ(again->banks().allFrames(b.name, i).samples, source->banks().allFrames(b.name, i).samples) << file.toStdString() << " " << i;
                        ASSERT_EQ(now[i].length_samples, old[i].length_samples);
                        ASSERT_EQ(now[i].loop_end, old[i].loop_end);
                    } else {
                        ASSERT_EQ(*again->banks().sample(b.name, i).audio, *source->banks().sample(b.name, i).audio) << file.toStdString() << " " << i;
                        ASSERT_EQ(now[i].mode, old[i].mode);
                    }
                    ++others;
                }
                for (const auto& c : fmod_diff(treeBefore, fmod_tree(again->fev()))) {
                    EXPECT_TRUE(c.field == "length (ms)" || c.field == "length (seconds)") << c.object << ": " << c.field;
                    segments += c.field == "length (seconds)";
                }
                doc->undoStack().undo();
                doc->save(fevCopy);
                EXPECT_EQ(readFile(fsbCopy), bankBefore) << file.toStdString();
                EXPECT_EQ(readFile(fevCopy), readFile(path)) << path.toStdString();
            }
        }
    }
    printf("  SWAPS projects %d PCM %d (whole bank %d) layer II %d layer III %d; other samples compared %d; segment lengths %d; too large %d; banks without a file %d\n", projects, pcm, whole,
           layer2, layer3, others, segments, large, missing);
}
