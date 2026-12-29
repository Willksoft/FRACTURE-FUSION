#include "gpu_tracer.h"

#include "gpu_buffer.h"
#include "vulkan_context.h"

#include "trace_comp.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <numeric>

namespace ff {
namespace {

// ---- Datos tal como los lee trace.comp

using Float3 = std::array<float, 3>;
Float3 plain(const Vec3& v) { return {v.x(), v.y(), v.z()}; }

struct GpuNode {
    Float3 lo0{};
    int32_t child0 = 0;
    Float3 hi0{};
    int32_t count0 = -1;
    Float3 lo1{};
    int32_t child1 = 0;
    Float3 hi1{};
    int32_t count1 = -1;
};
struct GpuTri {
    Float3 a;
    int32_t material;
    Float3 ab;
    float lampPdf;
    Float3 ac;
    int32_t prim;
};
struct GpuBall {
    Float3 center;
    float radius;
    int32_t material, unused[3];
};
struct GpuMaterial {
    Float3 color;
    float roughness, metal, emission, glass, bump, normalAmount;
    int32_t texture, roughTexture, bumpTexture, normalTexture, unused[3];
    bool operator==(const GpuMaterial&) const = default;
};
struct GpuProjection {
    Float3 u;
    int32_t kind;
    Float3 v;
    float turn;
    std::array<float, 4> move;
};
struct GpuSmoke {
    Float3 lo;
    float voxel;
    Float3 hi;
    float scale;
    Float3 color;
    int32_t unused;
    std::array<int32_t, 3> size;
    uint32_t voxels;
    std::array<int32_t, 3> blocks;
    uint32_t busy;
};
struct GpuLamp {
    float sum;
    int32_t tri;
};
struct GpuPicture {
    uint32_t first;
    int32_t width, height, unused;
};
struct GpuScene {
    Float3 eye;
    float scaleY;
    Float3 right;
    float focus;
    Float3 up;
    float aperture;
    Float3 forward;
    float reach;
    Float3 sunDirection;
    float sunCosine;
    Float3 sunLight;
    float sun;
    Float3 zenith;
    float lampTotal;
    Float3 horizon;
    float brightness;
    int32_t width, height;
    float epsilon, groundHeight;
    int32_t meshRoot, ballRoot, lampCount, smokeCount;
    uint32_t ground, transparent, hasPaint, unused;
};
struct GpuBatch {
    uint32_t start, stride, blocks, across;
    std::array<uint32_t, 2> key, fixedKey;
    std::array<float, 2> advance;
};
static_assert(sizeof(GpuNode) == 64 && sizeof(GpuTri) == 48 && sizeof(GpuBall) == 32 && sizeof(GpuMaterial) == 64 && sizeof(GpuProjection) == 48 &&
              sizeof(GpuSmoke) == 80 && sizeof(GpuLamp) == 8 && sizeof(GpuPicture) == 16 && sizeof(GpuScene) == 176 && sizeof(GpuBatch) == 40);

// ---- Árbol de cajas

float halfArea(const Bounds& b) {
    const Vec3 s = b.size();
    return s.x() * s.y() + s.y() * s.z() + s.z() * s.x();
}

/// Junta las hojas de un BoxTree en un árbol con las dos cajas de los hijos en
/// cada nodo: la tarjeta lee la mitad de veces, y la pila que necesita tiene tope.
class TreeBuilder {
public:
    static constexpr int kDeepest = 46;  ///< Menos que la pila de trace.comp.

    TreeBuilder(const BoxTree& tree, const std::vector<Bounds>& boxes, std::vector<GpuNode>& out) : out_(out) {
        float everything = std::numeric_limits<float>::infinity();
        tree.visitNear(Vec3::Zero(), everything, [&](int32_t first, int32_t last, float&) { leaves_.push_back({first, last - first, {}}); });
        std::sort(leaves_.begin(), leaves_.end(), [](const Leaf& a, const Leaf& b) { return a.first < b.first; });
        for (Leaf& leaf : leaves_)
            for (int32_t i = leaf.first; i < leaf.first + leaf.count; ++i) join(leaf.box, boxes[size_t(tree.order()[size_t(i)])]);
        after_.resize(leaves_.size());
    }
    /// Número del primer nodo, o -1 si no hay nada.
    int32_t build() {
        if (leaves_.empty()) return -1;
        const auto root = int32_t(out_.size());
        out_.emplace_back();
        if (leaves_.size() == 1) attach(root, 0, leaves_[0].box, leaves_[0].first, leaves_[0].count);
        else split(root, 0, leaves_.size(), 1);
        return root;
    }

private:
    struct Leaf {
        int32_t first, count;
        Bounds box;
    };
    static void join(Bounds& to, const Bounds& b) {
        to.expand(b.min);
        to.expand(b.max);
    }
    void attach(int32_t node, int side, const Bounds& box, int32_t child, int32_t count) {
        GpuNode& n = out_[size_t(node)];
        (side ? n.lo1 : n.lo0) = plain(box.min);
        (side ? n.hi1 : n.hi0) = plain(box.max);
        (side ? n.child1 : n.child0) = child;
        (side ? n.count1 : n.count0) = count;
    }
    void split(int32_t node, size_t first, size_t last, int depth) {
        const size_t count = last - first;
        size_t middle = first + count / 2;
        if (depth + int(std::bit_width(count)) < kDeepest) {
            // Las hojas ya vienen ordenadas por cercanía: basta con elegir dónde cortar.
            Bounds sweep;
            size_t shapes = 0;
            for (size_t i = last; --i > first;) {
                join(sweep, leaves_[i].box);
                shapes += size_t(leaves_[i].count);
                after_[i] = halfArea(sweep) * float(shapes);
            }
            sweep = {};
            shapes = 0;
            float best = std::numeric_limits<float>::infinity();
            for (size_t i = first + 1; i < last; ++i) {
                join(sweep, leaves_[i - 1].box);
                shapes += size_t(leaves_[i - 1].count);
                const float cost = halfArea(sweep) * float(shapes) + after_[i];
                if (cost < best) best = cost, middle = i;
            }
        }
        for (int side = 0; side < 2; ++side) {
            const size_t a = side ? middle : first, b = side ? last : middle;
            Bounds box;
            for (size_t i = a; i < b; ++i) join(box, leaves_[i].box);
            if (b - a == 1) {
                attach(node, side, box, leaves_[a].first, leaves_[a].count);
                continue;
            }
            const auto child = int32_t(out_.size());
            out_.emplace_back();
            attach(node, side, box, child, 0);
            split(child, a, b, depth + 1);
        }
    }

    std::vector<GpuNode>& out_;
    std::vector<Leaf> leaves_;
    std::vector<float> after_;  ///< Lo que cuesta de cada hoja en adelante.
};

// ---- Dispositivo

constexpr uint32_t kBuffers = 16;  ///< Sin contar el de la escena.
constexpr int kBlock = 8;          ///< Lado, en píxeles, de lo que calcula cada grupo.
constexpr uint32_t kBlockPixels = kBlock * kBlock;

/// Dispositivo y programa de cálculo. Prepararlos es lento, así que se comparten
/// y duran hasta que termina el programa.
struct Engine {
    VulkanContext context;
    const VulkanDevice& device = context.device();
    std::mutex queue;  ///< Una cola de Vulkan no se puede usar desde dos hilos a la vez.
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    explicit Engine(bool validate) : context(VulkanContext::Use::Compute, validate) {}
    ~Engine() {
        const auto& vk = device.api;
        vk.vkDestroyPipeline(device.device, pipeline, nullptr);
        vk.vkDestroyPipelineLayout(device.device, layout, nullptr);
        vk.vkDestroyDescriptorSetLayout(device.device, setLayout, nullptr);
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void preparePipeline() {
        if (pipeline) return;
        const VkPhysicalDeviceLimits& limits = context.properties().limits;
        if (std::min(limits.maxPerStageDescriptorStorageBuffers, limits.maxDescriptorSetStorageBuffers) < kBuffers ||
            limits.maxComputeWorkGroupInvocations < kBlockPixels)
            throw VulkanError("La tarjeta gráfica es demasiado limitada para el render final");
        const auto& vk = device.api;
        std::array<VkDescriptorSetLayoutBinding, kBuffers + 1> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        if (!setLayout) {
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount = uint32_t(bindings.size());
            info.pBindings = bindings.data();
            checkVulkan(vk.vkCreateDescriptorSetLayout(device.device, &info, nullptr, &setLayout), "preparar el cálculo");
        }
        if (!layout) {
            const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GpuBatch)};
            VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            info.setLayoutCount = 1;
            info.pSetLayouts = &setLayout;
            info.pushConstantRangeCount = 1;
            info.pPushConstantRanges = &range;
            checkVulkan(vk.vkCreatePipelineLayout(device.device, &info, nullptr, &layout), "preparar el cálculo");
        }
        VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        code.codeSize = sizeof(trace_comp);
        code.pCode = trace_comp;
        VkShaderModule shader = VK_NULL_HANDLE;
        checkVulkan(vk.vkCreateShaderModule(device.device, &code, nullptr, &shader), "cargar un shader");
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = shader;
        info.stage.pName = "main";
        info.layout = layout;
        const VkResult result = vk.vkCreateComputePipelines(device.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
        vk.vkDestroyShaderModule(device.device, shader, nullptr);
        checkVulkan(result, "preparar el cálculo");
    }

    /// Con FF_VULKAN_VALIDATION, un aviso de las capas de validación cuenta como un fallo.
    void checkMessages() const {
        if (!context.validating()) return;
        if (const auto messages = context.messages(); !messages.empty()) throw VulkanError(messages.front());
    }
};

struct EngineHolder {
    std::mutex mutex;
    Engine* engine = nullptr;
    bool lost = false;
};
EngineHolder& holder() {
    // No se destruye: al cerrarse el programa, el controlador puede haberse ido antes.
    static auto* const shared = new EngineHolder;
    return *shared;
}

Engine& engineFor(bool software) {
    EngineHolder& h = holder();
    const std::lock_guard lock(h.mutex);
    // Insistir después de un cuelgue puede dejar la pantalla sin controlador.
    if (h.lost) throw VulkanError("La tarjeta gráfica dejó de responder; no se usará hasta reiniciar el programa");
    if (!h.engine) h.engine = new Engine(std::getenv("FF_VULKAN_VALIDATION") != nullptr);
    const VkPhysicalDeviceProperties& p = h.engine->context.properties();
    if (!software && p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
        throw VulkanError(std::string("No hay ninguna tarjeta gráfica con Vulkan; solo un sustituto que usa el procesador (") + p.deviceName + ")");
    try {
        h.engine->preparePipeline();
    } catch (const VulkanLost&) {
        h.lost = true;
        throw;
    }
    return *h.engine;
}

std::string megabytes(VkDeviceSize bytes) { return std::to_string((bytes + (1u << 20) - 1) >> 20) + " MB"; }

}  // namespace

struct GpuTracer::Impl {
    static constexpr double kTarget = 40;            ///< Milisegundos que debe durar cada envío.
    static constexpr uint32_t kMostBlocks = 8192;    ///< 25 MB de resultados.
    static constexpr uint32_t kFirstBlocks = 16;
    static constexpr VkDeviceSize kStaging = VkDeviceSize(16) << 20;

    Engine& engine;
    const VulkanDevice& device = engine.device;
    ImmediateCommands commands{device};
    std::vector<GpuBuffer> buffers;  ///< En el orden de trace.comp; el último es el resultado.
    std::vector<VkDeviceSize> sizes;
    GpuBuffer staging, readback;
    const PixelSample* results = nullptr;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    int width, height;
    uint32_t across, blocks, stride, most, now;

    Impl(const TracerScene& s, bool software) : engine(engineFor(software)), width(s.width), height(s.height) {
        across = uint32_t((width + kBlock - 1) / kBlock);
        blocks = across * uint32_t((height + kBlock - 1) / kBlock);
        most = std::min({blocks, kMostBlocks, engine.context.properties().limits.maxComputeWorkGroupCount[0]});
        now = std::min(most, kFirstBlocks);
        // Bloques salteados por toda la imagen: cada envío tiene trabajo parecido, y no
        // se topa de golpe con la zona difícil. El límite evita desbordar en el shader.
        stride = std::max(1u, uint32_t(double(std::min(blocks, 1u << 18)) * 0.618));
        while (std::gcd(stride, blocks) != 1) ++stride;
        try {
            upload(s);
            prepareResults();
            bind();
            engine.checkMessages();
        } catch (...) {
            shutDown();
            throw;
        }
    }
    ~Impl() { shutDown(); }

    void shutDown() {
        if (pool) device.api.vkDestroyDescriptorPool(device.device, pool, nullptr);
        pool = VK_NULL_HANDLE;
    }

    /// Ejecuta unas órdenes y devuelve los milisegundos que han tardado.
    double run(const std::function<void(VkCommandBuffer)>& record) {
        const std::lock_guard lock(engine.queue);
        const auto start = std::chrono::steady_clock::now();
        try {
            commands.run(record);
        } catch (const VulkanLost&) {
            const std::lock_guard shared(holder().mutex);
            holder().lost = true;
            throw;
        }
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    template <class T>
    void add(const std::vector<T>& data, const char* what, VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) {
        const VkDeviceSize bytes = data.size() * sizeof(T), size = std::max<VkDeviceSize>(bytes, 16);
        reserve(size, what, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        const auto* from = reinterpret_cast<const std::byte*>(data.data());
        for (VkDeviceSize done = 0; done < bytes; done += kStaging) {
            const VkDeviceSize part = std::min(kStaging, bytes - done);
            void* mapped = nullptr;
            checkVulkan(device.api.vkMapMemory(device.device, staging.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "subir la escena");
            std::memcpy(mapped, from + done, size_t(part));
            device.api.vkUnmapMemory(device.device, staging.memory);
            run([&](VkCommandBuffer cmd) {
                const VkBufferCopy region{0, done, part};
                device.api.vkCmdCopyBuffer(cmd, staging.buffer, buffers.back().buffer, 1, &region);
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT;
                device.api.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &ready, 0, nullptr, 0, nullptr);
            });
        }
    }

    void reserve(VkDeviceSize size, const char* what, VkBufferUsageFlags usage) {
        const VkDeviceSize limit = engine.context.properties().limits.maxStorageBufferRange;
        if (size > limit)
            throw VulkanError(std::string("La escena no cabe en la tarjeta gráfica: ") + what + " ocupan " + megabytes(size) +
                              " y el máximo es " + megabytes(limit));
        sizes.push_back(size);
        VkPhysicalDeviceMemoryProperties memory;
        device.api.vkGetPhysicalDeviceMemoryProperties(device.physical, &memory);
        VkDeviceSize room = 0;
        for (uint32_t i = 0; i < memory.memoryHeapCount; ++i)
            if (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) room = std::max(room, memory.memoryHeaps[i].size);
        // Con la memoria llena del todo, el sistema la mueve de un lado a otro y va muy lento.
        const VkDeviceSize total = std::accumulate(sizes.begin(), sizes.end(), VkDeviceSize(0));
        if (total > room / 5 * 4)
            throw VulkanError("La escena no cabe en la memoria de la tarjeta gráfica: necesita más de " + megabytes(total) + " y tiene " + megabytes(room));
        buffers.emplace_back(device, size, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }

    void upload(const TracerScene& s) {
        const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        staging = GpuBuffer(device, kStaging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, host);

        // Los triángulos van en el orden del árbol; `slots` dice dónde ha quedado cada uno.
        std::vector<Bounds> boxes(s.tris.size());
        for (size_t i = 0; i < boxes.size(); ++i)
            for (int v : s.tris[i]) boxes[i].expand(s.positions[size_t(v)]);
        const BoxTree tree(boxes);
        const std::vector<int32_t>& order = tree.order();
        std::vector<int32_t> slots(order.size());
        for (size_t k = 0; k < order.size(); ++k) slots[size_t(order[k])] = int32_t(k);
        std::vector<GpuNode> nodes;
        GpuScene scene = describe(s);
        scene.meshRoot = TreeBuilder(tree, boxes, nodes).build();
        // `balls` ya está en el orden de su árbol, y TreeBuilder espera las cajas en el original.
        boxes.assign(s.balls.size(), {});
        for (size_t k = 0; k < s.balls.size(); ++k) {
            const auto& b = s.balls[k];
            boxes[size_t(s.ballTree.order()[k])] = {b.center - Vec3::Constant(b.radius), b.center + Vec3::Constant(b.radius)};
        }
        scene.ballRoot = TreeBuilder(s.ballTree, boxes, nodes).build();
        add(std::vector<GpuScene>{scene}, "los ajustes", VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        add(nodes, "las cajas del árbol");

        // Los materiales seguidos suelen ser iguales: se guardan una vez.
        std::vector<GpuMaterial> materials{convert(s.groundMaterial)};
        const auto materialOf = [&](const Material& m) {
            const GpuMaterial g = convert(m);
            if (materials.size() == 1 || !(materials.back() == g)) materials.push_back(g);
            return int32_t(materials.size() - 1);
        };
        std::vector<int32_t> ofPrim;
        ofPrim.reserve(s.materials.size());
        for (const Material& m : s.materials) ofPrim.push_back(materialOf(m));
        {
            std::vector<GpuTri> tris(order.size());
            for (size_t k = 0; k < order.size(); ++k) {
                const auto i = size_t(order[k]);
                const Vec3& a = s.positions[size_t(s.tris[i][0])];
                const auto prim = size_t(s.triMaterial[i]);
                tris[k] = {plain(a), ofPrim[prim], plain(s.positions[size_t(s.tris[i][1])] - a), s.lampPdf[i], plain(s.positions[size_t(s.tris[i][2])] - a), int32_t(prim)};
            }
            add(tris, "los triángulos");
        }
        const auto corners = [&](bool wanted, const auto& of) {
            std::vector<Float3> out(wanted ? order.size() * 3 : 0);
            for (size_t k = 0; k < out.size(); ++k) out[k] = plain(of(size_t(order[k / 3]), k % 3));
            return out;
        };
        const bool textured = s.map != nullptr;
        add(corners(true, [&](size_t i, size_t c) { return Vec3(s.corners[3 * i + c]); }), "las normales");
        add(corners(textured, [&](size_t i, size_t c) { return Vec3(s.map->rest(s.tris[i][c])); }), "las texturas de los triángulos");
        add(textured ? projections(s) : std::vector<GpuProjection>(), "las proyecciones de las texturas");
        {
            std::vector<std::array<float, 4>> paint(s.paint.empty() ? 0 : order.size() * 3);
            for (size_t k = 0; k < paint.size(); ++k) {
                const Vec4& p = s.paint[size_t(s.tris[size_t(order[k / 3])][k % 3])];
                paint[k] = {p.x(), p.y(), p.z(), p.w()};
            }
            add(paint, "los colores pintados");
        }
        std::vector<GpuBall> balls;
        balls.reserve(s.balls.size());
        for (const auto& b : s.balls) balls.push_back({plain(b.center), b.radius, materialOf(b.material), {}});
        add(materials, "los materiales");
        add(balls, "las partículas");
        uploadSmoke(s);
        std::vector<GpuLamp> lamps;
        for (size_t i = 0; i < s.lamps.size(); ++i) lamps.push_back({s.lampSums[i], slots[size_t(s.lamps[i])]});
        add(lamps, "las lámparas");
        uploadImages(s);
        add(std::vector<float>(glossTable().begin(), glossTable().end()), "los ajustes");
        staging.reset();
    }

    static GpuMaterial convert(const Material& m) {
        return {plain(m.color), m.roughness, m.metal, m.emission, m.glass, m.bump, m.normalAmount, m.texture, m.roughTexture, m.bumpTexture, m.normalTexture, {}};
    }

    static GpuScene describe(const TracerScene& s) {
        GpuScene out{};
        out.eye = plain(s.eye);
        out.scaleY = s.scaleY;
        out.right = plain(s.right);
        out.focus = s.focus;
        out.up = plain(s.up);
        out.aperture = s.scene.aperture;
        out.forward = plain(s.forward);
        out.reach = s.reach;
        out.sunDirection = plain(s.sunDirection);
        out.sunCosine = s.sunCosine;
        out.sunLight = plain(s.sunLight);
        out.sun = s.scene.sun;
        out.zenith = plain(s.zenith);
        out.lampTotal = s.lampSums.empty() ? 0 : s.lampSums.back();
        out.horizon = plain(s.horizon);
        out.brightness = s.brightness;
        out.width = s.width;
        out.height = s.height;
        out.epsilon = s.epsilon;
        out.groundHeight = s.groundHeight;
        out.lampCount = int32_t(s.lamps.size());
        out.smokeCount = int32_t(s.smokes.size());
        out.ground = s.scene.ground;
        out.transparent = s.transparent;
        out.hasPaint = !s.paint.empty();
        return out;
    }

    /// Lo que TextureMap sabe de cada cara.
    static std::vector<GpuProjection> projections(const TracerScene& s) {
        const auto *u = s.skin.prims.find<Vec3>("uv_u"), *v = s.skin.prims.find<Vec3>("uv_v"), *origin = s.skin.prims.find<Vec3>("uv_origin");
        std::vector<GpuProjection> out(s.materials.size());
        for (size_t f = 0; f < out.size(); ++f) {
            const int kind = u && v && origin ? int((*origin)[f].z()) : 0;
            if (kind != 0) {
                const Vec3& o = (*origin)[f];
                out[f] = {plain((*u)[f]), std::clamp(kind, 1, 3), plain((*v)[f]), s.map->turnLength(f), {o.x(), o.y(), 0, 0}};
                continue;
            }
            // Sin proyección, la imagen se pone de frente: los ejes salen de preguntar por cada uno.
            Float3 sideways{}, upward{};
            for (int k = 0; k < 3; ++k) {
                const Vec2 at = s.map->at(f, Vec3(Vec3::Unit(k)));
                sideways[size_t(k)] = at.x();
                upward[size_t(k)] = at.y();
            }
            out[f] = {sideways, 0, upward, 0, {}};
        }
        return out;
    }

    void uploadSmoke(const TracerScene& s) {
        std::vector<GpuSmoke> smokes;
        std::vector<uint32_t> voxels, busy;
        size_t total = 0;
        for (const Smoke& smoke : s.smokes) total += smoke.volume->density.size();
        // Se mira antes de reservar: un volumen puede ocupar varios gigas.
        if (total * 4 <= engine.context.properties().limits.maxStorageBufferRange) voxels.reserve(total);
        else reserve(total * 4, "el humo y el fuego", 0);
        for (const Smoke& smoke : s.smokes) {
            const Volume& v = *smoke.volume;
            smokes.push_back({plain(smoke.lo), smoke.voxel, plain(smoke.hi), v.densityScale * v.opacity / 65535, plain(smoke.color), 0,
                              {smoke.nx, smoke.ny, smoke.nz}, uint32_t(voxels.size()), {smoke.bx, smoke.by, smoke.bz}, uint32_t(busy.size())});
            for (size_t i = 0; i < v.density.size(); ++i) voxels.push_back(uint32_t(v.density[i]) | uint32_t(v.heat[i]) << 16);
            busy.insert(busy.end(), smoke.busy.begin(), smoke.busy.end());
        }
        add(smokes, "los volúmenes");
        add(voxels, "el humo y el fuego");
        add(busy, "el humo y el fuego");
    }

    void uploadImages(const TracerScene& s) {
        std::vector<GpuPicture> pictures(s.images.size());
        std::vector<uint32_t> texels;
        size_t total = 0;
        for (const auto& image : s.images) total += image ? image->image().rgba.size() / 4 : 0;
        if (total * 4 <= engine.context.properties().limits.maxStorageBufferRange) texels.reserve(total);
        else reserve(total * 4, "las imágenes", 0);
        for (size_t i = 0; i < pictures.size(); ++i) {
            if (!s.images[i]) continue;
            const Image& image = s.images[i]->image();
            pictures[i] = {uint32_t(texels.size()), image.width, image.height, 0};
            const size_t start = texels.size(), count = image.rgba.size() / 4;
            texels.resize(start + count);
            std::memcpy(texels.data() + start, image.rgba.data(), count * 4);
        }
        add(pictures, "las imágenes");
        add(texels, "las imágenes");
    }

    void prepareResults() {
        const VkDeviceSize size = VkDeviceSize(most) * kBlockPixels * sizeof(PixelSample);
        reserve(size, "los resultados", VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        try {
            // Leer de memoria sin caché es muy lento, pero no todas las tarjetas tienen de la otra.
            readback = GpuBuffer(device, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        } catch (const VulkanError&) {
            readback = GpuBuffer(device, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, host);
        }
        void* mapped = nullptr;
        checkVulkan(device.api.vkMapMemory(device.device, readback.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "leer los resultados");
        results = static_cast<const PixelSample*>(mapped);
    }

    void bind() {
        const auto& vk = device.api;
        const std::array<VkDescriptorPoolSize, 2> needs{{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBuffers}}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = 1;
        info.poolSizeCount = uint32_t(needs.size());
        info.pPoolSizes = needs.data();
        checkVulkan(vk.vkCreateDescriptorPool(device.device, &info, nullptr, &pool), "preparar el cálculo");
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool = pool;
        allocation.descriptorSetCount = 1;
        allocation.pSetLayouts = &engine.setLayout;
        checkVulkan(vk.vkAllocateDescriptorSets(device.device, &allocation, &set), "preparar el cálculo");
        std::array<VkDescriptorBufferInfo, kBuffers + 1> places{};
        std::array<VkWriteDescriptorSet, kBuffers + 1> writes{};
        for (uint32_t i = 0; i < writes.size(); ++i) {
            places[i] = {buffers.at(i).buffer, 0, VK_WHOLE_SIZE};
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &places[i];
        }
        vk.vkUpdateDescriptorSets(device.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }

    uint32_t blockAt(uint32_t position) const { return uint32_t(uint64_t(position) * stride % blocks); }

    bool sample(const SampleKey& key, std::vector<PixelSample>& out, const std::stop_token& stop) {
        const auto halves = [](uint64_t v) { return std::array<uint32_t, 2>{uint32_t(v), uint32_t(v >> 32)}; };
        for (uint32_t done = 0; done < blocks;) {
            if (stop.stop_requested()) return false;
            const uint32_t count = std::min(now, blocks - done);
            const GpuBatch batch{blockAt(done), stride, blocks, across, halves(key.dice), halves(key.fixed), {key.x, key.y}};
            const double spent = run([&](VkCommandBuffer cmd) { record(cmd, batch, count); });
            tbb::parallel_for(uint32_t(0), count, [&](uint32_t k) { collect(blockAt(done + k), results + size_t(k) * kBlockPixels, out); });
            done += count;
            now = std::clamp(uint32_t(double(count) * std::clamp(kTarget / std::max(spent, 0.01), 0.1, 4.0)), 1u, most);
        }
        engine.checkMessages();
        return true;
    }

    void collect(uint32_t block, const PixelSample* from, std::vector<PixelSample>& out) const {
        const int x0 = int(block % across) * kBlock, y0 = int(block / across) * kBlock;
        for (int y = y0; y < std::min(y0 + kBlock, height); ++y)
            std::copy_n(from + (y - y0) * kBlock, std::min(kBlock, width - x0), out.begin() + std::ptrdiff_t(size_t(y) * size_t(width) + size_t(x0)));
    }

    void record(VkCommandBuffer cmd, const GpuBatch& batch, uint32_t count) const {
        const auto& vk = device.api;
        vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, engine.pipeline);
        vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, engine.layout, 0, 1, &set, 0, nullptr);
        vk.vkCmdPushConstants(cmd, engine.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(batch), &batch);
        vk.vkCmdDispatch(cmd, count, 1, 1);
        VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        ready.srcQueueFamilyIndex = ready.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ready.buffer = buffers.back().buffer;
        ready.size = VK_WHOLE_SIZE;
        vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &ready, 0, nullptr);
        const VkBufferCopy region{0, 0, VkDeviceSize(count) * kBlockPixels * sizeof(PixelSample)};
        vk.vkCmdCopyBuffer(cmd, buffers.back().buffer, readback.buffer, 1, &region);
        ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        ready.buffer = readback.buffer;
        vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &ready, 0, nullptr);
    }
};

namespace {

/// Lo que solo sabe hacer el procesador. Se dice antes de preparar nada.
const TracerScene& possible(const TracerScene& s) {
    if (s.environment) throw std::runtime_error("La luz de una fotografía de 360° solo se calcula en el procesador");
    for (const Material& m : s.materials) {
        if (m.skin > 0) throw std::runtime_error("La piel solo se calcula en el procesador");
        if (m.hair > 0) throw std::runtime_error("El brillo del pelo solo se calcula en el procesador");
        if (m.texture && s.images[size_t(m.texture)]->hasAlpha()) throw std::runtime_error("Las imágenes con partes transparentes solo se calculan en el procesador");
    }
    return s;
}

}  // namespace

GpuTracer::GpuTracer(const TracerScene& scene, bool software) : impl_(std::make_unique<Impl>(possible(scene), software)) {}
GpuTracer::~GpuTracer() = default;
bool GpuTracer::sample(const SampleKey& key, std::vector<PixelSample>& out, const std::stop_token& stop) { return impl_->sample(key, out, stop); }
std::string GpuTracer::deviceName() const { return impl_->engine.context.properties().deviceName; }

}  // namespace ff
