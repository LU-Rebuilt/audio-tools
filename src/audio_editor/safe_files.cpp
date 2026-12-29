#include "safe_files.h"

#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <filesystem>
#include <stdexcept>
#include <system_error>

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

namespace audio_editor {

namespace {

std::filesystem::path native(const QString& p) { return std::filesystem::path(p.toStdU16String()); }

std::runtime_error failure(const QString& to, const QString& why) {
    return std::runtime_error(("Cannot save " + QFileInfo(to).fileName() + ": " + why).toStdString());
}

// Takes the place of what is there, in one step.
void move(const QString& from, const QString& to) {
    std::error_code e;
    std::filesystem::rename(native(from), native(to), e);
    if (e) throw failure(to, QString::fromStdString(e.message()));
}

QString temporary(const QString& beside) {
    return QFileInfo(beside).absolutePath() + "/." + QFileInfo(beside).fileName() + "." + QUuid::createUuid().toString(QUuid::Id128).left(12) + ".tmp";
}

} // namespace

QString backupPath(const QString& file) {
    const QFileInfo f(file);
    return f.absolutePath() + "/" + f.completeBaseName() + ".before-edits." + f.suffix();
}

SafeFiles::~SafeFiles() {
    for (const File& f : files_) {
        if (!f.done && !f.written.isEmpty()) QFile::remove(f.written);
        if (!f.old.isEmpty() && f.old != f.backup) QFile::remove(f.old);
    }
}

void SafeFiles::add(const QString& path, const QString& backup, std::span<const uint8_t> data, const std::function<bool(const QString&)>& check) {
    const QFileInfo target(path);
    // A link stays one.
    const QString to = target.isSymLink() && target.exists() ? target.canonicalFilePath() : path;
    if (target.exists() && !target.isWritable()) throw failure(to, "the file is write-protected.");
    File f{to, backup, temporary(to), {}, false};
    QFile out(f.written);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw failure(to, out.errorString());
    files_.append(f);
    bool good = out.write(reinterpret_cast<const char*>(data.data()), qint64(data.size())) == qint64(data.size()) && out.flush();
#ifdef Q_OS_WIN
    good = good && _commit(out.handle()) == 0;
#else
    good = good && fsync(out.handle()) == 0;
#endif
    const QString error = out.errorString();
    out.close();
    if (!good || out.error() != QFileDevice::NoError) throw failure(to, error);
    if (target.exists()) out.setPermissions(target.permissions());
    if (!check(f.written)) throw failure(to, "what was written differs from the project when it is read again.");
}

void SafeFiles::commit() {
    try {
        for (File& f : files_) {
            if (QFileInfo::exists(f.to)) {
                // The old file keeps a second name, so that it can be put back.
                const QString old = f.backup.isEmpty() ? temporary(f.to) : f.backup;
                std::error_code e;
                std::filesystem::create_hard_link(native(f.to), native(old), e);
                if (e && !QFile::copy(f.to, old)) throw failure(f.to, "a copy of the old file cannot be made.");
                f.old = old;
            }
            move(f.written, f.to);
            f.done = true;
        }
    } catch (...) {
        for (auto f = files_.rbegin(); f != files_.rend(); ++f) {
            if (!f->done) {
                if (!f->old.isEmpty()) QFile::remove(f->old);
            } else if (f->old.isEmpty()) {
                QFile::remove(f->to);
            } else {
                move(f->old, f->to);
            }
            f->old.clear();
        }
        throw;
    }
}

} // namespace audio_editor
