#pragma once
// Creating, copying, renaming, moving and deleting the parts of a project's interactive music.
// Each function is one step to undo, and throws std::runtime_error with the reason when it cannot
// be done. Objects are named by their number in the file.
//
// What FMOD Designer works out follows: lengths, counts, lists of names and the order in the
// file. What points to a deleted object goes with it, as lu-assets' fdp_music_edit.h says.

#include "fmod_document.h"

namespace audio_editor {

// ── names to show ───────────────────────────────────────────────────────────
// A .fev has names for cues and parameters only. A segment is called after its first file, and a
// theme after the cues that play it.

QString cueName(const lu::assets::FdpMusic& music, uint32_t cue);
QString musicParameterName(const lu::assets::FdpMusic& music, uint32_t parameter);
QString segmentName(const lu::assets::FdpMusic& music, uint32_t segment);
QString themeName(const lu::assets::FdpMusic& music, uint32_t theme);
QString conditionText(const lu::assets::FdpMusic& music, const std::vector<lu::assets::FdpMusicCondition>& condition);
// The beats of a bar that a step sequence marks: "1, 2½". Empty for none.
QString stepsText(const lu::assets::FevMdSgmd& segment);

// What stops, or changes with it, when the object is deleted. It is empty when nothing uses it.
QStringList musicUsers(const lu::assets::FdpMusic& music, const FmodPlace& place);

// ── cues, parameters and timelines ──────────────────────────────────────────

void createCue(FmodDocument& doc, const QString& name, uint32_t theme);  // 0: none
void renameCue(FmodDocument& doc, uint32_t cue, const QString& name);
void duplicateCue(FmodDocument& doc, uint32_t cue);
void deleteCue(FmodDocument& doc, uint32_t cue);
void setCueTheme(FmodDocument& doc, uint32_t cue, uint32_t theme);       // 0: none

void createMusicParameter(FmodDocument& doc, const QString& name);
void renameMusicParameter(FmodDocument& doc, uint32_t parameter, const QString& name);
void deleteMusicParameter(FmodDocument& doc, uint32_t parameter);

void createTimeline(FmodDocument& doc);
void deleteTimeline(FmodDocument& doc, uint32_t timeline);

// ── themes ──────────────────────────────────────────────────────────────────

void createTheme(FmodDocument& doc);
void duplicateTheme(FmodDocument& doc, uint32_t theme);
void deleteTheme(FmodDocument& doc, uint32_t theme);
// In the list of the theme's start segments, `by` places down.
bool canMoveStart(const FmodDocument& doc, uint32_t segment, int by);
void moveStart(FmodDocument& doc, uint32_t segment, int by);
void setStartCondition(FmodDocument& doc, uint32_t segment, const std::vector<lu::assets::FdpMusicCondition>& condition);

// ── segments ────────────────────────────────────────────────────────────────

void createSegment(FmodDocument& doc, uint32_t theme, const std::string& bank = {}, uint32_t sample = 0);
void duplicateSegment(FmodDocument& doc, uint32_t segment);
void deleteSegments(FmodDocument& doc, const QList<uint32_t>& segments);
void moveSegments(FmodDocument& doc, const QList<uint32_t>& segments, uint32_t theme);
void setStart(FmodDocument& doc, uint32_t segment, bool start);
void setEnd(FmodDocument& doc, uint32_t segment, bool end);
void setTimeline(FmodDocument& doc, const QList<uint32_t>& segments, uint32_t timeline);  // 0: none
void setSteps(FmodDocument& doc, uint32_t segment, uint32_t steps);

void addSegmentFile(FmodDocument& doc, uint32_t segment, const std::string& bank, uint32_t sample);
void setSegmentFile(FmodDocument& doc, uint32_t segment, int file, const std::string& bank, uint32_t sample);
bool canMoveFile(const FmodDocument& doc, uint32_t segment, int file, int by);
void moveSegmentFile(FmodDocument& doc, uint32_t segment, int file, int by);
void removeSegmentFile(FmodDocument& doc, uint32_t segment, int file);

// ── links ───────────────────────────────────────────────────────────────────

void createLink(FmodDocument& doc, uint32_t from, uint32_t to);
void setLinkEnd(FmodDocument& doc, uint32_t link, uint32_t to);
void setLinkStart(FmodDocument& doc, uint32_t link, uint32_t from);  // with the lowest priority there
void setLinkCondition(FmodDocument& doc, uint32_t link, const std::vector<lu::assets::FdpMusicCondition>& condition);
bool canMoveLink(const FmodDocument& doc, uint32_t link, int by);
void moveLink(FmodDocument& doc, uint32_t link, int by);  // in the priority of its segment's links
void deleteLink(FmodDocument& doc, uint32_t link);

} // namespace audio_editor
