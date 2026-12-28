#include "timeline_bar.h"

#include "theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>

#include <algorithm>
#include <cmath>

namespace ff {
namespace {
constexpr double kMargin = 12;

enum class Symbol { Start, Play, Pause };

/// Los iconos del sistema son negros y no se ven sobre el fondo oscuro.
QIcon icon(Symbol symbol) {
    QPixmap image(64, 64);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(theme::text);
    if (symbol == Symbol::Play) p.drawPolygon(QPolygonF({{16, 8}, {56, 32}, {16, 56}}));
    if (symbol == Symbol::Pause) {
        p.drawRect(14, 10, 12, 44);
        p.drawRect(38, 10, 12, 44);
    }
    if (symbol == Symbol::Start) {
        p.drawRect(10, 10, 8, 44);
        p.drawPolygon(QPolygonF({{54, 10}, {22, 32}, {54, 54}}));
    }
    return image;
}
}

TimelineRuler::TimelineRuler(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(160);
    setCursor(Qt::PointingHandCursor);
    setToolTip(tr("Arrastra para recorrer la animación"));
}

double TimelineRuler::xOf(int f) const {
    return kMargin + (width() - 2 * kMargin) * (f - 1) / std::max(last - 1, 1);
}

void TimelineRuler::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double base = height() - 9.0;
    p.setPen(Qt::NoPen);
    p.setBrush(theme::raised);
    p.drawRoundedRect(QRectF(kMargin, base - 2, width() - 2 * kMargin, 4), 2, 2);
    if (simulated > 1) {  // lo que ya está calculado se ve al instante
        p.setBrush(QColor(0x3f, 0x8f, 0x6c));
        p.drawRoundedRect(QRectF(kMargin, base - 2, xOf(std::min(simulated, last)) - kMargin, 4), 2, 2);
    }
    // Números separados lo bastante para que no se pisen.
    int step = 1;
    for (const int candidate : {1, 5, 10, 20, 50, 100, 200, 500, 1000, 5000, 10000}) {
        step = candidate;
        if ((width() - 2 * kMargin) * step / std::max(last, 1) > 42) break;
    }
    QFont small = font();
    small.setPixelSize(10);
    p.setFont(small);
    for (int f = 1; f <= last; f = f == 1 && step > 1 ? step : f + step) {
        const double x = xOf(f);
        p.setPen(theme::border);
        p.drawLine(QPointF(x, base - 7), QPointF(x, base - 3));
        p.setPen(theme::muted);
        p.drawText(QRectF(x - 24, 2, 48, 13), Qt::AlignCenter, QString::number(f));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(theme::warning);
    for (const int k : keys) {
        const double x = xOf(k);
        if (k <= last) p.drawPolygon(QPolygonF({{x, base - 5}, {x + 5, base}, {x, base + 5}, {x - 5, base}}));
    }
    const double x = xOf(frame);
    p.setPen(QPen(theme::accent, 2));
    p.drawLine(QPointF(x, 15), QPointF(x, height() - 2));
    p.setPen(Qt::NoPen);
    p.setBrush(theme::accent);
    p.drawPolygon(QPolygonF({{x - 6, 14}, {x + 6, 14}, {x, 21}}));
}

void TimelineRuler::mousePressEvent(QMouseEvent* event) { mouseMoveEvent(event); }

void TimelineRuler::mouseMoveEvent(QMouseEvent* event) {
    if (!(event->buttons() & Qt::LeftButton)) return;
    const double t = (event->position().x() - kMargin) / std::max(width() - 2 * kMargin, 1.0);
    Q_EMIT scrubbed(std::clamp(int(std::lround(1 + t * (last - 1))), 1, last));
}

TimelineBar::TimelineBar(QWidget* parent) : QWidget(parent) {
    const auto button = [&](const char* name, Symbol symbol, const QString& tip) {
        auto* b = new QToolButton;
        b->setObjectName(name);
        b->setIcon(icon(symbol));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    const auto number = [&](const char* name, int from, int to, const QString& tip) {
        auto* box = new QSpinBox;
        box->setObjectName(name);
        box->setRange(from, to);
        box->setButtonSymbols(QAbstractSpinBox::NoButtons);
        box->setKeyboardTracking(false);
        box->setFixedWidth(62);
        box->setToolTip(tip);
        return box;
    };
    auto* start = button("timeline.start", Symbol::Start, tr("Ir al principio"));
    play_ = button("timeline.play", Symbol::Play, tr("Reproducir o parar (Espacio)"));
    ruler_ = new TimelineRuler;
    current_ = number("timeline.frame", 1, 100000, tr("Fotograma actual"));
    last_ = number("timeline.last", 1, 100000, tr("Último fotograma"));
    fps_ = number("timeline.fps", 1, 240, tr("Fotogramas por segundo"));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 4, 10, 4);
    layout->setSpacing(6);
    layout->addWidget(start);
    layout->addWidget(play_);
    layout->addWidget(current_);
    layout->addWidget(ruler_, 1);
    layout->addWidget(last_);
    layout->addWidget(fps_);
    auto* unit = new QLabel(tr("fps"));
    unit->setStyleSheet("color: #9a9faa;");
    layout->addWidget(unit);

    connect(start, &QToolButton::clicked, this, [this] { setFrame(1); });
    connect(play_, &QToolButton::clicked, this, [this] { setPlaying(!playing_); });
    connect(ruler_, &TimelineRuler::scrubbed, this, [this](int f) {
        setPlaying(false);
        setFrame(f);
    });
    connect(current_, &QSpinBox::valueChanged, this, &TimelineBar::setFrame);
    const auto edited = [this] { Q_EMIT timelineEdited({last_->value(), fps_->value()}); };
    connect(last_, &QSpinBox::valueChanged, this, edited);
    connect(fps_, &QSpinBox::valueChanged, this, edited);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, [this] {
        if (!waiting()) setFrame(frame() >= ruler_->last ? 1 : frame() + 1);
    });
}

void TimelineBar::setFrame(int frame) {
    frame = std::clamp(frame, 1, ruler_->last);
    const QSignalBlocker block(current_);
    current_->setValue(frame);
    if (frame == ruler_->frame) return;
    ruler_->frame = frame;
    ruler_->update();
    Q_EMIT frameChanged(frame);
}

void TimelineBar::setPlaying(bool on) {
    if (on == playing_) return;
    playing_ = on;
    play_->setIcon(icon(on ? Symbol::Pause : Symbol::Play));
    if (on) timer_.start(1000 / fps_->value());
    else timer_.stop();
}

void TimelineBar::setTimeline(const Timeline& timeline) {
    const QSignalBlocker a(last_), b(fps_);
    last_->setValue(timeline.last);
    fps_->setValue(timeline.fps);
    timer_.setInterval(1000 / timeline.fps);
    ruler_->last = timeline.last;
    ruler_->update();
    setFrame(frame());
}

void TimelineBar::setSimulated(int frame) {
    ruler_->simulated = frame;
    ruler_->update();
}

void TimelineBar::setKeys(std::set<int> frames) {
    ruler_->keys = std::move(frames);
    ruler_->update();
}

}  // namespace ff
