#pragma once
// A project with its bank in a folder for temporary files, as a document and in the program's window.

#include "fmod_changes.h"
#include "fmod_document.h"
#include "fmod_samples.h"
#include "fmod_view.h"
#include "main_window.h"
#include "safe_files.h"

#include "fmod/fev/fev_reader.h"

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <gtest/gtest.h>

#include <functional>

namespace fmod_fixtures {

using namespace audio_editor;
using namespace fmod_samples;

inline void put(const QString& path, const QByteArray& data) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly)) << path.toStdString();
    ASSERT_EQ(f.write(data), data.size());
}

inline std::span<const uint8_t> bytesOf(const QByteArray& d) { return {reinterpret_cast<const uint8_t*>(d.constData()), size_t(d.size())}; }
inline FsbSound mpeg(const char* name) { return fsb_sound_from_mpeg(bytesOf(readFile(QString(TEST_DATA "/") + name))); }

// 16-bit samples that no encoder would give back.
inline Pcm16 noise(uint32_t frames, uint16_t channels = 1, uint32_t rate = 32000) {
    Pcm16 p;
    p.rate = rate;
    p.channels = channels;
    uint32_t x = 12345;
    for (size_t i = 0; i < size_t(frames) * channels; ++i) p.samples.push_back(int16_t((x = x * 1664525 + 1013904223) >> 16));
    return p;
}

inline FevFile reopened(const QByteArray& b) { return fev_parse(bytesOf(b)); }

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

inline QStringList differences(const FevFile& a, const FevFile& b) {
    QStringList out;
    for (const auto& c : fmod_diff(fmod_tree(a), fmod_tree(b))) {
        const QString what = c.type == FmodChange::Type::Added ? "+" : c.type == FmodChange::Type::Removed ? "-" : c.type == FmodChange::Type::Reordered ? "~" : "";
        out << what + QString::fromStdString(c.object + (c.field.empty() ? "" : ": " + c.field));
    }
    return out;
}

// projectChanges() in lines.
inline QStringList said(const ProjectChanges& c, bool minor = false) {
    QStringList out;
    for (const auto& o : c.objects) out << wordFor(o.type) + " " + o.kind + " " + o.object + (o.before.isEmpty() ? "" : " from " + o.before);
    for (const auto& s : c.settings)
        if (s.minor == minor) out << s.object + ": " + s.setting + " " + s.before + " > " + s.after;
    return out;
}

// Edits that are one step each.
class Steps : public Edit {
protected:
    // One step that undo and redo take back and forth to the byte, and whose file reads back the same.
    template <class F> QStringList step(const F& change) {
        const QByteArray before = doc->bytes();
        const int steps = doc->undoStack().index();
        change();
        EXPECT_EQ(doc->undoStack().index(), steps + 1);
        const QByteArray after = doc->bytes();
        EXPECT_NE(before, after);
        const FevFile there = reopened(after);
        EXPECT_TRUE(fmod_diff(fmod_tree(there), fmod_tree(doc->fev())).empty());
        const auto wrote = fev_write(there);
        EXPECT_TRUE(std::equal(wrote.begin(), wrote.end(), bytesOf(after).begin(), bytesOf(after).end()));
        doc->undoStack().undo();
        EXPECT_EQ(doc->bytes(), before);
        doc->undoStack().redo();
        EXPECT_EQ(doc->bytes(), after);
        // The counts in the file are those of its content.
        const auto counted = fev_manifest_counts(doc->fev());
        for (const auto& m : doc->fev().manifest) EXPECT_EQ(m.value, counted.at(m.type)) << int(m.type);
        return differences(reopened(before), there);
    }
    QString fails(const std::function<void()>& f) {
        const QByteArray before = doc->bytes();
        const int steps = doc->undoStack().index();
        QString why;
        try { f(); } catch (const std::exception& e) { why = e.what(); }
        EXPECT_FALSE(why.isEmpty());
        EXPECT_EQ(doc->bytes(), before);
        EXPECT_EQ(doc->undoStack().index(), steps);
        return why;
    }
};

class EditWindow : public Edit {
protected:
    void SetUp() override {
        qputenv("LU_AUDIO_OUTPUT", "none");
        Edit::SetUp();
        w = std::make_unique<MainWindow>();
        w->showError = [this](const QString& t) { errors << t; };
        w->show();
        w->open(dir.filePath("Test.fev"));
        view()->ffmpeg.clear();  // whether it is installed makes no difference
        view()->askCheck = [this](const GameCheck& c, bool saving) { checked = c; ++checks; return !saving || anyway; };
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
    GameCheck checked;
    int checks = 0;
    bool anyway = true;
};

// The menus of the objects, with an answer ready for each question.
class CreateWindow : public EditWindow {
protected:
    void SetUp() override {
        EditWindow::SetUp();
        answer();
    }
    void answer() {
        auto* v = view();
        v->askName = [this](const QString&, const QString&, const QString& now, const QString&) { offered = now; return name; };
        v->askChoice = [this](const QString&, const QString&, const QStringList& l, int) { list = l; return int(l.indexOf(choice)); };
        v->askWarning = [this](const QString&, const QString& text, const QStringList& l, const QString&) { warning = text; list = l; return yes; };
    }
    // Runs the entry of the menu of an object. False if it is not there, or grey.
    bool run(QTreeWidgetItem* of, const QString& text) {
        for (const auto& a : view()->actions(of))
            if (a.text == text && a.enabled) {
                a.run();
                QApplication::processEvents();
                return true;
            }
        return false;
    }
    bool run(const QString& top, const QString& object, const QString& text) {
        auto* i = item(top, object);
        if (!i) return false;
        view()->tree()->setCurrentItem(i, 0, QItemSelectionModel::ClearAndSelect);
        return run(i, text);
    }
    QString current() { return view()->tree()->currentItem() ? view()->tree()->currentItem()->text(0) : QString(); }

    std::optional<QString> name;
    QString offered, choice, warning;
    QStringList list;
    bool yes = true;
};

inline QStringList clientFiles(const char* pattern) {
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

inline void copyWritable(const QString& from, const QString& to) {
    ASSERT_TRUE(QFile::copy(from, to));
    ASSERT_TRUE(QFile::setPermissions(to, QFile::ReadOwner | QFile::WriteOwner));
}

#define NEEDS_CLIENT() if (!qEnvironmentVariableIsSet("LU_FMOD_DIR")) GTEST_SKIP() << "LU_FMOD_DIR is not set"

} // namespace fmod_fixtures
