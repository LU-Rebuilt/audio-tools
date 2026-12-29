// The audio editor: events the way the game finds them, and the check for it.

#include "fmod_edit_fixtures.h"

#include "fmod_dialogs.h"
#include "game_check.h"

#include "fmod/fev/fev_edit.h"

#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTimer>

using namespace fmod_fixtures;

namespace {

// Projects without a bank, in a folder like the client's.
class Folder : public testing::Test {
protected:
    // `guids`: one event each, "Top/e0" and on.
    QString write(const QString& place, const std::vector<uint8_t>& guids, const QByteArray& instead = {}) {
        FevFile f;
        f.version = FEV_VERSION;
        f.project_name = "P";
        f.root_category.name = "master";
        f.root_category.subcategories = {fev_new_category("SFX")};
        f.event_groups.resize(1);
        f.event_groups[0].name = "Top";
        for (const uint8_t g : guids) {
            FevEvent e = fev_new_event("e" + std::to_string(f.event_groups[0].events.size()), FEV_VERSION);
            std::fill(std::begin(e.guid), std::end(e.guid), g);
            e.category = "SFX";
            f.event_groups[0].events.push_back(e);
        }
        const QString path = dir.filePath(place);
        EXPECT_TRUE(QDir().mkpath(QFileInfo(path).path()));
        put(path, instead.isEmpty() ? fev(f) : instead);
        return path;
    }
    QTemporaryDir dir;
};

QStringList texts(const GameCheck& c) {
    QStringList all;
    for (const auto& p : c.problems) all << QString("%1%2: %3").arg(p.silence ? "" : "risk: ", p.text.section(". ", 0, 0), p.where.join(", "));
    return all;
}

QString guidOf(const FevEvent& e) { return QString::fromStdString(fev_guid_text(e.guid)); }

} // namespace

TEST_F(Folder, OnlyWhatTheGameLoadsTogether) {
    const QString me = write("NDAudio/Ambience/One/one.fev", {1});
    write("NDAudio/UI/ui.fev", {2});
    write("NDAudio/UI/ui.before-edits.fev", {2});
    write("NDAudio/VO/French/VO.fev", {3});
    write("NDAudio/VO/German/vo.fev", {3});
    write("Other/other.fev", {1});
    QStringList names;
    for (const auto& p : projectsBeside(me).projects) names << QString::fromStdString(p.file);
    EXPECT_EQ(names, (QStringList{"UI/ui.fev", "VO/French/VO.fev", "VO/German/vo.fev"}));
    // Of the speech one language is loaded.
    names.clear();
    for (const auto& p : projectsBeside(dir.filePath("NDAudio/VO/German/vo.fev")).projects) names << QString::fromStdString(p.file);
    EXPECT_EQ(names, (QStringList{"Ambience/One/one.fev", "UI/ui.fev"}));
    // Outside of the client's folder it is only the project's own one.
    const QString alone = write("Mine/a.fev", {7});
    write("Mine/below/b.fev", {8});
    EXPECT_TRUE(projectsBeside(alone).projects.empty());
    write("Mine/c.fev", {9});
    EXPECT_EQ(projectsBeside(alone).projects.size(), 1u);
    EXPECT_TRUE(projectsBeside({}).projects.empty());
}

TEST_F(Folder, SeesAFileThatChanged) {
    const QString me = write("a.fev", {1});
    const FevFile project = reopened(readFile(me));
    write("b.fev", {2});
    EXPECT_TRUE(gameCheck(project, me).problems.isEmpty());
    EXPECT_EQ(gameCheck(project, me).beside, 1);
    write("b.fev", {2, 1});
    EXPECT_EQ(texts(gameCheck(project, me)), QStringList{"b.fev has events with the same GUIDs: Top/e0 and Top/e1"});
    write("b.fev", {}, "FEV1 but no more");
    const auto c = gameCheck(project, me);
    ASSERT_EQ(c.problems.size(), 1);
    EXPECT_TRUE(c.problems[0].where[0].startsWith("b.fev: ")) << c.problems[0].where[0].toStdString();
}

TEST_F(CreateWindow, NewGuidsAreNotThoseOfOtherProjects) {
    // Nothing random can be waited for: what is taken is what the check would find.
    createEvent(document(), 1, "One", 0);
    duplicateGroup(document(), 0);
    std::set<QString> guids;
    for (size_t i = 0; i < document().eventCount(); ++i) guids.insert(guidOf(document().event(int(i))));
    EXPECT_EQ(guids.size(), document().eventCount());
    EXPECT_TRUE(gameCheck(document().fev(), document().path()).problems.isEmpty());
}

TEST_F(CreateWindow, TheGuidIsShownAndCopied) {
    view()->tree()->setCurrentItem(item("Events", "Bang"));
    QApplication::processEvents();
    const QString guid = guidOf(document().event(0));
    EXPECT_EQ(guid, "{676e6142-0000-0000-0000-000000000000}");  // "Bang", the first four as a number
    ASSERT_TRUE(property("GUID"));
    EXPECT_EQ(property("GUID")->text(1), guid);
    ASSERT_TRUE(run("Events", "Bang", "Copy GUID"));
    EXPECT_EQ(QApplication::clipboard()->text(), guid);
    item("Events", "Hum")->setSelected(true);
    ASSERT_TRUE(run(item("Events", "Bang"), "Copy GUIDs"));
    EXPECT_EQ(QApplication::clipboard()->text(), guid + "\n" + guidOf(document().event(1)));
    // It stays when the event gets another name and place.
    name = "Bong";
    ASSERT_TRUE(run("Events", "Bang", "Rename…"));
    choice = "Root";
    ASSERT_TRUE(run("Events", "Bong", "Move to…"));
    int found = 0;
    for (size_t i = 0; i < document().eventCount(); ++i) found += document().eventPath(int(i)) == "Root/Bong" && guidOf(document().event(int(i))) == guid;
    EXPECT_EQ(found, 1);
}

TEST_F(CreateWindow, NoEventGetsIntoMaster) {
    choice = "/a/Both";
    name = "Boom";
    ASSERT_TRUE(run("Events", "Effects", "New simple event…"));
    EXPECT_EQ(property("Category")->text(1), "SFX");
    ASSERT_TRUE(run("Events", "Boom", "Category…"));
    EXPECT_EQ(list, QStringList{"SFX"});
    // The last category goes: its events need a new one.
    name = "Sounds";
    ASSERT_TRUE(run("Categories", "SFX", "Delete…"));
    EXPECT_EQ(list.size(), 3) << list.join(", ").toStdString();
    for (size_t i = 0; i < document().eventCount(); ++i) EXPECT_EQ(document().event(int(i)).category, "Sounds");
    ASSERT_EQ(document().categoryCount(), 2u);
    // Not when the question is not answered.
    name.reset();
    ASSERT_TRUE(run("Categories", "Sounds", "Delete…"));
    EXPECT_EQ(document().categoryCount(), 2u);
    // With several to choose from.
    name = "Third";
    ASSERT_TRUE(run("Categories", "master", "New category…"));
    name = "Fourth";
    ASSERT_TRUE(run("Categories", "master", "New category…"));
    choice = "Fourth";
    ASSERT_TRUE(run("Categories", "Sounds", "Delete…"));
    EXPECT_EQ(list, (QStringList{"Third", "Fourth"}));
    EXPECT_EQ(document().event(0).category, "Fourth");
    EXPECT_TRUE(errors.isEmpty()) << errors.join("; ").toStdString();
}

namespace {
class InMaster : public CreateWindow {
protected:
    // As another program can leave it: everything in the only category there is.
    void SetUp() override {
        CreateWindow::SetUp();
        FevFile f = project();
        f.root_category.subcategories.clear();
        for (auto& e : f.event_groups[0].subgroups[0].events) e.category = "master";
        load(f);
        ASSERT_TRUE(w->closeTab(0));
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        w->open(dir.filePath("Test.fev"));
        auto* v = view();
        v->ffmpeg.clear();
        v->askCheck = [this](const GameCheck& c, bool saving) { checked = c; ++checks; return !saving || anyway; };
        v->askReview = [this](const QString&, bool&) { ++reviews; return review; };
        answer();
    }
};
} // namespace

TEST_F(InMaster, OffersACategoryFirst) {
    EXPECT_FALSE(hasCategory(document()));
    // Not answered: nothing happens.
    choice = "/a/Both";
    ASSERT_TRUE(run("Events", "Effects", "New multi-track event…"));
    ASSERT_TRUE(run("Events", "Bang", "Duplicate"));
    ASSERT_TRUE(run("Events", "Bang", "Category…"));
    EXPECT_EQ(document().bytes(), original);
    EXPECT_THROW(createEvent(document(), 0, "x", 0), std::runtime_error);
    EXPECT_THROW(duplicateGroup(document(), 0), std::runtime_error);
    EXPECT_EQ(document().bytes(), original);
    // The new event has the name of the new category here, as every question gets one answer.
    name = "SFX";
    ASSERT_TRUE(run("Events", "Effects", "New multi-track event…"));
    EXPECT_EQ(current(), "SFX");
    EXPECT_EQ(document().categoryPath(1), "SFX");
    EXPECT_EQ(document().event(2).category, "SFX");
    // A copy is not in master, even if the original is.
    ASSERT_TRUE(run("Events", "Bang", "Duplicate"));
    EXPECT_EQ(property("Category")->text(1), "SFX");
    EXPECT_EQ(document().event(0).category, "master");
}

TEST_F(InMaster, SavingWarnsAndCanGoOn) {
    renameEvent(document(), 0, "Bing");
    anyway = false;
    EXPECT_FALSE(w->save());
    EXPECT_EQ(checks, 1);
    EXPECT_EQ(reviews, 0);
    EXPECT_EQ(readFile(dir.filePath("Test.fev")), original);
    EXPECT_EQ(texts(checked), QStringList{"These events are directly in the category master: Root/Effects/Bing, Root/Effects/Hum"});
    anyway = true;
    EXPECT_TRUE(w->save());
    EXPECT_EQ(reviews, 1);
    EXPECT_NE(readFile(dir.filePath("Test.fev")), original);
    // Nothing to write: no question either.
    EXPECT_TRUE(w->save());
    EXPECT_EQ(checks, 2);
    // Undo cannot leave it like that without the next warning.
    createCategory(document(), 0, "SFX");
    setCategory(document(), {0, 1}, 1);
    EXPECT_TRUE(w->save());
    EXPECT_EQ(checks, 2);
    document().undoStack().undo();
    EXPECT_TRUE(w->save());
    EXPECT_EQ(checks, 3);
}

TEST_F(CreateWindow, CheckOnRequest) {
    QAction* action = nullptr;
    for (auto* a : w->findChildren<QAction*>())
        if (a->text().contains("for the game")) action = a;
    ASSERT_TRUE(action);
    EXPECT_TRUE(action->isEnabled());
    action->trigger();
    EXPECT_EQ(checks, 1);
    EXPECT_TRUE(checked.problems.isEmpty());
    EXPECT_EQ(checked.events, 2);
    // A copy beside it has all its GUIDs.
    ASSERT_TRUE(QFile::copy(dir.filePath("Test.fev"), dir.filePath("Copy.fev")));
    std::vector<FevUserProperty> p{{"NDAudioMixerProgram", FevUserPropertyType::INTEGER, uint32_t(1)}};
    setUserProperties(document(), event(1), p);
    action->trigger();
    EXPECT_EQ(texts(checked), (QStringList{"Copy.fev has events with the same GUIDs: Root/Effects/Bang, Root/Effects/Hum",
                                           "These user properties have the wrong type.: Root/Effects/Hum: NDAudioMixerProgram has to be a string"}));
    w->newSequence();
    EXPECT_FALSE(action->isEnabled());
}

TEST(GameCheck, Window) {
    auto look = [](const GameCheck& c, bool saving, const std::function<void(QDialog*)>& at) {
        QTimer::singleShot(0, [&] {
            auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            ASSERT_TRUE(d);
            at(d);
        });
        return askCheck(nullptr, c, saving);
    };
    EXPECT_FALSE(look({{}, 2, 0}, false, [](QDialog* d) {
        EXPECT_TRUE(d->findChild<QLabel*>("Result")->text().startsWith("Nothing found"));
        EXPECT_FALSE(d->findChild<QTreeWidget*>("Problems"));
        d->reject();
    }));
    const GameCheck bad{{{"Text", {"a", "b"}}}, 2, 3}, risky{{{"Text", {"a"}, false}}, 2, 3};
    EXPECT_TRUE(look(bad, true, [](QDialog* d) {
        EXPECT_TRUE(d->findChild<QLabel*>("Result")->text().contains("no sound at all"));
        EXPECT_EQ(d->findChild<QTreeWidget*>("Problems")->topLevelItem(0)->text(0), "Text (2)");
        d->findChild<QDialogButtonBox*>()->accepted();
    }));
    EXPECT_FALSE(look(risky, true, [](QDialog* d) {
        EXPECT_FALSE(d->findChild<QLabel*>("Result")->text().contains("no sound at all"));
        d->reject();
    }));
}

TEST_F(Edit, SavingUnderAnotherNameSaysSo) {
    auto said = [&](const QString& to) {
        QString text;
        QTimer::singleShot(0, [&] {
            auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            ASSERT_TRUE(d);
            text = d->findChild<QLabel*>("Overwrites")->text();
            d->reject();
        });
        bool all = false;
        askReview(nullptr, *doc, to, all);
        return text;
    };
    renameEvent(*doc, 0, "Bing");
    EXPECT_FALSE(said(doc->path()).contains("fixed list"));
    EXPECT_FALSE(said(sounds.filePath("test.fev")).contains("fixed list"));
    EXPECT_TRUE(said(sounds.filePath("New.fev")).contains("fixed list"));
}

TEST(RealFmodCheck, NothingIsWrongInTheClient) {
    NEEDS_CLIENT();
    int projects = 0, events = 0, least = 1000;
    for (const QString& path : clientFiles("*.fev")) {
        const auto c = gameCheck(reopened(readFile(path)), path);
        EXPECT_TRUE(c.problems.isEmpty()) << path.toStdString() << ": " << texts(c).join("\n").toStdString();
        ++projects;
        events += c.events;
        least = std::min(least, c.beside);
    }
    EXPECT_GE(least, 30);  // the other projects were found
    printf("  CHECK projects %d events %d beside at least %d\n", projects, events, least);
}
