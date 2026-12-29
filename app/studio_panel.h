#pragma once

#include "editor.h"
#include "ff/assistant.h"
#include "ff/create.h"
#include "ff/foley.h"
#include "ff/player.h"
#include "ff/screenplay.h"

#include <QWidget>

#include <functional>
#include <thread>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QTabWidget;

namespace ff {

/// Hacer una película sin tocar los nodos: escribir el guion, crear cosas con una
/// frase, inventar sonidos y pedir cambios a la IA. Lo que sale son nodos normales.
class StudioPanel : public QWidget {
    Q_OBJECT
public:
    explicit StudioPanel(Editor& editor, QWidget* parent = nullptr);
    ~StudioPanel() override;

    bool busy() const { return busy_; }
    const QString& message() const { return message_; }
    QTabWidget& pages() { return *pages_; }
    /// El nodo elegido en la red, para ponerle el efecto a él.
    std::function<NodeId()> chosen = [] { return kNoNode; };
    /// El fotograma en que se está, para que el efecto empiece ahí.
    std::function<int()> frame = [] { return 1; };
    void bringFile(const QString& file);
    /// Hace un objeto en 3D con una foto suya.
    void modelPhotos(const create::Photos& photos);
    /// Pregunta por las fotos de un objeto, su alto y si está vacío por dentro.
    void askPhotos();
    /// Hace la película del proyecto abierto y la guarda. Si se para, la siguiente vez sigue por donde iba.
    void saveFilm(const QString& file);
    /// Con el fondo vacío, la toma va delante de la escena en 3D.
    void composeTake(const QString& take, const QString& background);

Q_SIGNALS:
    /// Hay una película nueva: ocupa el lugar del proyecto abierto.
    void filmReady(const ff::Graph& graph);
    void frameWanted(int frame);
    /// Se ha añadido algo a la escena.
    void sceneChanged();
    void ended();

private:
    QWidget* scriptPage();
    QWidget* createPage();
    QWidget* effectsPage();
    QWidget* soundPage();
    QWidget* setupPage();

    void makeFilm();
    void askFilm();
    void writeWithAi();
    void createThings();
    void changeWithAi();
    void addEffect();
    QString askFile(const QString& title, bool pictures, bool still = false);
    void describeSound();
    void listen();
    void saveSounds();
    void addSound();
    void installAi();
    void installVoices();

    assistant::Settings settings() const;
    foley::Effect effect() const;
    void showEffect(const foley::Effect& effect);
    /// Pone la escena nueva si nadie ha tocado la otra mientras tanto.
    void replaceScene(const Graph& before, Graph after, const QString& label);

    /// Hace `work` en otro hilo. Lo que devuelve se ejecuta después en la ventana.
    using Work = std::function<std::function<void()>(std::stop_token)>;
    void run(const QString& doing, Work work);
    void post(std::function<void()> fn);
    void progress(double part);
    void say(const QString& text, bool failed = false);
    void refresh();

    Editor& editor_;
    QTabWidget* pages_;
    QPlainTextEdit *script_, *request_;
    QListWidget* shots_;
    QLineEdit *soundText_, *url_, *model_, *key_, *effect_;
    QCheckBox* captions_;
    QComboBox *quality_, *frameSize_;
    QComboBox *kind_, *material_, *service_;
    QSlider *intensity_, *size_, *distance_, *room_;
    QSpinBox *seconds_, *seed_, *variations_;
    QLabel *status_, *aiState_, *voiceState_;
    QPushButton *stop_, *installAi_, *installVoices_;
    QProgressBar* progress_;
    std::vector<QPushButton*> actions_;  ///< No se pueden pulsar mientras se trabaja.
    QString message_;
    Player player_;
    bool busy_ = false;
    std::jthread thread_;
};

}  // namespace ff
