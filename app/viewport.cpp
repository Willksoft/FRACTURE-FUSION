#include "viewport.h"

#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QStackedLayout>
#include <QTimer>
#include <QVersionNumber>
#include <QVulkanWindow>

#include <cmath>

namespace ff {

/// Ventana nativa donde dibuja Vulkan. Va incrustada en el Viewport.
class VulkanView : public QVulkanWindow {
public:
    explicit VulkanView(Viewport& owner) : owner_(owner) {}

    QVulkanWindowRenderer* createRenderer() override;

    Viewport& owner_;
    bool meshChanged_ = true;

protected:
    void exposeEvent(QExposeEvent* e) override {
        QVulkanWindow::exposeEvent(e);
        if (checked_ || !isExposed()) return;
        checked_ = true;
        // Qt solo anota en el registro que no ha podido abrir la tarjeta; hay que preguntárselo.
        QTimer::singleShot(500, &owner_, [this] {
            if (owner_.view_ == this && isExposed() && !size().isEmpty() && !isValid())
                owner_.fail(Viewport::tr("La tarjeta gráfica está presente, pero Vulkan no consigue usarla."));
        });
    }
    void mousePressEvent(QMouseEvent* e) override {
        last_ = e->position();
        requestActivate();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const QPointF d = e->position() - last_;
        last_ = e->position();
        const auto dx = float(d.x() / std::max(height(), 1)), dy = float(d.y() / std::max(height(), 1));
        OrbitCamera& camera = owner_.camera_;
        const bool shift = e->modifiers() & Qt::ShiftModifier;
        if ((e->buttons() & Qt::MiddleButton) || ((e->buttons() & Qt::LeftButton) && shift)) camera.pan(-dx, dy);
        else if (e->buttons() & Qt::LeftButton) camera.orbit(-dx * 5, dy * 5);
        else if (e->buttons() & Qt::RightButton) camera.dolly(std::exp(dy * 4));
        else return;
        requestUpdate();
    }
    void wheelEvent(QWheelEvent* e) override {
        owner_.camera_.dolly(float(std::pow(0.999, e->angleDelta().y())));
        requestUpdate();
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_F) owner_.frame();
        else QVulkanWindow::keyPressEvent(e);
    }

private:
    QPointF last_;
    bool checked_ = false;
};

namespace {

class WindowRenderer : public QVulkanWindowRenderer {
public:
    WindowRenderer(VulkanView& window, std::function<void(QString)> fail) : window_(window), fail_(std::move(fail)) {}

    void initResources() override {
        try {
            VulkanDevice device;
            QVulkanInstance* instance = window_.vulkanInstance();
            device.api = VulkanApi::load([&](const char* name) {
                return reinterpret_cast<PFN_vkVoidFunction>(instance->getInstanceProcAddr(name));
            });
            device.physical = window_.physicalDevice();
            device.device = window_.device();
            device.queue = window_.graphicsQueue();
            device.queueFamily = window_.graphicsQueueFamilyIndex();
            // QVulkanWindow activa todo lo que la tarjeta admite.
            VkPhysicalDeviceFeatures features{};
            const auto query = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(
                instance->getInstanceProcAddr("vkGetPhysicalDeviceFeatures"));
            if (query) query(device.physical, &features);
            device.largePoints = features.largePoints;
            scene_ = std::make_unique<SceneRenderer>(device, window_.defaultRenderPass(), window_.sampleCountFlagBits());
            window_.meshChanged_ = true;
        } catch (const std::exception& e) {
            fail_(QString::fromUtf8(e.what()));
        }
    }
    void releaseResources() override { scene_.reset(); }

    void startNextFrame() override;

private:
    VulkanView& window_;
    std::function<void(QString)> fail_;
    std::unique_ptr<SceneRenderer> scene_;

public:
    std::function<const RenderMesh*()> mesh;
    std::function<void(VkCommandBuffer, VkExtent2D, SceneRenderer&)> draw;
};

void WindowRenderer::startNextFrame() {
    if (scene_ && window_.meshChanged_) {
        window_.meshChanged_ = false;
        try {
            const RenderMesh* m = mesh();
            scene_->setMesh(m ? *m : RenderMesh{});
        } catch (const std::exception& e) {
            // SceneRenderer se queda vacío y admite la malla siguiente.
            QTimer::singleShot(0, &window_.owner_, [owner = &window_.owner_, reason = QString::fromUtf8(e.what())] {
                Q_EMIT owner->drawingFailed(reason);
            });
        }
    }
    const QSize size = window_.swapChainImageSize();
    VkClearValue clear[3]{};
    clear[1].depthStencil = {1, 0};
    VkRenderPassBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    begin.renderPass = window_.defaultRenderPass();
    begin.framebuffer = window_.currentFramebuffer();
    begin.renderArea.extent = {uint32_t(size.width()), uint32_t(size.height())};
    begin.clearValueCount = window_.sampleCountFlagBits() > VK_SAMPLE_COUNT_1_BIT ? 3 : 2;
    begin.pClearValues = clear;
    const VkCommandBuffer cmd = window_.currentCommandBuffer();
    const auto function = [&](const char* name) { return window_.vulkanInstance()->getInstanceProcAddr(name); };
    static const auto beginPass = reinterpret_cast<PFN_vkCmdBeginRenderPass>(function("vkCmdBeginRenderPass"));
    static const auto endPass = reinterpret_cast<PFN_vkCmdEndRenderPass>(function("vkCmdEndRenderPass"));
    beginPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    if (scene_) draw(cmd, begin.renderArea.extent, *scene_);
    endPass(cmd);
    window_.frameReady();
}

}  // namespace

QVulkanWindowRenderer* VulkanView::createRenderer() {
    // El aviso se aplaza: no se puede destruir la ventana mientras está dibujando.
    auto* renderer = new WindowRenderer(*this, [this](const QString& reason) {
        QTimer::singleShot(0, &owner_, [owner = &owner_, reason] { owner->fail(reason); });
    });
    renderer->mesh = [this] { return owner_.mesh_.get(); };
    renderer->draw = [this](VkCommandBuffer cmd, VkExtent2D extent, SceneRenderer& scene) {
        scene.record(cmd, extent, owner_.camera_, owner_.options_);
    };
    return renderer;
}

Viewport::Viewport(QWidget* parent) : QWidget(parent) {
    message_ = new QLabel;
    message_->setAlignment(Qt::AlignCenter);
    message_->setWordWrap(true);
    message_->setMargin(40);
    message_->setTextFormat(Qt::PlainText);
    message_->setStyleSheet("background: #17181b; color: #b9bdc6; font-size: 14px;");
    stack_ = new QStackedLayout(this);
    stack_->setContentsMargins(0, 0, 0, 0);
    stack_->addWidget(message_);
    setMinimumSize(320, 240);

    instance_ = std::make_unique<QVulkanInstance>();
    if (qEnvironmentVariableIsSet("FF_VALIDATE")) instance_->setLayers({"VK_LAYER_KHRONOS_validation"});
    instance_->setApiVersion(QVersionNumber(1, 0));
    if (!instance_->create()) {
        instance_.reset();
        fail(tr("Este equipo no tiene Vulkan o su controlador no funciona."));
        return;
    }
    view_ = new VulkanView(*this);
    view_->setVulkanInstance(instance_.get());
    if (view_->availablePhysicalDevices().isEmpty()) {
        delete view_;
        view_ = nullptr;
        fail(tr("No se ha encontrado ninguna tarjeta gráfica compatible con Vulkan."));
        return;
    }
    // Los shaders ya escriben el color final; un formato sRGB lo aclararía otra vez.
    view_->setPreferredColorFormats({VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM});
    if (view_->supportedSampleCounts().contains(4)) view_->setSampleCount(4);
    container_ = QWidget::createWindowContainer(view_, this);
    container_->setFocusPolicy(Qt::StrongFocus);
    stack_->addWidget(container_);
    stack_->setCurrentWidget(container_);
}

Viewport::~Viewport() {
    delete container_;  // la ventana debe desaparecer antes que la instancia de Vulkan
}

void Viewport::fail(const QString& reason) {
    delete container_;
    container_ = nullptr;
    view_ = nullptr;
    message_->setText(tr("No se puede mostrar la vista 3D.\n\n%1\n\nActualizar el controlador de la tarjeta gráfica "
                         "suele resolverlo. Mientras tanto puedes editar los nodos, guardar y exportar.").arg(reason));
    stack_->setCurrentWidget(message_);
}

QString Viewport::problem() const { return view_ ? QString() : message_->text(); }

void Viewport::setMesh(std::shared_ptr<const RenderMesh> mesh) {
    mesh_ = std::move(mesh);
    if (!view_) return;
    view_->meshChanged_ = true;
    view_->requestUpdate();
}

void Viewport::setOptions(const ViewOptions& options) {
    options_ = options;
    if (view_) view_->requestUpdate();
}

void Viewport::frame() {
    if (mesh_) camera_.frame(mesh_->bounds, float(width()) / float(std::max(height(), 1)));
    if (view_) view_->requestUpdate();
}

}  // namespace ff
