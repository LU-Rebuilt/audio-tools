#include "seq_document.h"

#include "seq_timing.h"

#include "netdevil/audio/seq/seq_reader.h"
#include "netdevil/audio/seq/seq_writer.h"

#include <QFileInfo>
#include <QUndoCommand>

#include <cmath>

namespace audio_editor {

using lu::assets::SeqFile;

// Files are a few hundred bytes, so a step keeps the whole file before and after.
class SeqEdit : public QUndoCommand {
public:
    SeqEdit(SeqDocument* doc, const QString& what, const SeqFile& next)
        : QUndoCommand(what), doc_(doc), before_(doc->file_), after_(next) {}
    void undo() override { doc_->file_ = before_; }
    void redo() override { doc_->file_ = after_; }

private:
    SeqDocument* doc_;
    SeqFile before_, after_;
};

SeqDocument::SeqDocument(const QString& path, const QString& newName, const SeqFile& file)
    : Document(path, newName), file_(file) {}

std::unique_ptr<SeqDocument> SeqDocument::open(const QString& path) {
    const QByteArray data = readFile(path);
    const SeqFile file = lu::assets::seq_parse({reinterpret_cast<const uint8_t*>(data.constData()), size_t(data.size())});
    return std::unique_ptr<SeqDocument>(new SeqDocument(path, {}, file));
}

std::unique_ptr<SeqDocument> SeqDocument::create() {
    SeqFile file;
    file.inner_cone = 20.0f;
    file.outer_cone = 100.0f;
    file.sounds.emplace_back();
    return std::unique_ptr<SeqDocument>(new SeqDocument({}, "New sequence", file));
}

std::unique_ptr<Document> SeqDocument::duplicate() const {
    const QString name = path_.isEmpty() ? newName_ : QFileInfo(path_).completeBaseName();
    std::unique_ptr<SeqDocument> copy(new SeqDocument({}, name + " copy", file_));
    copy->undoStack().resetClean();  // it is in no file yet: ask before it is lost
    return copy;
}

QByteArray SeqDocument::bytes() const {
    const auto data = lu::assets::seq_write(file_);
    return QByteArray(reinterpret_cast<const char*>(data.data()), qsizetype(data.size()));
}

void SeqDocument::edit(const QString& what, const SeqFile& next) {
    if (lu::assets::seq_write(next) == lu::assets::seq_write(file_)) return;
    undoStack().push(new SeqEdit(this, what, next));
}

void SeqDocument::setSound(const QString& name, std::optional<double> duration) {
    SeqFile next = file_;
    if (next.sounds.empty()) next.sounds.emplace_back();
    auto& sound = next.sounds.front();
    const std::string text = name.toStdString();
    // The same name again keeps the filler behind it.
    if (sound.name() != text) sound.set_name(text);
    if (duration) next.length = lengthFor(sound.start_time, *duration);
    edit("Sound", next);
}

void SeqDocument::setStartTime(float seconds, std::optional<double> duration) {
    SeqFile next = file_;
    if (next.sounds.empty()) return;
    auto& start = next.sounds.front().start_time;
    // The shipped lengths are cut off after the hundredths, or a hundredth less.
    if (duration && std::abs(next.length - lengthFor(start, *duration)) < 0.015f) next.length = lengthFor(seconds, *duration);
    start = seconds;
    edit("Start time", next);
}

QString kindName(uint32_t kind) {
    switch (kind) {
    case 0: return "Not loaded";
    case 1: return "Sound";
    case 2: return "Placed sound";
    case 3: return "Music script";
    }
    return QString("Unknown (%1)").arg(kind);
}

} // namespace audio_editor
