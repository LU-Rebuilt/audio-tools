#include "music_map.h"

#include "music_objects.h"

#include "fmod/fdp/fdp_music_edit.h"

#include <QApplication>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPathStroker>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <set>

namespace audio_editor {

using namespace lu::assets;

namespace {
constexpr int kWide = 168, kHigh = 42, kAcross = 64, kDown = 26, kAround = 24;

QString when(uint32_t flags) {
    QStringList w;
    if (flags & FEV_MUSIC_TRANSITION_AT_SEGMENT_END) w << "at the end";
    if (flags & FEV_MUSIC_TRANSITION_ON_BAR) w << "on a bar";
    if (flags & FEV_MUSIC_TRANSITION_ON_BEAT) w << "on a beat";
    return w.isEmpty() ? QString("never") : w.join(", ");
}
}

MusicMap::MusicMap(QWidget* parent) : QWidget(parent) {
    setObjectName("Music map");
    setFocusPolicy(Qt::ClickFocus);
}

void MusicMap::show(const FdpMusic& m, uint32_t theme) {
    theme_ = theme;
    drag_ = {};
    nodes_.clear();
    lines_.clear();
    const auto cells = fdp_music_layout(m);
    std::map<uint32_t, FdpMusicCell> mine;
    std::set<int> rows;
    int last = 0;
    for (const auto& s : m.segments)
        if (s.sgmd.theme_id == theme) {
            const auto c = cells.find(s.sgmd.segment_id);
            mine[s.sgmd.segment_id] = c == cells.end() ? FdpMusicCell{} : c->second;
            rows.insert(mine[s.sgmd.segment_id].row);
            last = std::max(last, mine[s.sgmd.segment_id].col);
        }
    // Segments of other themes that links lead to come after all others.
    std::vector<uint32_t> elsewhere;
    for (const auto& [from, list] : m.links_from)
        for (const uint32_t l : list)
            if (const auto* link = fdp_link(m, l); link && mine.count(from) && !mine.count(link->lnkd.end_segment_id)) {
                const uint32_t to = link->lnkd.end_segment_id;
                if (std::find(elsewhere.begin(), elsewhere.end(), to) == elsewhere.end()) elsewhere.push_back(to);
            }
    int right = 0, bottom = 0;
    const auto put = [&](uint32_t id, int col, int row) {
        Node n;
        n.box = {kAround + col * (kWide + kAcross), kAround + row * (kHigh + kDown), kWide, kHigh};
        right = std::max(right, n.box.right());
        bottom = std::max(bottom, n.box.bottom());
        n.name = segmentName(m, id);
        if (const auto* s = fdp_segment(m, id)) {
            const auto& h = s->sgmd;
            n.detail = QString("%1/%2, %3 BPM, %4 s").arg(h.time_signature_beats).arg(h.time_signature_beat_value).arg(double(h.beats_per_minute), 0, 'g', 5).arg(double(h.length_seconds), 0, 'f', 2);
            n.tip = n.name + "\n" + n.detail;
            for (const auto& f : s->files) n.tip += "\n" + QString::fromStdString(f);
            if (const auto* t = fdp_theme(m, h.theme_id)) {
                const auto& starts = t->thmd.start_sequence_ids;
                const auto at = std::find(starts.begin(), starts.end(), id);
                if (at != starts.end()) {
                    n.start = int(at - starts.begin()) + 1;
                    n.tip += QString("\nStart segment %1").arg(n.start);
                    if (size_t(n.start) <= t->start_conditions.size() && !t->start_conditions[size_t(n.start) - 1].empty()) n.tip += ", if " + conditionText(m, t->start_conditions[size_t(n.start) - 1]);
                }
                n.ends = std::count(t->thmd.end_sequence_ids.begin(), t->thmd.end_sequence_ids.end(), id) > 0;
                if (n.ends) n.tip += "\nEnd segment";
                n.elsewhere = h.theme_id != theme;
                if (n.elsewhere) {
                    n.detail = "theme " + themeName(m, h.theme_id);
                    n.tip += "\nOf the theme " + themeName(m, h.theme_id);
                }
            }
        }
        nodes_[id] = n;
    };
    for (const auto& [id, c] : mine) put(id, c.col, int(std::distance(rows.begin(), rows.find(c.row))));
    for (size_t i = 0; i < elsewhere.size(); ++i) put(elsewhere[i], last + 1, int(i));

    for (const auto& [from, list] : m.links_from) {
        if (!mine.count(from)) continue;
        for (size_t i = 0; i < list.size(); ++i) {
            const auto* l = fdp_link(m, list[i]);
            if (!l) continue;
            const QRectF a = nodes_[from].box, b = nodes_[l->lnkd.end_segment_id].box;
            Line line;
            line.conditional = !l->condition.empty();
            line.tip = QString("%1 → %2\nPriority %3, %4").arg(nodes_[from].name, nodes_[l->lnkd.end_segment_id].name).arg(i + 1).arg(when(l->lnkd.transition_flags)) +
                       (line.conditional ? "\nIf " + conditionText(m, l->condition) : QString());
            // Several that leave one segment leave it side by side.
            const double share = double(i + 1) / double(list.size() + 1);
            QPointF start, end, c1, c2;
            if (l->lnkd.end_segment_id == from) {
                start = {a.right() - 34, a.top()};
                end = {a.right() - 12, a.top()};
                c1 = start + QPointF(-6, -22);
                c2 = end + QPointF(6, -22);
            } else if (b.left() > a.left()) {
                start = {a.right(), a.top() + a.height() * share};
                end = {b.left(), b.center().y() + (share - 0.5) * 16};
                const double bend = std::max(30.0, (end.x() - start.x()) / 2);
                c1 = start + QPointF(bend, 0);
                c2 = end - QPointF(bend, 0);
            } else {
                // Back, or up and down: below the boxes.
                start = {a.left() + a.width() * (0.3 + 0.4 * share), a.bottom()};
                end = {b.left() + b.width() * (0.3 + 0.4 * (1 - share)), b.top() > a.bottom() ? b.top() : b.bottom()};
                const double down = b.top() > a.bottom() ? (end.y() - start.y()) / 2 : 22;
                c1 = start + QPointF(0, down);
                c2 = end + QPointF(0, b.top() > a.bottom() ? -down : down);
            }
            line.path.moveTo(start);
            line.path.cubicTo(c1, c2, end);
            const QPointF d = end - c2;
            const double n = std::max(1.0, std::hypot(d.x(), d.y()));
            const QPointF u = d / n, v(-u.y(), u.x());
            line.tip1 = end;
            line.tip2 = end - u * 8 + v * 4;
            line.tip3 = end - u * 8 - v * 4;
            lines_[list[i]] = line;
        }
    }
    size_ = {std::max(right + kAround, 200), std::max(bottom + kAround, 60)};
    updateGeometry();
    update();
}

void MusicMap::select(uint32_t segment, uint32_t link) {
    segment_ = segment;
    link_ = link;
    update();
}

void MusicMap::setPlaying(const std::map<uint32_t, double>& segments, uint32_t link) {
    playing_ = segments;
    next_ = link;
    update();
}

QRect MusicMap::box(uint32_t segment) const {
    const auto n = nodes_.find(segment);
    return n == nodes_.end() ? QRect() : n->second.box;
}

uint32_t MusicMap::segmentAt(const QPoint& at) const {
    for (const auto& [id, n] : nodes_)
        if (n.box.contains(at)) return id;
    return 0;
}

uint32_t MusicMap::linkAt(const QPoint& at) const {
    QPainterPathStroker near;
    near.setWidth(9);
    for (const auto& [id, l] : lines_)
        if (near.createStroke(l.path).contains(at)) return id;
    return 0;
}

void MusicMap::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    const QPoint at = e->position().toPoint();
    drag_ = {};
    drag_.from = drag_.at = at;
    drag_.segment = segmentAt(at);
    if (!drag_.segment) drag_.link = linkAt(at);
    if (!drag_.link) return;
    // The end that is nearer.
    const auto& path = lines_[drag_.link].path;
    drag_.start = QLineF(at, path.pointAtPercent(0)).length() < QLineF(at, path.pointAtPercent(1)).length();
}

void MusicMap::mouseMoveEvent(QMouseEvent* e) {
    if (!(e->buttons() & Qt::LeftButton) || (!drag_.segment && !drag_.link)) return;
    drag_.at = e->position().toPoint();
    if (!drag_.moving && (drag_.at - drag_.from).manhattanLength() < QApplication::startDragDistance()) return;
    drag_.moving = true;
    drag_.left |= segmentAt(drag_.at) != drag_.segment;
    setCursor(target() ? Qt::PointingHandCursor : Qt::CrossCursor);
    emit dragged(drag_.at);
    update();
}

uint32_t MusicMap::target() const {
    const uint32_t s = segmentAt(drag_.at);
    // Links leave only segments of this theme here; the others are drawn as what links lead to.
    const bool elsewhere = s && nodes_.at(drag_.segment ? drag_.segment : s).elsewhere;
    if (drag_.segment) return drag_.left && !elsewhere ? s : 0;
    return drag_.start && elsewhere ? 0 : s;
}

void MusicMap::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    const Drag was = drag_;
    const uint32_t to = was.moving ? target() : 0;
    drag_ = {};
    unsetCursor();
    update();
    if (!was.moving) {
        if (was.segment) emit segmentPicked(was.segment);
        else if (was.link) emit linkPicked(was.link);
    } else if (to) {
        if (was.segment) emit linkDrawn(was.segment, to);
        else emit linkMoved(was.link, was.start, to);
    }
}

void MusicMap::keyPressEvent(QKeyEvent* e) {
    if (e->key() != Qt::Key_Escape || !drag_.moving) return QWidget::keyPressEvent(e);
    drag_ = {};
    unsetCursor();
    update();
}

bool MusicMap::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        const auto* h = static_cast<QHelpEvent*>(e);
        const uint32_t s = segmentAt(h->pos()), l = s ? 0 : linkAt(h->pos());
        if (s) QToolTip::showText(h->globalPos(), nodes_[s].tip, this);
        else if (l) QToolTip::showText(h->globalPos(), lines_[l].tip, this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

void MusicMap::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette& c = palette();
    p.fillRect(rect(), c.color(QPalette::Base));
    const QColor text = c.color(QPalette::Text), quiet = c.color(QPalette::Disabled, QPalette::Text), high = c.color(QPalette::Highlight);
    const auto draw = [&](uint32_t id, const Line& l) {
        const bool own = id == link_, next = id == next_;
        QColor color = own ? high : next ? QColor(0x2e, 0x9e, 0x5b) : quiet;
        QPen pen(color, own || next ? 2.4 : 1.3, l.conditional ? Qt::DashLine : Qt::SolidLine);
        p.strokePath(l.path, pen);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        const QPointF tip[] = {l.tip1, l.tip2, l.tip3};
        p.drawPolygon(tip, 3);
    };
    for (const auto& [id, l] : lines_)
        if (id != link_ && id != next_) draw(id, l);
    for (const uint32_t id : {next_, link_})
        if (const auto l = lines_.find(id); l != lines_.end()) draw(id, l->second);
    QFont small = font();
    if (small.pointSizeF() > 0) small.setPointSizeF(small.pointSizeF() * 0.85);
    for (const auto& [id, n] : nodes_) {
        QRectF box = QRectF(n.box).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath shape;
        shape.addRoundedRect(box, 5, 5);
        p.fillPath(shape, c.color(n.elsewhere ? QPalette::Base : QPalette::AlternateBase));
        if (const auto now = playing_.find(id); now != playing_.end()) {
            p.save();
            p.setClipPath(shape);
            p.fillRect(QRectF(box.left(), box.top(), box.width() * std::clamp(now->second, 0.02, 1.0), box.height()), QColor(0x2e, 0x9e, 0x5b, 90));
            p.restore();
        }
        p.strokePath(shape, QPen(id == segment_ ? high : quiet, id == segment_ ? 2.4 : 1, n.elsewhere ? Qt::DotLine : Qt::SolidLine));
        if (n.start) {
            const double y = box.center().y();
            const QPointF arrow[] = {{box.left() - 12, y - 7}, {box.left() - 1, y}, {box.left() - 12, y + 7}};
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x2e, 0x9e, 0x5b));
            p.drawPolygon(arrow, 3);
        }
        if (n.ends) p.fillRect(QRectF(box.right() - 5, box.top() + 6, 3, box.height() - 12), QColor(0xc0, 0x4a, 0x3a));
        const QRectF inside = box.adjusted(8, 4, -10, -4);
        p.setPen(n.elsewhere ? quiet : text);
        p.setFont(font());
        p.drawText(inside, Qt::AlignTop | Qt::AlignLeft, p.fontMetrics().elidedText(n.name, Qt::ElideMiddle, int(inside.width())));
        p.setPen(quiet);
        p.setFont(small);
        p.drawText(inside, Qt::AlignBottom | Qt::AlignLeft, p.fontMetrics().elidedText(n.detail, Qt::ElideRight, int(inside.width())));
    }
    if (!drag_.moving) return;
    const uint32_t to = target();
    p.setBrush(Qt::NoBrush);
    if (to) {
        p.setPen(QPen(high, 2.4));
        p.drawRoundedRect(QRectF(nodes_[to].box).adjusted(-3, -3, 3, 3), 7, 7);
    }
    // From the segment, or from the end of the link that stays.
    const QPointF fixed = drag_.segment ? QRectF(nodes_[drag_.segment].box).center() : lines_[drag_.link].path.pointAtPercent(drag_.start ? 1 : 0);
    p.setPen(QPen(high, 2, Qt::DotLine));
    p.drawLine(fixed, drag_.at);
}

} // namespace audio_editor
