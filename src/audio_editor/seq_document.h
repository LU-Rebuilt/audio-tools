#pragma once
// A NetDevil sound sequence (.seq). The format is explained in lu-assets,
// src/netdevil/audio/seq/README.md.

#include "document.h"

#include "netdevil/audio/seq/seq_types.h"

#include <optional>

namespace audio_editor {

class SeqDocument : public Document {
    Q_OBJECT
public:
    static std::unique_ptr<SeqDocument> open(const QString& path);
    static std::unique_ptr<SeqDocument> create();  // one empty sound, the usual values

    const lu::assets::SeqFile& file() const { return file_; }

    // One step on the undo stack; none when nothing changes.
    void edit(const QString& what, const lu::assets::SeqFile& next);

    // Another sound, and with its duration (seconds) the length that goes with it.
    // Throws SeqError for a name that is too long.
    void setSound(const QString& name, std::optional<double> duration);

    // The wait before the sound. The length moves along if it was the one that goes with the sound.
    void setStartTime(float seconds, std::optional<double> duration);

    QByteArray bytes() const override;
    QString saveFilter() const override { return "Sound sequence (*.seq)"; }
    QString suffix() const override { return "seq"; }
    std::unique_ptr<Document> duplicate() const override;

private:
    SeqDocument(const QString& path, const QString& newName, const lu::assets::SeqFile& file);
    friend class SeqEdit;
    lu::assets::SeqFile file_;
};

QString kindName(uint32_t kind);

} // namespace audio_editor
