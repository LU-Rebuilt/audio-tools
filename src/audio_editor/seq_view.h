#pragma once
// Editing and playing one sound sequence.

#include "document_view.h"
#include "seq_document.h"

#include <QTimer>

#include <functional>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
namespace lu_widgets { class FloatSpinBox; }

namespace audio_editor {

class SeqView : public DocumentView {
    Q_OBJECT
public:
    SeqView(std::unique_ptr<SeqDocument> document, Services& services);

    void play() override;
    void stop() override;
    void soundsChanged() override;

private:
    // Finds the field in a file; nothing if the file has no sound.
    using Field = std::function<float*(lu::assets::SeqFile&)>;
    lu_widgets::FloatSpinBox* addFloat(QFormLayout* form, const QString& label, const QString& unit, const QString& tip,
                                       bool negative, Field field);
    lu_widgets::FloatSpinBox* makeFloat(const QString& name, const QString& tip, bool negative, Field field);
    QWidget* buildSound();
    QWidget* buildSequence();
    QWidget* buildPlayer();
    void refresh();
    void setSound(const QString& name);
    void chooseSound();
    void updateDistance();
    void updateState();
    QString soundName() const;

    SeqDocument& doc_;
    struct Bound { lu_widgets::FloatSpinBox* box; Field field; };
    std::vector<Bound> floats_;
    QLineEdit* sound_ = nullptr;
    QLabel* soundInfo_ = nullptr;
    QLabel* extra_ = nullptr;
    QComboBox* kind_ = nullptr;
    QCheckBox* loop_ = nullptr;
    QPushButton* useLength_ = nullptr;
    QPushButton* play_ = nullptr;
    QCheckBox* atDistance_ = nullptr;
    QSlider* distance_ = nullptr;
    QLabel* distanceText_ = nullptr;
    QLabel* state_ = nullptr;
    QTimer timer_;
    QString playing_;  // name of the sound that plays
    bool mine_ = false;  // what the player plays is this file
};

} // namespace audio_editor
