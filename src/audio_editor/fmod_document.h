#pragma once
// An FMOD project as the game has it: a .fev with its .fsb banks beside it. Only shown and
// played so far. Editing will go through an undo command that swaps fev_, as in SeqDocument;
// bytes() already writes whatever fev_ holds.

#include "document.h"
#include "fsb_banks.h"

#include "fmod/fdp/fdp_music.h"
#include "fmod/fev/fev_types.h"

namespace audio_editor {

class FmodDocument : public Document {
    Q_OBJECT
public:
    static std::unique_ptr<FmodDocument> open(const QString& path);

    const lu::assets::FevFile& fev() const { return fev_; }
    const lu::assets::FdpMusic& music() const { return music_; }
    FsbBanks& banks() { return banks_; }

    // The play mode by its meaning; newer files number them differently. Nothing for one that
    // only newer versions of FMOD have.
    std::optional<lu::assets::FevPlayMode> playMode(const lu::assets::FevSoundDefinitionConfig& config) const;

    bool canEdit() const override { return false; }
    QByteArray bytes() const override;
    QString saveFilter() const override { return "FMOD project (*.fev)"; }
    QString suffix() const override { return "fev"; }
    std::unique_ptr<Document> duplicate() const override;

private:
    FmodDocument(const QString& path, const QString& folder, lu::assets::FevFile fev);
    QString folder_;
    lu::assets::FevFile fev_;
    lu::assets::FdpMusic music_;
    FsbBanks banks_;
};

} // namespace audio_editor
