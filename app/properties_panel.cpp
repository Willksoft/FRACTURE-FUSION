#include "properties_panel.h"

#include "dialogs.h"
#include "ff/animation.h"
#include "ff/files.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTextBlock>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>

namespace ff {
namespace {

QString text(const std::string& s) { return QString::fromStdString(s); }

/// Casilla numérica que admite punto o coma, no muestra ceros sobrantes y no
/// cambia al pasar la rueda del ratón por encima.
class NumberBox : public QDoubleSpinBox {
public:
    explicit NumberBox(const ParamSpec& spec) {
        const bool whole = spec.type == ParamType::Int;
        QLocale locale = QLocale::c();
        locale.setNumberOptions(QLocale::OmitGroupSeparator | QLocale::RejectGroupSeparator);
        setLocale(locale);
        setDecimals(whole ? 0 : 5);
        setRange(std::max(spec.hardMin, whole ? -2147483647.0 : -1e9), std::min(spec.hardMax, whole ? 2147483647.0 : 1e9));
        const double span = spec.softMax - spec.softMin;
        setSingleStep(whole ? 1 : std::pow(10, std::floor(std::log10(std::max(span, 1e-3)))) / 10);
        setButtonSymbols(NoButtons);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumWidth(64);
    }
    QString textFromValue(double value) const override {
        QString s = QString::number(value, 'f', decimals());
        if (s.contains('.')) {
            while (s.endsWith('0')) s.chop(1);
            if (s.endsWith('.')) s.chop(1);
        }
        return s == "-0" ? QString("0") : s;
    }
    double valueFromText(const QString& s) const override { return QDoubleSpinBox::valueFromText(QString(s).replace(',', '.')); }
    QValidator::State validate(QString& s, int& position) const override {
        s.replace(',', '.');
        return QDoubleSpinBox::validate(s, position);
    }
    QSize sizeHint() const override { return {72, QDoubleSpinBox::sizeHint().height()}; }

protected:
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

class QuietSlider : public QSlider {
public:
    using QSlider::QSlider;

protected:
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

/// Editor de código. Se aplica con Ctrl+Intro o al salir de él.
class CodeEdit : public QPlainTextEdit {
public:
    CodeEdit() {
        setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        setLineWrapMode(NoWrap);
        setMinimumHeight(60);
        setTabStopDistance(4 * fontMetrics().horizontalAdvance(' '));
    }
    std::function<void()> apply;

protected:
    void keyPressEvent(QKeyEvent* e) override {
        const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
        if (enter && (e->modifiers() & Qt::ControlModifier)) return apply();
        if (e->key() == Qt::Key_Tab) return insertPlainText("    ");
        if (enter) {
            // La línea nueva empieza a la altura de la anterior, o un paso más tras «:».
            const QString line = textCursor().block().text().left(textCursor().positionInBlock());
            qsizetype indent = 0;
            while (indent < line.size() && line[indent] == ' ') ++indent;
            return insertPlainText('\n' + QString(indent + (line.trimmed().endsWith(':') ? 4 : 0), ' '));
        }
        QPlainTextEdit::keyPressEvent(e);
    }
    void focusOutEvent(QFocusEvent* e) override {
        QPlainTextEdit::focusOutEvent(e);
        if (document()->isModified() && e->reason() != Qt::PopupFocusReason) apply();
    }
};

double asNumber(const ParamValue& v) { return std::holds_alternative<int>(v) ? std::get<int>(v) : std::get<double>(v); }

ParamValue toValue(const ParamSpec& spec, double number) {
    if (spec.type == ParamType::Int) return int(std::lround(number));
    return number;
}

}  // namespace

PropertiesPanel::PropertiesPanel(Editor& editor, QWidget* parent) : QWidget(parent), editor_(editor) {
    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    report_ = new QLabel;
    report_->setObjectName("report");
    report_->setWordWrap(true);
    report_->setTextFormat(Qt::PlainText);
    report_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    report_->hide();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(report_);
    layout->addWidget(scroll_, 1);
    setMinimumWidth(270);
    connect(&editor, &Editor::changed, this, &PropertiesPanel::refresh);
    rebuild();
}

void PropertiesPanel::setNode(int node) {
    node_ = node;
    editor_.endStep();
    setReport(nullptr);
    rebuild();
}

void PropertiesPanel::setFrame(int frame) {
    if (frame == frame_) return;
    frame_ = frame;
    if (const Node* node = editor_.graph().find(node_); node && !node->keys.empty()) refresh();
}

void PropertiesPanel::setReport(const NodeReport* report) {
    const bool visible = report && !report->message.empty();
    report_->setVisible(visible);
    if (!visible) return;
    const QColor color = report->state == NodeReport::State::Error ? theme::error : theme::warning;
    report_->setText(text(report->message));
    report_->setStyleSheet(QString("background: #2a2023; color: %1; border-left: 3px solid %1; padding: 10px;").arg(color.name()));
}

void PropertiesPanel::change(const ParamSpec& spec, ParamValue value) {
    if (refreshing_) return;
    editor_.edit(tr("Cambiar %1").arg(text(spec.label).toLower()),
                 [&](Graph& g) {
                     // Cambiar un valor animado fija su clave en este fotograma.
                     if (g.find(node_)->keys.contains(spec.name)) g.setKey(node_, spec.name, frame_, value);
                     else g.setParam(node_, spec.name, value);
                 },
                 std::to_string(node_) + "." + spec.name + "@" + std::to_string(frame_));
}

QWidget* PropertiesPanel::makeControl(const ParamSpec& spec) {
    const QString name = text(spec.name);
    const ParamSpec* p = &spec;  // vive en el registro, tanto como el programa
    switch (spec.type) {
        case ParamType::Bool: {
            auto* box = new QCheckBox(text(spec.label));
            box->setObjectName(name);
            connect(box, &QCheckBox::toggled, this, [this, p](bool on) {
                change(*p, on);
                editor_.endStep();
            });
            refreshers_.push_back([box, p](const Node& n) { box->setChecked(std::get<bool>(n.params.at(p->name))); });
            return box;
        }
        case ParamType::Int:
        case ParamType::Float: {
            auto* row = new QWidget;
            auto* layout = new QHBoxLayout(row);
            layout->setContentsMargins(0, 0, 0, 0);
            auto* number = new NumberBox(spec);
            number->setObjectName(name);
            auto* slider = new QuietSlider(Qt::Horizontal);
            slider->setObjectName(name + ".slider");
            const bool whole = spec.type == ParamType::Int && spec.softMax - spec.softMin <= 1000;
            slider->setRange(0, whole ? int(spec.softMax - spec.softMin) : 1000);
            const double unit = (spec.softMax - spec.softMin) / slider->maximum();
            layout->addWidget(slider, 1);
            layout->addWidget(number);
            connect(slider, &QSlider::valueChanged, this, [this, p, unit](int v) { change(*p, toValue(*p, p->softMin + v * unit)); });
            connect(slider, &QSlider::sliderReleased, this, [this] { editor_.endStep(); });
            connect(number, &QDoubleSpinBox::valueChanged, this, [this, p](double v) { change(*p, toValue(*p, v)); });
            connect(number, &QDoubleSpinBox::editingFinished, this, [this] { editor_.endStep(); });
            refreshers_.push_back([=](const Node& n) {
                const double v = asNumber(n.params.at(p->name));
                // No se reescribe lo que se está tecleando si ya vale lo mismo.
                if (number->value() != v) number->setValue(v);
                if (!slider->isSliderDown())
                    slider->setValue(int(std::lround(std::clamp((v - p->softMin) / unit, 0.0, double(slider->maximum())))));
            });
            return row;
        }
        case ParamType::Vector: {
            auto* row = new QWidget;
            row->setObjectName(name);
            auto* layout = new QHBoxLayout(row);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(4);
            const char* colors[] = {"#eb5757", "#6cd09a", "#548af7"};
            for (int axis = 0; axis < 3; ++axis) {
                auto* number = new NumberBox(spec);
                number->setObjectName(name + "." + QChar('x' + axis));
                number->setStyleSheet(QString("border-left: 3px solid %1;").arg(colors[axis]));
                layout->addWidget(number, 1);
                connect(number, &QDoubleSpinBox::valueChanged, this, [this, p, axis](double v) {
                    if (refreshing_) return;
                    Vec3 value = std::get<Vec3>(paramsAt(*editor_.graph().find(node_), frame_).at(p->name));
                    value[axis] = float(v);
                    change(*p, value);
                });
                connect(number, &QDoubleSpinBox::editingFinished, this, [this] { editor_.endStep(); });
                refreshers_.push_back([=](const Node& n) {
                    const float v = std::get<Vec3>(n.params.at(p->name))[axis];
                    if (float(number->value()) != v) number->setValue(double(v));
                });
            }
            return row;
        }
        case ParamType::Choice: {
            auto* box = new QComboBox;
            box->setObjectName(name);
            for (const auto& [id, label] : spec.choices) box->addItem(text(label), text(id));
            connect(box, &QComboBox::currentIndexChanged, this, [this, p, box](int index) {
                if (index < 0) return;
                change(*p, box->itemData(index).toString().toStdString());
                editor_.endStep();
            });
            refreshers_.push_back([box, p](const Node& n) { box->setCurrentIndex(box->findData(text(std::get<std::string>(n.params.at(p->name))))); });
            return box;
        }
        case ParamType::Text: {
            auto* edit = new CodeEdit;
            edit->setObjectName(name);
            // Una condición ocupa una línea; un programa, muchas.
            if (std::get<std::string>(p->defaultValue).find('\n') != std::string::npos) edit->setMinimumHeight(230);
            else edit->setFixedHeight(60);
            const auto apply = [this, p, edit] {
                change(*p, edit->toPlainText().toStdString());
                editor_.endStep();
            };
            edit->apply = apply;
            auto* box = new QWidget;
            auto* column = new QVBoxLayout(box);
            column->setContentsMargins(0, 0, 0, 0);
            auto* button = new QPushButton(tr("Aplicar (Ctrl+Intro)"));
            button->setObjectName(name + ".apply");
            connect(button, &QPushButton::clicked, this, apply);
            column->addWidget(edit);
            column->addWidget(button);
            refreshers_.push_back([edit, p, last = std::make_shared<std::string>()](const Node& n) {
                // Un cambio en otro valor no debe borrar lo que se está escribiendo.
                const auto& value = std::get<std::string>(n.params.at(p->name));
                if (value == *last && edit->document()->isModified()) return;
                *last = value;
                if (edit->toPlainText() != text(value)) edit->setPlainText(text(value));
                edit->document()->setModified(false);
            });
            return box;
        }
        case ParamType::FileOpen:
        case ParamType::FileSave: break;
    }
    auto* row = new QWidget;
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* edit = new QLineEdit;
    edit->setObjectName(name);
    auto* browse = new QPushButton(tr("Elegir…"));
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    connect(edit, &QLineEdit::editingFinished, this, [this, p, edit] {
        change(*p, edit->text().trimmed().toStdString());
        editor_.endStep();
    });
    connect(browse, &QPushButton::clicked, this, [this, p, edit] {
        const QString file = p->type == ParamType::FileSave ? askExportFile(this, text(p->label), edit->text(), p->image)
                                                            : QFileDialog::getOpenFileName(this, text(p->label), edit->text(),
                                                                                           p->image ? imageFilter() : p->volume ? volumeFilter() : p->sound ? soundFilter() : importFilter());
        if (file.isEmpty()) return;
        change(*p, file.toStdString());
        editor_.endStep();
    });
    refreshers_.push_back([edit, p](const Node& n) {
        const QString value = text(std::get<std::string>(n.params.at(p->name)));
        if (edit->text() != value) edit->setText(value);
    });
    return row;
}

void PropertiesPanel::rebuild() {
    refreshers_.clear();
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(5);
    const Node* node = editor_.graph().find(node_);
    builtType_ = node ? node->type : std::string();
    if (!node) {
        auto* hint = new QLabel(tr("Selecciona un nodo para ver sus valores.\n\n"
                                   "Para añadir nodos, pulsa Tab o el botón derecho en el editor."));
        hint->setWordWrap(true);
        hint->setStyleSheet("color: #9a9faa;");
        layout->addWidget(hint);
    } else {
        const NodeType& type = editor_.graph().typeOf(*node);
        auto* title = new QLabel(text(type.label));
        title->setStyleSheet(QString("font-weight: bold; font-size: 15px; color: %1;").arg(theme::categoryColor(type.category).name()));
        auto* description = new QLabel(text(type.description));
        description->setWordWrap(true);
        description->setStyleSheet("color: #9a9faa;");
        auto* name = new QLineEdit;
        name->setObjectName("node.name");
        connect(name, &QLineEdit::editingFinished, this, [this, name] {
            if (name->text().trimmed().isEmpty()) return refresh();
            editor_.edit(tr("Renombrar"), [&](Graph& g) {
                if (g.find(node_)->name != name->text().trimmed().toStdString()) g.setName(node_, name->text().trimmed().toStdString());
            });
        });
        refreshers_.push_back([name](const Node& n) { if (name->text() != text(n.name)) name->setText(text(n.name)); });
        layout->addWidget(title);
        layout->addWidget(description);
        layout->addSpacing(6);
        const auto keyButton = [&](const ParamSpec& spec) {
            const ParamSpec* p = &spec;
            auto* key = new QToolButton;
            key->setObjectName(text(spec.name) + ".key");
            key->setAutoRaise(true);
            key->setFocusPolicy(Qt::NoFocus);
            key->setFixedSize(20, 18);
            connect(key, &QToolButton::clicked, this, [this, p] {
                const Node& n = *editor_.graph().find(node_);
                const auto it = n.keys.find(p->name);
                const bool here = it != n.keys.end() &&
                                  std::any_of(it->second.begin(), it->second.end(), [&](const Keyframe& k) { return k.frame == frame_; });
                const ParamValue value = paramsAt(n, frame_).at(p->name);
                editor_.edit(here ? tr("Quitar clave") : tr("Poner clave"), [&](Graph& g) {
                    if (here) g.removeKey(node_, p->name, frame_);
                    else g.setKey(node_, p->name, frame_, value);
                });
            });
            refreshers_.push_back([this, key, p](const Node& n) {
                const auto it = n.keys.find(p->name);
                const bool animated = it != n.keys.end();
                const bool here = animated && std::any_of(it->second.begin(), it->second.end(),
                                                          [&](const Keyframe& k) { return k.frame == frame_; });
                key->setText(here ? "◆" : "◇");
                key->setStyleSheet(QString("QToolButton { border: none; padding: 0; color: %1; }")
                                       .arg((animated ? theme::warning : theme::muted).name()));
                key->setToolTip(here ? PropertiesPanel::tr("Quitar la clave de este fotograma")
                                     : PropertiesPanel::tr("Fijar el valor en este fotograma para animarlo"));
            });
            return key;
        };
        const auto addLabel = [&](const QString& label, const std::string& help, const ParamSpec* spec = nullptr) {
            auto* l = new QLabel(label);
            l->setStyleSheet("color: #b9bdc6;");
            l->setToolTip(text(help).toHtmlEscaped());
            layout->addSpacing(5);
            if (!spec || !Graph::canAnimate(spec->type)) return layout->addWidget(l);
            auto* row = new QHBoxLayout;
            row->addWidget(l, 1);
            row->addWidget(keyButton(*spec));
            layout->addLayout(row);
        };
        addLabel(tr("Nombre"), {});
        layout->addWidget(name);
        for (const ParamSpec& spec : type.params) {
            if (spec.inView) {
                auto* clear = new QPushButton(tr("Quitar toda la pintura"));
                clear->setObjectName(text(spec.name) + ".clear");
                connect(clear, &QPushButton::clicked, this, [this, p = &spec] {
                    change(*p, p->defaultValue);
                    editor_.endStep();
                });
                refreshers_.push_back([clear, p = &spec](const Node& n) { clear->setEnabled(n.params.at(p->name) != p->defaultValue); });
                layout->addSpacing(8);
                layout->addWidget(clear);
                continue;
            }
            if (spec.type != ParamType::Bool) addLabel(text(spec.label), spec.help, &spec);
            else layout->addSpacing(5);
            QWidget* control = makeControl(spec);
            if (!spec.help.empty()) control->setToolTip(text(spec.help).toHtmlEscaped());
            layout->addWidget(control);
        }
        if (type.exportsFile) {
            auto* button = new QPushButton(tr("Exportar ahora"));
            button->setObjectName("export");
            connect(button, &QPushButton::clicked, this, [this] { Q_EMIT exportRequested(node_); });
            layout->addSpacing(8);
            layout->addWidget(button);
        }
    }
    layout->addStretch(1);
    scroll_->setWidget(content);  // borra el contenido anterior
    refresh();
}

void PropertiesPanel::refresh() {
    const Node* node = editor_.graph().find(node_);
    if ((node ? node->type : std::string()) != builtType_) {
        if (!node) node_ = kNoNode;
        return rebuild();
    }
    if (!node) return;
    refreshing_ = true;
    Node shown = *node;
    shown.params = paramsAt(*node, frame_);
    for (const auto& update : refreshers_) update(shown);
    refreshing_ = false;
}

}  // namespace ff
