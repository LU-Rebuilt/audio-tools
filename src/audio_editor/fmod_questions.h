#pragma once
// The windows that ask for what a new or changed object of an FMOD project needs.

#include "fmod_objects.h"
#include "sound_encoder.h"

#include "fmod/fev/fev_edit.h"

#include <QWidget>

class QTableWidget;

namespace audio_editor {

std::optional<QString> askName(QWidget* parent, const QString& title, const QString& label, const QString& now, const QString& note);

// One of a list that can be searched; -1: none was picked.
int askChoice(QWidget* parent, const QString& title, const QString& label, const QStringList& list, int now);

// `list` is shown under the text, all of it. True for the button that does it.
bool askWarning(QWidget* parent, const QString& title, const QString& text, const QStringList& list, const QString& button);

std::optional<std::vector<lu::assets::FevUserProperty>> askUserProperties(QWidget* parent, const QString& title,
                                                                          const std::vector<lu::assets::FevUserProperty>& now);

struct CurveQuestion {
    QString title, value, parameter;  // names; `parameter` says what the curve follows
    std::vector<lu::assets::FevEffectEnvelopePoint> points;
    // For the values in the effect's own unit; without it they go from 0 to 1. `scale`: the envelope's.
    const lu::assets::FevEffectCurve* curve = nullptr;
    uint32_t scale = 0;
    double shown(double value) const { return curve ? curve->shown(value, scale) : value; }
    double stored(double shown) const { return curve ? curve->stored(shown, scale) : shown; }
    double lowest() const { return curve ? double(curve->minimum) : 0; }
    double highest() const { return curve ? double(curve->maximum) : 1; }
};
std::optional<std::vector<lu::assets::FevEffectEnvelopePoint>> askCurve(QWidget* parent, const CurveQuestion& curve);

// Nothing for Cancel; an empty list for no condition. FMOD takes one at most.
std::optional<std::vector<lu::assets::FdpMusicCondition>> askCondition(QWidget* parent, const QString& title, const lu::assets::FdpMusic& music,
                                                                       const std::vector<lu::assets::FdpMusicCondition>& now);

// The beats of a bar where links "on beat" can leave the segment, as a step sequence.
std::optional<uint32_t> askSteps(QWidget* parent, const QString& title, int beats, uint32_t now);

// How a file that is no MPEG audio goes into a bank that has some.
enum class Encode { Cancel, Mpeg, Pcm };
Encode askEncoding(QWidget* parent, const QString& file, const QString& bank, MpegSettings& settings);

struct BankQuestion {
    QString name;
    lu::assets::FevBankLoadMode mode = lu::assets::FevBankLoadMode::DECOMPRESS_INTO_MEMORY;
};
bool askBank(QWidget* parent, BankQuestion& bank);

// `definition`: the path for a new sound definition, empty for none. True to put the sound in.
bool askAddition(QWidget* parent, const SoundAddition& addition, QString& definition);

// The curve's picture, where its points can be moved with the mouse.
class CurveEditor : public QWidget {
    Q_OBJECT
public:
    using Points = std::vector<lu::assets::FevEffectEnvelopePoint>;
    explicit CurveEditor(QWidget* parent = nullptr);
    const Points& points() const { return points_; }
    void setPoints(const Points& points);
    void setEnds(const QString& lowest, const QString& highest) { lowest_ = lowest; highest_ = highest; }
    int selected() const { return selected_; }
    void select(int point);
    void add(double position, double value);
    void remove(int point);
    void move(int point, double position, double value);  // not past its neighbours
    QSize sizeHint() const override { return {520, 240}; }

signals:
    void edited();
    void selectedPoint(int point);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent*) override { dragging_ = false; }
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    QRectF area() const;
    QPointF at(const lu::assets::FevEffectEnvelopePoint& p) const;
    int pointAt(const QPointF& mouse) const;

    Points points_;
    QString lowest_ = "0", highest_ = "1";
    int selected_ = 0;
    bool dragging_ = false;
};

} // namespace audio_editor
