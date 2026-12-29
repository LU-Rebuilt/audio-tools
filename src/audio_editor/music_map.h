#pragma once
// A drawing of one theme of the interactive music: its segments from left to right in the order
// they play, and the links between them.

#include "fmod/fdp/fdp_music.h"

#include <QPainterPath>
#include <QWidget>

#include <map>

namespace audio_editor {

class MusicMap : public QWidget {
    Q_OBJECT
public:
    explicit MusicMap(QWidget* parent = nullptr);

    void show(const lu::assets::FdpMusic& music, uint32_t theme);
    uint32_t theme() const { return theme_; }
    // 0: none.
    void select(uint32_t segment, uint32_t link);
    // The segments that sound now, with the share of each that has played, and the link that is next.
    void setPlaying(const std::map<uint32_t, double>& segments, uint32_t link);

    QRect box(uint32_t segment) const;       // where a segment is drawn; empty if it is not
    uint32_t segmentAt(const QPoint& at) const;
    uint32_t linkAt(const QPoint& at) const;  // near its line
    QSize sizeHint() const override { return size_; }
    QSize minimumSizeHint() const override { return size_; }

signals:
    void segmentPicked(uint32_t segment);
    void linkPicked(uint32_t link);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    bool event(QEvent* e) override;  // tool tips

private:
    struct Node { QRect box; QString name, detail, tip; int start = 0; bool ends = false, elsewhere = false; };
    struct Line { QPainterPath path; QString tip; bool conditional = false; QPointF tip1, tip2, tip3; };

    uint32_t theme_ = 0, segment_ = 0, link_ = 0, next_ = 0;
    std::map<uint32_t, Node> nodes_;
    std::map<uint32_t, Line> lines_;
    std::map<uint32_t, double> playing_;
    QSize size_{200, 60};
};

} // namespace audio_editor
