#pragma once
// Writes several files so that either all of them are new or none is.

#include <QList>
#include <QString>

#include <cstdint>
#include <functional>
#include <span>

namespace audio_editor {

// "folder/Name.before-edits.fev"
QString backupPath(const QString& file);

class SafeFiles {
public:
    SafeFiles() = default;
    ~SafeFiles();  // takes away what was not committed
    SafeFiles(const SafeFiles&) = delete;

    // Writes a temporary file beside `to` and asks `check` about it. `backup`, when given, is
    // where the old file stays. All throw std::runtime_error, and the old files are as before.
    void add(const QString& to, const QString& backup, std::span<const uint8_t> data, const std::function<bool(const QString&)>& check);
    void commit();

private:
    struct File { QString to, backup, written, old; bool done = false; };
    QList<File> files_;
};

} // namespace audio_editor
