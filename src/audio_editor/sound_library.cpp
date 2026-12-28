#include "sound_library.h"

#include "sound_file.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>

#include <algorithm>
#include <tuple>

namespace audio_editor {

namespace {
bool isAudioFolder(const QString& path) { return QDir(path).dirName().compare("audio", Qt::CaseInsensitive) == 0; }
}

QString SoundLibrary::rootFor(const QString& path) {
    const QFileInfo info(path);
    const QString own = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    for (QDir d(own);;) {
        if (isAudioFolder(d.absolutePath())) return d.absolutePath();
        if (d.isRoot() || !d.cdUp()) return own;
    }
}

void SoundLibrary::setRoot(const QString& root, bool byHand) {
    root_ = root;
    deep_ = byHand || isAudioFolder(root);
    refresh();
}

void SoundLibrary::refresh() {
    files_.clear();
    names_.clear();
    seconds_.clear();
    if (root_.isEmpty()) return;
    QHash<QString, QString> shown;
    QDirIterator it(root_, {"*.ogg", "*.wav", "*.mp3"}, QDir::Files,
                    deep_ ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        if (info.fileName().startsWith("._")) continue;  // leftovers of old Macs, no sounds
        const QString name = info.completeBaseName();
        files_[name.toLower()].append(info.absoluteFilePath());
        shown.insert(name.toLower(), name);
    }
    for (QStringList& same : files_) {
        auto rank = [](const QString& f) {
            return std::make_tuple(f.endsWith(".ogg", Qt::CaseInsensitive) ? 0 : 1, f.count('/'), f);
        };
        std::sort(same.begin(), same.end(), [&](const QString& a, const QString& b) { return rank(a) < rank(b); });
    }
    names_ = shown.values();
    names_.sort(Qt::CaseInsensitive);
}

std::optional<double> SoundLibrary::seconds(const QString& name) {
    const QString path = file(name);
    if (path.isEmpty()) return {};
    const auto known = seconds_.constFind(path);
    if (known != seconds_.constEnd()) return *known;
    return *seconds_.insert(path, soundSeconds(path));
}

} // namespace audio_editor
