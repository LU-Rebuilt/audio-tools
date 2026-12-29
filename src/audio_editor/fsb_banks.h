#pragma once
// The sound banks (.fsb) beside an FMOD project, and their samples as sound; samples can be replaced.

#include "sound_file.h"

#include "fmod/fsb/fsb_types.h"

#include <QDateTime>
#include <QHash>
#include <QPair>
#include <QStringList>

#include <map>
#include <memory>
#include <string_view>
#include <tuple>

namespace audio_editor {

// A sample ready to play.
struct BankSound {
    std::shared_ptr<const Pcm> pcm;        // as long as the bank has it
    size_t end = 0;                        // frames of the source file: a one-shot stops there
    size_t loopStart = 0, loopEnd = 0;     // frames; the end is the first one after the loop
    QString name;
};

// A sample that takes the place of one in a bank's file.
struct BankSample {
    lu::assets::FsbSampleHeader header;
    std::shared_ptr<const std::vector<uint8_t>> audio;
    bool reencoded = false;  // the same sound, only stored as PCM because another one of the bank is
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

    // The audio of a sample as a .wav file can hold it, as long as its source was.
    Pcm16 pcm16(const std::string& bank, uint32_t index, uint32_t lengthMs = 0, bool looped = false);
    // The same with all the frames of the bank, which the encoder filled up.
    Pcm16 allFrames(const std::string& bank, uint32_t index);

    // Samples are replaced in memory. The bank's file changes when bytes() is written.
    BankSample sample(const std::string& bank, uint32_t index);
    // The same for a sample about to be replaced: putting this one back undoes it.
    BankSample keep(const std::string& bank, uint32_t index);
    void setSample(const std::string& bank, uint32_t index, const BankSample& sample);
    // Places whose sample is not the file's.
    std::vector<uint32_t> changed(const std::string& bank) const;
    // Of a changed one: what the file has, and what it will have.
    BankSample inFile(const std::string& bank, uint32_t index) const;
    BankSample current(const std::string& bank, uint32_t index) const;

    // The bank as it would be saved: encrypted when its file is. Throws when another program
    // changed the file since it was opened.
    std::vector<uint8_t> bytes(const std::string& bank);
    // Whether a file holds this bank as it is in memory.
    bool holds(const std::string& bank, const QString& path);
    // It was written there and is read from there from now on.
    void saved(const std::string& bank, const QString& path);

private:
    static std::string lower(const std::string& bank);
    struct Data { std::vector<uint8_t> bytes; std::string_view key; lu::assets::FsbFile file; uint64_t used = 0; };
    const Data& data(const std::string& bank);

    QString folder_;
    QHash<QString, QString> files_;  // by lower-case name
    std::map<std::string, lu::assets::FsbFile> headers_;    // as they are now; all maps are by lower-case name
    using Samples = std::map<uint32_t, BankSample>;
    std::map<std::string, Samples> now_, inFile_;  // of every sample that was ever replaced
    std::map<std::string, QPair<QDateTime, qint64>> stamps_;  // of the files when they were opened
    std::map<std::string, Data> data_;  // whole banks, the last few
    uint64_t clock_ = 0;
    std::map<std::tuple<std::string, uint32_t, uint32_t, bool>, std::shared_ptr<const BankSound>> sounds_;
    size_t soundBytes_ = 0;
};

} // namespace audio_editor
