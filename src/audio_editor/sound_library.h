#pragma once
// The sound files a .seq can name. It has only a name, without folder or extension, so every
// sound below the client's res/audio counts.

#include <QHash>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace audio_editor {

class SoundLibrary {
public:
    // Where the sounds for this file or folder are: the nearest folder above it called "audio",
    // or else the folder itself.
    static QString rootFor(const QString& path);

    // Reads the names. Below a folder called "audio", or one chosen by hand, with all folders
    // in it; in any other only the files in it, as it could be anything.
    void setRoot(const QString& root, bool byHand = false);
    void refresh();
    QString root() const { return root_; }
    int count() const { return int(files_.size()); }

    // Every file of that name, in any case; the first is the one to use: .ogg before others, as
    // the sequences were made for those, then the least deep.
    QStringList files(const QString& name) const { return files_.value(name.toLower()); }
    QString file(const QString& name) const { return files(name).value(0); }
    QStringList names() const { return names_; }  // sorted, one per name
    std::optional<double> seconds(const QString& name);

private:
    QString root_;
    bool deep_ = false;
    QHash<QString, QStringList> files_;
    QStringList names_;
    QHash<QString, std::optional<double>> seconds_;  // by file
};

} // namespace audio_editor
