#include "document.h"

#include "fmod_document.h"
#include "seq_document.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <stdexcept>

namespace audio_editor {

QByteArray readFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw std::runtime_error(("Cannot read " + QFileInfo(path).fileName() + ": " + f.errorString()).toStdString());
    return f.readAll();
}

Document::Document(const QString& path, const QString& newName) : path_(path), newName_(newName) {
    connect(&undo_, &QUndoStack::indexChanged, this, &Document::changed);
    connect(&undo_, &QUndoStack::cleanChanged, this, &Document::changed);
}

// The undo stack still reports changes while it is taken down, when nobody can use them.
Document::~Document() { undo_.disconnect(this); }

std::unique_ptr<Document> Document::open(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "seq") return SeqDocument::open(path);
    if (suffix == "fev") return FmodDocument::open(path);
    throw std::runtime_error((QFileInfo(path).fileName() + " is not a kind of file this program can open.").toStdString());
}

QString Document::openFilter() { return "Sound files (*.seq *.fev);;Sound sequences (*.seq);;FMOD projects (*.fev)"; }

QString Document::title() const { return path_.isEmpty() ? newName_ : QFileInfo(path_).fileName(); }

void Document::save(const QString& to) {
    const QByteArray data = bytes();
    QSaveFile f(to);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
        throw std::runtime_error(("Cannot save " + QFileInfo(to).fileName() + ": " + f.errorString()).toStdString());
    path_ = to;
    undo_.setClean();
    emit changed();
}

} // namespace audio_editor
