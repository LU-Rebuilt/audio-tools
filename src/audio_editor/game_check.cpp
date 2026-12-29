#include "game_check.h"

#include "fmod/fev/fev_reader.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QMap>

namespace audio_editor {

using namespace lu::assets;

namespace {

struct Known {
    qint64 size = -1;
    QDateTime time;
    std::vector<FevEventId> events;
    QString wrong;
};

const Known& known(const QFileInfo& file) {
    static QHash<QString, Known> all;
    Known& k = all[file.absoluteFilePath()];
    if (k.size == file.size() && k.time == file.lastModified()) return k;
    k = {file.size(), file.lastModified(), {}, {}};
    try {
        const QByteArray d = readFile(file.filePath());
        k.events = fev_event_ids(fev_parse({reinterpret_cast<const uint8_t*>(d.constData()), size_t(d.size())}));
    } catch (const std::exception& e) {
        k.wrong = QString::fromUtf8(e.what());
    }
    return k;
}

QFileInfoList projectsIn(const QDir& folder, int below) {
    QFileInfoList all = folder.entryInfoList({"*.fev"}, QDir::Files, QDir::Name);
    if (below > 0)
        for (const auto& f : folder.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name)) all += projectsIn(QDir(f.filePath()), below - 1);
    return all;
}

std::filesystem::path asPath(const QFileInfo& f) { return f.absoluteFilePath().toStdU16String(); }

} // namespace

ProjectsBeside projectsBeside(const QString& path) {
    ProjectsBeside found;
    if (path.isEmpty()) return found;
    const QFileInfo me(path);
    QDir root = me.absoluteDir();
    int below = 0;
    // The client's are up to two folders down.
    for (QDir up = root; ;) {
        if (up.dirName().compare("NDAudio", Qt::CaseInsensitive) == 0) {
            root = up;
            below = 3;
            break;
        }
        if (!up.cdUp()) break;
    }
    for (const auto& f : projectsIn(root, below)) {
        if (f == me || f.fileName().contains(".before-edits.") || fev_other_language(asPath(me), asPath(f))) continue;
        const Known& k = known(f);
        const QString name = root.relativeFilePath(f.absoluteFilePath());
        if (!k.wrong.isEmpty()) found.broken << name + ": " + k.wrong;
        else found.projects.push_back({name.toStdString(), k.events});
    }
    return found;
}

GameCheck gameCheck(const FevFile& project, const QString& path) {
    GameCheck out;
    const auto beside = projectsBeside(path);
    out.events = int(fev_event_ids(project).size());
    out.beside = int(beside.projects.size());
    QStringList master, twice, paths, types;
    QMap<QString, QStringList> elsewhere;
    for (const auto& p : fev_game_check(project, beside.projects)) {
        const QString where = QString::fromStdString(p.path), other = QString::fromStdString(p.other);
        switch (p.kind) {
        case FevGameProblem::IN_MASTER: master << where; break;
        case FevGameProblem::SAME_GUID: twice << where + " and " + other; break;
        case FevGameProblem::GUID_IN_FILE: elsewhere[QString::fromStdString(p.file)] << (where == other ? where : where + " and " + other); break;
        case FevGameProblem::SAME_PATH: paths << where; break;
        case FevGameProblem::PROPERTY_TYPE: types << where + ": " + other + (other.endsWith("AOE") ? " has to be a float" : " has to be a string"); break;
        }
    }
    auto add = [&](const QString& text, const QStringList& where, bool silence = true) {
        if (!where.isEmpty()) out.problems.append({text, where, silence});
    };
    add("These events are directly in the category master. Give them one below it.", master);
    add("These events have the same GUID. A duplicate of one gets a new GUID.", twice);
    for (auto i = elsewhere.cbegin(); i != elsewhere.cend(); ++i)
        add(i.key() + " has events with the same GUIDs. That does no harm if the game does not load both files.", i.value());
    add("These user properties have the wrong type.", types);
    add("These files are broken, or not for this version of FMOD. The game's own files have to be there and whole.", beside.broken);
    add("There is more than one event with this path. The game may not get to know both.", paths, false);
    return out;
}

} // namespace audio_editor
