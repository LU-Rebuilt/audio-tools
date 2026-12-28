#pragma once
// The sound banks (.fsb) beside an FMOD project, and their samples as sound.

#include "sound_file.h"

#include "fmod/fsb/fsb_types.h"

#include <QHash>
#include <QStringList>

#include <map>
#include <tuple>

namespace audio_editor {

// A sample ready to play.
struct BankSound {
    std::shared_ptr<const Pcm> pcm;        // as long as the bank has it
    size_t end = 0;                        // frames of the source file: a one-shot stops there
    size_t loopStart = 0, loopEnd = 0;     // frames; the end is the first one after the loop
    QString name;
};

class FsbBanks {
public:
    explicit FsbBanks(const QString& folder);

    QString file(const std::string& bank) const;  // empty if there is none

    // The bank's list of samples; reads only the start of the file. Throws std::runtime_error.
    const lu::assets::FsbFile& header(const std::string& bank);

    // Decodes MPEG and 16-bit PCM, all that the game's banks have. `lengthMs` and `looped`: see
    // lu-assets' fsb_source(). Throws std::runtime_error with a message to show.
    std::shared_ptr<const BankSound> sound(const std::string& bank, uint32_t index, uint32_t lengthMs = 0, bool looped = false);

private:
    struct Data { std::vector<uint8_t> bytes; uint64_t used = 0; };
    const std::vector<uint8_t>& data(const std::string& bank);

    QString folder_;
    QHash<QString, QString> files_;  // by lower-case name
    std::map<std::string, lu::assets::FsbFile> headers_;
    std::map<std::string, Data> data_;  // whole banks, the last few
    uint64_t clock_ = 0;
    std::map<std::tuple<std::string, uint32_t, uint32_t, bool>, std::shared_ptr<const BankSound>> sounds_;
    size_t soundBytes_ = 0;
};

} // namespace audio_editor
