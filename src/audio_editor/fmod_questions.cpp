#include "fmod_questions.h"

#include "event_plan.h"
#include "music_objects.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <bit>
#include <cmath>

namespace audio_editor {

using namespace lu::assets;

namespace {

QLabel* line(const QString& text) {
    auto* l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    return l;
}

// A dialog's column, and its buttons at the end.
struct Window {
    QDialog dialog;
    QVBoxLayout* column;
    QDialogButtonBox* buttons;
    QPushButton* yes;
    Window(QWidget* parent, const QString& title, const QString& button) : dialog(parent), column(new QVBoxLayout(&dialog)) {
        dialog.setWindowTitle(title);
        dialog.setObjectName(title);
        buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        yes = buttons->addButton(button, QDialogButtonBox::AcceptRole);
        yes->setDefault(true);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    }
    bool ask() {
        column->addWidget(buttons);
        return dialog.exec() == QDialog::Accepted;
    }
};

const QList<QPair<QString, FevCurveShape>>& shapes() {
    static const QList<QPair<QString, FevCurveShape>> all = {{"flat ended", FevCurveShape::FLAT_ENDED}, {"linear", FevCurveShape::LINEAR},
                                                             {"logarithmic", FevCurveShape::LOG}, {"flat middle", FevCurveShape::FLAT_MIDDLE}};
    return all;
}

QString megabytes(uint64_t bytes) { return QString::number(double(bytes) / 1e6, 'f', bytes < 10000000 ? 2 : 0) + " MB"; }

} // namespace

std::optional<QString> askName(QWidget* parent, const QString& title, const QString& label, const QString& now, const QString& note) {
    Window w(parent, title, "OK");
    auto* edit = new QLineEdit(now);
    auto* form = new QFormLayout;
    form->addRow(label, edit);
    w.column->addLayout(form);
    if (!note.isEmpty()) w.column->addWidget(line(note));
    edit->selectAll();
    w.dialog.resize(440, 0);
    if (!w.ask()) return {};
    return edit->text().trimmed();
}

int askChoice(QWidget* parent, const QString& title, const QString& label, const QStringList& list, int now) {
    Window w(parent, title, "OK");
    auto* search = new QLineEdit;
    search->setPlaceholderText("Search");
    search->setClearButtonEnabled(true);
    auto* items = new QListWidget;
    items->addItems(list);
    items->setCurrentRow(now >= 0 ? now : 0);
    items->setUniformItemSizes(true);
    w.column->addWidget(line(label));
    if (list.size() > 10) w.column->addWidget(search);
    w.column->addWidget(items, 1);
    auto usable = [&] { w.yes->setEnabled(items->currentItem() && !items->currentItem()->isHidden()); };
    QObject::connect(search, &QLineEdit::textChanged, items, [&](const QString& text) {
        QListWidgetItem* first = nullptr;
        for (int i = 0; i < items->count(); ++i) {
            const bool hit = items->item(i)->text().contains(text.trimmed(), Qt::CaseInsensitive);
            items->item(i)->setHidden(!hit);
            if (hit && !first) first = items->item(i);
        }
        if (first && (!items->currentItem() || items->currentItem()->isHidden())) items->setCurrentItem(first);
        usable();
    });
    QObject::connect(items, &QListWidget::currentRowChanged, items, usable);
    QObject::connect(items, &QListWidget::itemActivated, &w.dialog, &QDialog::accept);
    usable();
    w.dialog.resize(520, list.size() > 10 ? 480 : 300);
    return w.ask() ? items->currentRow() : -1;
}

std::optional<std::vector<FdpMusicCondition>> askCondition(QWidget* parent, const QString& title, const FdpMusic& music, const std::vector<FdpMusicCondition>& now) {
    Window w(parent, title, "OK");
    const FdpMusicCondition was = now.empty() ? FdpMusicCondition{} : now[0];
    enum { None, Parameter, Target, Cue, Conclusion };
    auto box = [&](const char* name) {
        auto* b = new QComboBox;
        b->setObjectName(name);
        return b;
    };
    auto number = [&](const char* name, float v) {
        auto* b = new QDoubleSpinBox;
        b->setObjectName(name);
        b->setRange(-1000000, 1000000);
        b->setDecimals(4);
        b->setValue(double(v));
        return b;
    };
    auto* kind = box("Kind");
    kind->addItem("none", None);
    if (!music.parameters.empty()) kind->addItem("a parameter has a value", Parameter);
    if (!music.themes.empty()) kind->addItem("a theme is the target", Target);
    if (!music.cues.empty()) kind->addItem("a cue is active", Cue);
    kind->addItem("no theme is the target", Conclusion);
    const int first = now.empty() ? None : was.is_parameter ? Parameter
                    : was.cms.condition_type == FevConditionType_Cms::ON_THEME ? Target : was.cms.condition_type == FevConditionType_Cms::ON_CUE ? Cue : Conclusion;
    kind->setCurrentIndex(std::max(0, kind->findData(first)));

    auto *parameter = box("Parameter"), *test = box("Test"), *theme = box("Theme"), *cue = box("Cue");
    for (const auto& [id, name] : music.parameters) parameter->addItem(QString::fromStdString(name), id);
    test->addItems({"equal to", "greater than", "greater than or equal to", "less than", "less than or equal to", "between", "from … to …"});
    for (const auto& t : music.themes) theme->addItem(themeName(music, t.thmd.theme_id), t.thmd.theme_id);
    for (const auto& [id, name] : music.cues) cue->addItem(QString::fromStdString(name), id);
    auto* a = number("Value", std::bit_cast<float>(was.cprm.value_1));
    auto* b = number("Second value", std::bit_cast<float>(was.cprm.value_2));
    auto* negated = new QCheckBox("Not: holds when this is false");
    negated->setObjectName("Not");
    if (!now.empty() && was.is_parameter) {
        parameter->setCurrentIndex(std::max(0, parameter->findData(was.cprm.param_id)));
        test->setCurrentIndex(int(was.cprm.condition_type));
        negated->setChecked(was.cprm.negated);
    }
    if (first == Target) theme->setCurrentIndex(std::max(0, theme->findData(was.cms.theme_id)));
    if (first == Cue) cue->setCurrentIndex(std::max(0, cue->findData(was.cms.cue_id)));
    auto* form = new QFormLayout;
    form->addRow("Only if", kind);
    form->addRow("Parameter", parameter);
    form->addRow("Is", test);
    form->addRow("Value", a);
    form->addRow("Second value", b);
    form->addRow({}, negated);
    form->addRow("Theme", theme);
    form->addRow("Cue", cue);
    w.column->addLayout(form);
    auto fill = [&] {
        const int k = kind->currentData().toInt();
        for (QWidget* x : std::initializer_list<QWidget*>{parameter, test, a, negated}) form->setRowVisible(x, k == Parameter);
        form->setRowVisible(b, k == Parameter && test->currentIndex() >= 5);
        form->setRowVisible(theme, k == Target);
        form->setRowVisible(cue, k == Cue);
    };
    QObject::connect(kind, &QComboBox::currentIndexChanged, &w.dialog, fill);
    QObject::connect(test, &QComboBox::currentIndexChanged, &w.dialog, fill);
    fill();
    w.dialog.resize(460, 0);
    if (!w.ask()) return {};
    FdpMusicCondition c;
    switch (kind->currentData().toInt()) {
    case None: return std::vector<FdpMusicCondition>{};
    case Parameter:
        c.is_parameter = true;
        c.cprm.param_id = parameter->currentData().toUInt();
        c.cprm.condition_type = FevConditionType_Cprm(test->currentIndex());
        c.cprm.negated = negated->isChecked();
        c.cprm.value_1 = std::bit_cast<uint32_t>(float(a->value()));
        c.cprm.value_2 = test->currentIndex() >= 5 ? std::bit_cast<uint32_t>(float(b->value())) : 0;
        break;
    case Target: c.cms = {FevConditionType_Cms::ON_THEME, theme->currentData().toUInt(), 0}; break;
    case Cue: c.cms = {FevConditionType_Cms::ON_CUE, 0, cue->currentData().toUInt()}; break;
    default: c.cms = {FevConditionType_Cms::NO_THEME, 0, 0};
    }
    return std::vector<FdpMusicCondition>{c};
}

std::optional<uint32_t> askSteps(QWidget* parent, const QString& title, int beats, uint32_t now) {
    Window w(parent, title, "OK");
    w.column->addWidget(line("Links that are set to \"On beat\" can leave the segment at the marked places of each bar. Every beat has one place on it and one half a beat later."));
    auto* grid = new QGridLayout;
    QList<QCheckBox*> steps;
    for (int i = 0; i < std::min(beats * 2, 32); ++i) {
        auto* b = new QCheckBox(QString::number(i / 2 + 1) + (i % 2 ? QString(QChar(0xBD)) : QString()));
        b->setChecked(now >> i & 1);
        grid->addWidget(b, i / 8, i % 8);
        steps << b;
    }
    w.column->addLayout(grid);
    if (!w.ask()) return {};
    // Places after the end of the bar stay as they are.
    uint32_t out = now;
    for (qsizetype i = 0; i < steps.size(); ++i) out = steps[i]->isChecked() ? out | 1u << i : out & ~(1u << i);
    return out;
}

bool askWarning(QWidget* parent, const QString& title, const QString& text, const QStringList& list, const QString& button) {
    Window w(parent, title, button);
    w.column->addWidget(line(text));
    if (!list.isEmpty()) {
        auto* items = new QListWidget;
        items->addItems(list);
        items->setSelectionMode(QAbstractItemView::NoSelection);
        w.column->addWidget(items, 1);
    }
    w.yes->setDefault(false);
    w.buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    w.buttons->button(QDialogButtonBox::Cancel)->setFocus();
    w.dialog.resize(480, list.isEmpty() ? 0 : 320);
    return w.ask();
}

std::optional<std::vector<FevUserProperty>> askUserProperties(QWidget* parent, const QString& title, const std::vector<FevUserProperty>& now) {
    Window w(parent, title, "OK");
    auto* table = new QTableWidget(0, 3);
    table->setHorizontalHeaderLabels({"Name", "Type", "Value"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    auto add = [&](const QString& name, FevUserPropertyType type, const QString& value) {
        const int row = table->rowCount();
        table->insertRow(row);
        table->setItem(row, 0, new QTableWidgetItem(name));
        auto* box = new QComboBox;
        box->addItems({"integer", "float", "string"});
        box->setCurrentIndex(int(type));
        table->setCellWidget(row, 1, box);
        table->setItem(row, 2, new QTableWidgetItem(value));
        table->setCurrentCell(row, 0);
    };
    for (const auto& p : now) {
        const QString name = QString::fromStdString(p.name);
        if (const auto* i = std::get_if<uint32_t>(&p.value)) add(name, p.type, QString::number(int32_t(*i)));
        else if (const auto* f = std::get_if<float>(&p.value)) add(name, p.type, QString::number(double(*f), 'g', 9));
        else add(name, p.type, QString::fromStdString(std::get<std::string>(p.value)));
    }
    w.column->addWidget(table, 1);
    auto* more = new QPushButton("Add");
    auto* less = new QPushButton("Remove");
    more->setAutoDefault(false);
    less->setAutoDefault(false);
    auto* row = new QHBoxLayout;
    row->addWidget(more);
    row->addWidget(less);
    row->addStretch(1);
    w.column->addLayout(row);
    auto* wrong = line({});
    w.column->addWidget(wrong);
    QObject::connect(more, &QPushButton::clicked, table, [&] { add("property", FevUserPropertyType::INTEGER, "0"); });
    QObject::connect(less, &QPushButton::clicked, table, [&] { if (table->currentRow() >= 0) table->removeRow(table->currentRow()); });
    std::vector<FevUserProperty> out;
    w.buttons->disconnect(&w.dialog);
    QObject::connect(w.buttons, &QDialogButtonBox::rejected, &w.dialog, &QDialog::reject);
    QObject::connect(w.buttons, &QDialogButtonBox::accepted, &w.dialog, [&] {
        out.clear();
        for (int i = 0; i < table->rowCount(); ++i) {
            FevUserProperty p;
            const QString value = table->item(i, 2) ? table->item(i, 2)->text() : QString();
            p.name = table->item(i, 0)->text().trimmed().toStdString();
            p.type = FevUserPropertyType(static_cast<QComboBox*>(table->cellWidget(i, 1))->currentIndex());
            bool ok = true;
            if (p.type == FevUserPropertyType::INTEGER) p.value = uint32_t(value.toInt(&ok));
            else if (p.type == FevUserPropertyType::FLOAT) p.value = value.toFloat(&ok);
            else p.value = value.toStdString();
            QString why = wrongName(QString::fromStdString(p.name));
            if (!ok) why = "\"" + value + "\" is not a number of this type.";
            if (!why.isEmpty()) {
                wrong->setText(why);
                table->setCurrentCell(i, ok ? 0 : 2);
                return;
            }
            out.push_back(std::move(p));
        }
        w.dialog.accept();
    });
    w.dialog.resize(520, 340);
    if (!w.ask()) return {};
    return out;
}

// ── curves ──────────────────────────────────────────────────────────────────

CurveEditor::CurveEditor(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(300, 160);
    setObjectName("Curve");
}

void CurveEditor::setPoints(const Points& points) {
    points_ = points;
    select(std::min<int>(selected_, int(points.size()) - 1));
}

void CurveEditor::select(int point) {
    selected_ = point;
    emit selectedPoint(point);
    update();
}

void CurveEditor::add(double position, double value) {
    const auto after = std::find_if(points_.begin(), points_.end(), [&](const auto& p) { return p.position > position; });
    // It goes on in the shape of the piece it divides.
    const auto shape = points_.empty() ? FevCurveShape::FLAT_ENDED : after == points_.end() ? points_.back().curve_shape : after->curve_shape;
    const auto at = points_.insert(after, {float(std::clamp(position, 0.0, 1.0)), float(std::clamp(value, 0.0, 1.0)), shape});
    select(int(at - points_.begin()));
    emit edited();
}

void CurveEditor::remove(int point) {
    if (point <= 0 || point >= int(points_.size())) return;  // the first one stays
    points_.erase(points_.begin() + point);
    select(point - 1);
    emit edited();
}

void CurveEditor::move(int point, double position, double value) {
    auto& p = points_.at(size_t(point));
    const double from = point ? points_[size_t(point) - 1].position : 0, to = !point ? 0 : size_t(point) + 1 < points_.size() ? points_[size_t(point) + 1].position : 1;
    p.position = float(std::clamp(position, from, to));
    p.value = float(std::clamp(value, 0.0, 1.0));
    update();
    emit edited();
}

QRectF CurveEditor::area() const { return QRectF(rect()).adjusted(14 + std::max({20, fontMetrics().horizontalAdvance(lowest_), fontMetrics().horizontalAdvance(highest_)}), 10, -12, -20); }
QPointF CurveEditor::at(const FevEffectEnvelopePoint& p) const {
    const QRectF a = area();
    return {a.left() + p.position * a.width(), a.bottom() - p.value * a.height()};
}

int CurveEditor::pointAt(const QPointF& mouse) const {
    int best = -1;
    double least = 10;
    for (size_t i = 0; i < points_.size(); ++i)
        if (const double d = QLineF(at(points_[i]), mouse).length(); d < least) {
            least = d;
            best = int(i);
        }
    return best;
}

void CurveEditor::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF a = area();
    p.fillRect(a, palette().base());
    QColor grid = palette().color(QPalette::Text);
    grid.setAlphaF(0.15f);
    p.setPen(grid);
    for (int i = 0; i <= 4; ++i) {
        const double x = a.left() + a.width() * i / 4, y = a.top() + a.height() * i / 4;
        p.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
        p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
    }
    p.setPen(palette().color(QPalette::Text));
    p.drawText(QRectF(0, a.top() - 8, a.left() - 5, 16), Qt::AlignRight | Qt::AlignVCenter, highest_);
    p.drawText(QRectF(0, a.bottom() - 8, a.left() - 5, 16), Qt::AlignRight | Qt::AlignVCenter, lowest_);
    p.drawText(QRectF(a.left() - 10, a.bottom() + 2, 20, 16), Qt::AlignCenter, "0");
    p.drawText(QRectF(a.right() - 10, a.bottom() + 2, 20, 16), Qt::AlignCenter, "1");
    if (points_.empty()) return;
    const EventCurve curve{0, points_};
    QPainterPath path;
    for (int x = 0; x <= int(a.width()); ++x) {
        const double v = curve.at(x / a.width());
        const QPointF q(a.left() + x, a.bottom() - v * a.height());
        x ? path.lineTo(q) : path.moveTo(q);
    }
    p.setPen(QPen(palette().color(QPalette::Highlight), 2));
    p.drawPath(path);
    for (size_t i = 0; i < points_.size(); ++i) {
        p.setPen(palette().color(QPalette::Text));
        p.setBrush(int(i) == selected_ ? palette().highlight() : palette().base());
        p.drawEllipse(at(points_[i]), 5, 5);
    }
}

void CurveEditor::mousePressEvent(QMouseEvent* e) {
    const int hit = pointAt(e->position());
    if (hit < 0) return;
    select(hit);
    if (e->button() == Qt::RightButton) remove(hit);
    else dragging_ = true;
}

void CurveEditor::mouseMoveEvent(QMouseEvent* e) {
    if (!dragging_ || selected_ < 0) return;
    const QRectF a = area();
    move(selected_, (e->position().x() - a.left()) / a.width(), (a.bottom() - e->position().y()) / a.height());
}

void CurveEditor::mouseDoubleClickEvent(QMouseEvent* e) {
    if (pointAt(e->position()) >= 0) return;
    const QRectF a = area();
    add((e->position().x() - a.left()) / a.width(), (a.bottom() - e->position().y()) / a.height());
}

void CurveEditor::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) remove(selected_);
    else QWidget::keyPressEvent(e);
}

std::optional<std::vector<FevEffectEnvelopePoint>> askCurve(QWidget* parent, const CurveQuestion& q) {
    Window w(parent, q.title, "OK");
    auto* curve = new CurveEditor;
    curve->setPoints(q.points);
    curve->setEnds(QString::number(q.lowest()), QString::number(q.highest()));
    const double range = q.highest() - q.lowest();
    auto* table = new QTableWidget(0, 3);
    table->setObjectName("Points");
    table->setHorizontalHeaderLabels({"Position", q.value, "Shape from the one before"});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    auto fill = [&] {
        const QSignalBlocker quiet(table);
        const auto& points = curve->points();
        if (table->rowCount() != int(points.size())) {
            table->setRowCount(int(points.size()));
            for (int row = 0; row < int(points.size()); ++row) {
                for (int c = 0; c < 2; ++c) {
                    auto* box = new QDoubleSpinBox;
                    box->setRange(c ? q.lowest() : 0, c ? q.highest() : 1);
                    box->setDecimals(c && range >= 100 ? 2 : 4);
                    box->setSingleStep(c && range > 1 ? range / 100 : 0.01);
                    box->setKeyboardTracking(false);
                    // The first point only moves up and down.
                    if (!row && !c) box->setEnabled(false);
                    QObject::connect(box, &QDoubleSpinBox::valueChanged, table, [=, &q] {
                        const auto& p = curve->points().at(size_t(row));
                        const double v = box->value();
                        curve->move(row, c ? double(p.position) : v, c ? q.stored(v) : double(p.value));
                    });
                    table->setCellWidget(row, c, box);
                }
                auto* shape = new QComboBox;
                for (const auto& s : shapes()) shape->addItem(s.first);
                shape->setEnabled(row > 0);  // nothing comes before the first
                QObject::connect(shape, &QComboBox::activated, table, [=](int i) {
                    auto points = curve->points();
                    points.at(size_t(row)).curve_shape = shapes()[i].second;
                    curve->setPoints(points);
                });
                table->setCellWidget(row, 2, shape);
            }
        }
        for (int row = 0; row < int(points.size()); ++row) {
            for (int c = 0; c < 2; ++c) {
                auto* box = static_cast<QDoubleSpinBox*>(table->cellWidget(row, c));
                const QSignalBlocker still(box);
                box->setValue(c ? q.shown(double(points[size_t(row)].value)) : double(points[size_t(row)].position));
            }
            auto* shape = static_cast<QComboBox*>(table->cellWidget(row, 2));
            for (int i = 0; i < shapes().size(); ++i)
                if (shapes()[i].second == points[size_t(row)].curve_shape) shape->setCurrentIndex(i);
        }
        table->selectRow(curve->selected());
    };
    fill();
    QObject::connect(curve, &CurveEditor::edited, table, fill);
    QObject::connect(curve, &CurveEditor::selectedPoint, table, [&](int i) { const QSignalBlocker quiet(table); if (i < table->rowCount()) table->selectRow(i); });
    QObject::connect(table, &QTableWidget::currentCellChanged, curve, [=](int row) { if (row >= 0 && row != curve->selected()) curve->select(row); });
    auto* add = new QPushButton("Add point");
    auto* remove = new QPushButton("Remove point");
    add->setAutoDefault(false);
    remove->setAutoDefault(false);
    QObject::connect(add, &QPushButton::clicked, curve, [=] {
        // Halfway to the next one, on the curve.
        const auto& p = curve->points();
        const size_t i = size_t(std::max(0, curve->selected()));
        const double x = (p[i].position + (i + 1 < p.size() ? p[i + 1].position : 1)) / 2;
        curve->add(x, EventCurve{0, p}.at(x));
    });
    QObject::connect(remove, &QPushButton::clicked, curve, [=] { curve->remove(curve->selected()); });
    auto* row = new QHBoxLayout;
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch(1);
    if (!q.parameter.isEmpty()) w.column->addWidget(line(q.parameter));
    w.column->addWidget(curve, 1);
    w.column->addWidget(line("Double-click adds a point, right-click or Delete removes it. The first point only moves up and down."));
    w.column->addWidget(table, 1);
    w.column->addLayout(row);
    w.dialog.resize(600, 560);
    if (!w.ask()) return {};
    // What was not touched keeps its exact number.
    return curve->points();
}

// ── sounds ──────────────────────────────────────────────────────────────────

Encode askEncoding(QWidget* parent, const QString& file, const QString& bank, MpegSettings& s) {
    Window w(parent, "Encode sound", "Encode as MPEG");
    w.column->addWidget(line(QString("The sounds of the bank %1 are MPEG audio. %2 can be encoded like them with ffmpeg, so that the bank stays small.").arg(bank, file)));
    auto* bitrate = new QComboBox;
    auto* rate = new QComboBox;
    auto* channels = new QComboBox;
    bitrate->setObjectName("Bitrate");
    rate->setObjectName("Frequency");
    channels->setObjectName("Channels");
    for (const int r : mpegRates()) rate->addItem(QString("%1 Hz").arg(r), r);
    rate->setCurrentIndex(std::max(0, rate->findData(s.rate)));
    channels->addItem("mono", 1);
    channels->addItem("stereo", 2);
    channels->setCurrentIndex(s.channels - 1);
    auto fill = [&] {
        const int now = bitrate->count() ? bitrate->currentData().toInt() : s.kbps;
        bitrate->clear();
        int nearest = 0;
        for (const int b : mpegBitrates(rate->currentData().toInt(), channels->currentData().toInt())) {
            bitrate->addItem(QString("%1 kbit/s").arg(b), b);
            if (std::abs(b - now) < std::abs(bitrate->itemData(nearest).toInt() - now)) nearest = bitrate->count() - 1;
        }
        bitrate->setCurrentIndex(nearest);
    };
    fill();
    QObject::connect(rate, &QComboBox::currentIndexChanged, bitrate, fill);
    QObject::connect(channels, &QComboBox::currentIndexChanged, bitrate, fill);
    auto* form = new QFormLayout;
    form->addRow("Bitrate", bitrate);
    form->addRow("Frequency", rate);
    form->addRow("Channels", channels);
    w.column->addLayout(form);
    w.column->addWidget(line("These are what most sounds of the bank have. The other way is to store the whole bank as 16-bit PCM."));
    bool pcm = false;
    auto* other = w.buttons->addButton("16-bit PCM…", QDialogButtonBox::ActionRole);
    QObject::connect(other, &QPushButton::clicked, &w.dialog, [&] { pcm = true; w.dialog.accept(); });
    w.dialog.resize(460, 0);
    if (!w.ask()) return Encode::Cancel;
    s = {bitrate->currentData().toInt(), rate->currentData().toInt(), channels->currentData().toInt()};
    return pcm ? Encode::Pcm : Encode::Mpeg;
}

bool askBank(QWidget* parent, BankQuestion& b) {
    Window w(parent, "New bank", "Choose its first sound…");
    auto* name = new QLineEdit(b.name);
    auto* mode = new QComboBox;
    const QList<QPair<QString, FevBankLoadMode>> modes = {{"Decompress into memory", FevBankLoadMode::DECOMPRESS_INTO_MEMORY},
                                                          {"Load into memory", FevBankLoadMode::LOAD_INTO_MEMORY},
                                                          {"Stream from disk", FevBankLoadMode::STREAM_FROM_DISK}};
    for (const auto& m : modes) mode->addItem(m.first);
    auto* form = new QFormLayout;
    form->addRow("Name", name);
    form->addRow("Bank type", mode);
    w.column->addLayout(form);
    w.dialog.resize(440, 0);
    if (!w.ask()) return false;
    b = {name->text().trimmed(), modes[mode->currentIndex()].second};
    return true;
}

bool askAddition(QWidget* parent, const SoundAddition& a, QString& definition) {
    Window w(parent, "Add sound", a.wholeBank ? "Store the whole bank as PCM" : "Add");
    w.column->addWidget(line(QString("%1 is added to the bank %2 as %3: %4.")
                                 .arg(a.file, QString::fromStdString(a.bank), a.name, describeSample(fsb_new_sample(a.source, a.sound)))));
    for (const QString& n : a.notes) w.column->addWidget(line(n));
    if (a.wholeBank)
        w.column->addWidget(line(QString("The game's FMOD cannot play PCM and MPEG in one bank. So all sounds of the bank have to be stored as 16-bit PCM: they "
                                         "sound the same, but the bank grows from %1 to %2.").arg(megabytes(a.bankBefore), megabytes(a.bankAfter))));
    auto* edit = new QLineEdit(definition);
    edit->setPlaceholderText("none");
    auto* form = new QFormLayout;
    form->addRow("New sound definition", edit);
    w.column->addLayout(form);
    if (a.wholeBank) {
        w.yes->setDefault(false);
        w.buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    }
    w.dialog.resize(560, 0);
    if (!w.ask()) return false;
    definition = edit->text().trimmed();
    return true;
}

} // namespace audio_editor
