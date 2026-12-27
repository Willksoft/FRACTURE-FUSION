#include "node_palette.h"

#include "theme.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QScreen>
#include <QVBoxLayout>

namespace ff {
namespace {

/// Sin tildes ni mayúsculas, para que «rejilla» y «Réjilla» coincidan.
QString plain(const QString& text) {
    QString result;
    for (const QChar c : text.normalized(QString::NormalizationForm_D))
        if (c.category() != QChar::Mark_NonSpacing) result += c.toLower();
    return result;
}

}  // namespace

NodePalette::NodePalette(const Registry& registry, bool onlyWithInputs, QWidget* parent)
    : QFrame(parent, Qt::Popup), registry_(registry), onlyWithInputs_(onlyWithInputs) {
    setAttribute(Qt::WA_DeleteOnClose);
    setFrameShape(QFrame::Box);
    search_ = new QLineEdit;
    search_->setPlaceholderText(tr("Buscar un nodo…"));
    search_->installEventFilter(this);
    list_ = new QListWidget;
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(search_);
    layout->addWidget(list_);
    resize(290, 420);
    connect(search_, &QLineEdit::textChanged, this, &NodePalette::fill);
    connect(list_, &QListWidget::itemClicked, this, &NodePalette::accept);
    fill({});
}

void NodePalette::openAt(QPoint position) {
    const QScreen* screen = QGuiApplication::screenAt(position);
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect area = screen->availableGeometry();
    move(std::clamp(position.x(), area.left(), std::max(area.left(), area.right() - width())),
         std::clamp(position.y(), area.top(), std::max(area.top(), area.bottom() - height())));
    show();
    search_->setFocus();
}

void NodePalette::fill(const QString& filter) {
    list_->clear();
    const QString wanted = plain(filter.trimmed());
    std::vector<std::string> categories;
    for (const auto& type : registry_.types())
        if (std::find(categories.begin(), categories.end(), type->category) == categories.end())
            categories.push_back(type->category);
    for (const auto& category : categories) {
        bool titled = false;
        for (const auto& type : registry_.types()) {
            if (type->category != category || (onlyWithInputs_ && type->inputs.empty() && !type->variadic)) continue;
            const QString label = QString::fromStdString(type->label);
            const QString all = plain(label + ' ' + QString::fromStdString(type->id + ' ' + type->description));
            if (!all.contains(wanted)) continue;
            if (!titled) {
                auto* title = new QListWidgetItem(QString::fromStdString(category).toUpper(), list_);
                title->setFlags(Qt::NoItemFlags);
                title->setForeground(theme::categoryColor(category));
                QFont font = title->font();
                font.setPointSizeF(font.pointSizeF() * 0.8);
                font.setBold(true);
                title->setFont(font);
                titled = true;
            }
            auto* item = new QListWidgetItem(label, list_);
            item->setData(Qt::UserRole, QString::fromStdString(type->id));
            item->setToolTip(QString::fromStdString(type->description));
            // Lo que coincide en el nombre se elige antes que lo que coincide en la descripción.
            if (!list_->currentItem() || (!wanted.isEmpty() && plain(label).startsWith(wanted) &&
                                          !plain(list_->currentItem()->text()).startsWith(wanted)))
                list_->setCurrentItem(item);
        }
    }
}

void NodePalette::accept() {
    const auto* item = list_->currentItem();
    if (!item || item->data(Qt::UserRole).isNull()) return;
    const QString type = item->data(Qt::UserRole).toString();
    close();
    Q_EMIT chosen(type);
}

bool NodePalette::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            accept();
            return true;
        }
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            const int step = key == Qt::Key_Down ? 1 : -1;
            for (int row = list_->currentRow() + step; row >= 0 && row < list_->count(); row += step)
                if (list_->item(row)->flags() & Qt::ItemIsSelectable) {
                    list_->setCurrentRow(row);
                    break;
                }
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

}  // namespace ff
