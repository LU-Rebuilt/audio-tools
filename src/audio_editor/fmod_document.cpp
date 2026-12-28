#include "fmod_document.h"

#include "fmod/fev/fev_reader.h"
#include "fmod/fev/fev_writer.h"

#include <QFileInfo>

namespace audio_editor {

using namespace lu::assets;

FmodDocument::FmodDocument(const QString& path, const QString& folder, FevFile fev)
    : Document(path, QFileInfo(path).completeBaseName() + " copy"), folder_(folder), fev_(std::move(fev)), banks_(folder) {
    // Music that cannot be read is no reason to hide the events; the properties say so.
    if (fev_.music_data.unparsed.empty()) music_ = fdp_music_model(fev_);
}

std::unique_ptr<FmodDocument> FmodDocument::open(const QString& path) {
    const QByteArray data = readFile(path);
    FevFile fev = fev_parse({reinterpret_cast<const uint8_t*>(data.constData()), size_t(data.size())});
    return std::unique_ptr<FmodDocument>(new FmodDocument(path, QFileInfo(path).absolutePath(), std::move(fev)));
}

std::optional<FevPlayMode> FmodDocument::playMode(const FevSoundDefinitionConfig& config) const {
    if (fev_.version < 0x00410000) return config.play_mode;
    FevPlayMode mode;
    if (fev_play_mode_from_v41(static_cast<uint32_t>(config.play_mode), mode)) return mode;
    return {};
}

QByteArray FmodDocument::bytes() const {
    const auto d = fev_write(fev_);
    return {reinterpret_cast<const char*>(d.data()), qsizetype(d.size())};
}

std::unique_ptr<Document> FmodDocument::duplicate() const {
    std::unique_ptr<FmodDocument> copy(new FmodDocument(path_, folder_, fev_));
    copy->path_.clear();
    copy->undoStack().resetClean();
    return copy;
}

} // namespace audio_editor
