#pragma once

#include "ff/graph.h"

#include <QTimer>
#include <QWidget>

#include <set>

class QSpinBox;
class QToolButton;

namespace ff {

/// Regla con los fotogramas: marca el actual, los ya simulados y las claves.
class TimelineRuler : public QWidget {
    Q_OBJECT
public:
    explicit TimelineRuler(QWidget* parent = nullptr);
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    QSize sizeHint() const override { return {400, 34}; }
    double xOf(int frame) const;

    int frame = 1, last = 120, simulated = 0;
    std::set<int> keys;

Q_SIGNALS:
    void scrubbed(int frame);
};

/// Barra inferior para reproducir y recorrer la animación.
class TimelineBar : public QWidget {
    Q_OBJECT
public:
    explicit TimelineBar(QWidget* parent = nullptr);

    int frame() const { return ruler_->frame; }
    void setFrame(int frame);
    bool playing() const { return playing_; }
    void setPlaying(bool on);
    void setTimeline(const Timeline& timeline);
    /// Último fotograma simulado, o 0 si no hay ninguna simulación.
    void setSimulated(int frame);
    void setKeys(std::set<int> frames);
    /// La reproducción espera mientras esto sea cierto, en vez de saltarse fotogramas.
    std::function<bool()> waiting = [] { return false; };

    TimelineRuler& ruler() { return *ruler_; }

Q_SIGNALS:
    void frameChanged(int frame);
    void timelineEdited(const ff::Timeline& timeline);

private:
    TimelineRuler* ruler_;
    QToolButton* play_;
    QSpinBox *current_, *last_, *fps_;
    QTimer timer_;
    bool playing_ = false;
};

}  // namespace ff
