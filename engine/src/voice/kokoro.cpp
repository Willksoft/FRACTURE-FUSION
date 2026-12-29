#include "voice/kokoro.h"

#include "ff/files.h"
#include "ff/node_type.h"
#include "voice/unpack.h"

#include <onnxruntime_c_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ff::voice {
namespace {

using library::Item;

const std::filesystem::path kPlace = "voz";
constexpr size_t kStyle = 256;  ///< Números que describen una voz: la mitad son timbre y la otra mitad, entonación.

#define FF_KOKORO "https://huggingface.co/onnx-community/Kokoro-82M-v1.0-ONNX-timestamped/resolve/dd4401a9add81ac692d20e240d22ec9dda82cc29/"

Item modelItem() { return {FF_KOKORO "onnx/model_quantized.onnx", "c0c02b3299fd97c34ea92a98e6d41eaa1a739c8f77bf685aac34bd7b34c1132c", kPlace / "kokoro-82m-v1.0-q8.onnx", 92361055}; }

/// Las voces que trae el modelo y que se usan en alguna mezcla.
const std::map<std::string, const char*>& voiceHashes() {
    static const std::map<std::string, const char*> all{
        {"ef_dora", "f66ec66bd295acb18372e37008533a9a3228483ccd294e7538d5d9294ac9a532"},
        {"af_heart", "d583ccff3cdca2f7fae535cb998ac07e9fcb90f09737b9a41fa2734ec44a8f0b"},
        {"if_sara", "409b69248798fcdc2542330c76953d230710f19b057e59cb82fdc3c4cf71265c"},
        {"bf_emma", "669fe0647f9dd04fcab92f1439a40eeb4c8b4ab1f82e4996fe3d918ce4a63b73"},
        {"em_alex", "27809e9eafdcbcfff90a3016c697568676531de2a2c39cee29c96c7bd6b83e95"},
        {"im_nicola", "bc578e510d52a96d6940d46f12e96d7b3df00905dbea075113226d100e6e1ab0"},
        {"am_michael", "1d1f21dd8da39c30705cd4c75d039d265e9bc4a2a93ed09bc9e1b1225eb95ba1"},
        {"am_onyx", "da5d135b424164916d75a68ffb4c2abce3d7d5ccc82dd1ee6cf447ce286145e6"},
        {"em_santa", "ad43b774e1ca24d05c6161297d8aeb770ac3d29bb95daf516727af5f7d543683"},
    };
    return all;
}

Item voiceItem(const std::string& name) { return {FF_KOKORO "voices/" + name + ".bin", voiceHashes().at(name), kPlace / (name + ".bin"), 522240}; }

/// Biblioteca que hace los cálculos: el paquete que publica Microsoft y lo que se saca de él.
struct Runtime {
    Item package;
    Item file;
};
Runtime runtime() {
    const auto of = [](const char* url, const char* hash, int64_t bytes, const char* name, const char* fileHash, int64_t fileBytes) {
        const std::string text = url;
        return Runtime{{url, hash, kPlace / text.substr(text.rfind('/') + 1), bytes}, {{}, fileHash, kPlace / name, fileBytes}};
    };
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return of("https://files.pythonhosted.org/packages/6f/ee/a776ccc71ba54de3739c20c7c815d9695c55db1d08e2b3c621452676c23f/onnxruntime-1.32.0-cp313-cp313-win_amd64.whl",
              "c7f9aa98036ba2a47aa041a4a8c6d0a1f7bfe1bde44c131dcd15ce334f2f148d", 16697937, "onnxruntime.dll", "bf0927ca8efb68ad67f6cad3851641dc78e21a687a3fd959ae262d3252e9fa0a", 22668600);
#elif defined(__APPLE__) && defined(__aarch64__)
    return of("https://files.pythonhosted.org/packages/f1/0c/97eb4ac42266545d7630e8231f8cc969f5c3f144d2ee6cb568ef45f81360/onnxruntime-1.32.0-cp313-cp313-macosx_14_0_arm64.whl",
              "27bf5dad46355a8a435c9c4e1556464d99ca834ea44e0f452909712068b8821b", 22518865, "libonnxruntime.1.32.0.dylib", "fa585fabbea65b823b9a8f7e27d46aee3989d1be7e36b528203d3a1fd613aae7", 35272344);
#elif defined(__APPLE__)
    // La última versión que se publicó para los Mac con procesador Intel.
    return of("https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-osx-x86_64-1.23.2.tgz",
              "d10359e16347b57d9959f7e80a225a5b4a66ed7d7e007274a15cae86836485a6", 11676322, "libonnxruntime.1.23.2.dylib", "8c9c78de65ea3786f987c0d980e9c1b13a3a5fbc6b3e2965ba05b450e6e4c054", 39742608);
#elif defined(__linux__) && defined(__x86_64__)
    return of("https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-linux-x64-1.32.0.tgz",
              "bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503", 13425244, "libonnxruntime.so.1.32.0", "4213d6d8c42ac4754865849cb139d31fc39127db6a326babf90bbc81a6eb52fc", 34824680);
#elif defined(__linux__) && defined(__aarch64__)
    return of("https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-linux-aarch64-1.32.0.tgz",
              "81a46251dd90da4122f4b9ceb4433f836fbc79ee1eddffca7c09033af81a1939", 11167120, "libonnxruntime.so.1.32.0", "fd1db07c49cb1ad11370ef4393a405eef959fa9622fb5b2880f85d025757e719", 27165936);
#else
    return {};
#endif
}

std::vector<Item> dataItems() {
    std::set<std::string> names;
    for (const Recipe& r : recipes())
        for (const auto* part : {&r.timbre, &r.melody})
            for (const auto& [name, amount] : *part) names.insert(name);
    std::vector<Item> items{modelItem()};
    for (const std::string& name : names) items.push_back(voiceItem(name));
    return items;
}

constexpr const char* kLicenses =
    "Lo que hay en esta carpeta se ha descargado para que FRACTURE FUSION pueda hablar.\n\n"
    "kokoro-82m-v1.0-q8.onnx y los archivos .bin: modelo de voz Kokoro-82M, de hexgrad, convertido a ONNX por onnx-community.\n"
    "  https://huggingface.co/hexgrad/Kokoro-82M y https://huggingface.co/onnx-community/Kokoro-82M-v1.0-ONNX-timestamped\n"
    "  Licencia Apache 2.0: https://www.apache.org/licenses/LICENSE-2.0\n\n"
    "onnxruntime: biblioteca ONNX Runtime, (c) Microsoft Corporation.\n"
    "  https://github.com/microsoft/onnxruntime\n"
    "  Licencia MIT: https://github.com/microsoft/onnxruntime/blob/main/LICENSE\n\n"
    "La carpeta «dichas» guarda lo que ya se ha dicho, para no calcularlo otra vez. Se puede borrar.\n";

/// Se queda cargada hasta que el programa termina: sus hilos no se pueden descargar sin peligro.
const OrtApi& api() {
    static const OrtApi* const loaded = [] {
        const auto path = library::folder() / runtime().file.place;
        using Base = const OrtApiBase*(ORT_API_CALL*)();
#ifdef _WIN32
        const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        const auto base = module ? reinterpret_cast<Base>(reinterpret_cast<void*>(GetProcAddress(module, "OrtGetApiBase"))) : nullptr;
#else
        void* module = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        const auto base = module ? reinterpret_cast<Base>(dlsym(module, "OrtGetApiBase")) : nullptr;
#endif
        const OrtApi* found = base ? base()->GetApi(ORT_API_VERSION) : nullptr;
        if (!found) throw std::runtime_error("No se ha podido poner en marcha la voz: este sistema no puede cargar «" + toUtf8(path.filename()) + "»");
        return found;
    }();
    return *loaded;
}

void check(OrtStatus* status) {
    if (!status) return;
    const std::string message = api().GetErrorMessage(status);
    api().ReleaseStatus(status);
    throw std::runtime_error("La voz ha fallado: " + message);
}

}  // namespace

const Recipe& recipeOf(const std::string& id) {
    for (const Recipe& r : recipes())
        if (id == r.id) return r;
    return recipes().front();
}

bool installed() {
    if (runtime().file.place.empty() || !library::have(runtime().file)) return false;
    const auto items = dataItems();
    return std::all_of(items.begin(), items.end(), library::have);
}

int64_t downloadBytes() {
    int64_t total = runtime().file.place.empty() || library::have(runtime().file) ? 0 : runtime().package.bytes;
    for (const Item& item : dataItems())
        if (!library::have(item)) total += item.bytes;
    return total;
}

void install(const std::function<void(double)>& progress, std::stop_token stop) {
    const Runtime r = runtime();
    if (r.file.place.empty()) throw std::runtime_error("La voz todavía no está preparada para este tipo de procesador");
    std::vector<Item> items = dataItems();
    const bool needsRuntime = !library::have(r.file);
    if (needsRuntime) items.insert(items.begin(), r.package);
    library::fetch(items, progress, stop);
    if (needsRuntime) {
        const auto package = library::folder() / r.package.place;
        const std::string bytes = readFile(package);
        std::error_code ignored;
        std::filesystem::remove(package, ignored);
        writeFileSafely(library::folder() / r.file.place, unpackOne(bytes, "/" + toUtf8(r.file.place.filename())));
        if (!library::have(r.file)) throw std::runtime_error("El archivo descargado está dañado");
    }
    writeFileSafely(library::folder() / kPlace / "LICENCIAS.txt", kLicenses);
}

int tokenOf(char32_t c) {
    // Posición de cada sonido en el vocabulario del modelo; solo los que usa el español.
    static const std::map<char32_t, int> all{
        {U';', 1}, {U':', 2}, {U',', 3}, {U'.', 4}, {U'!', 5}, {U'?', 6}, {U'—', 9}, {U'…', 10}, {U' ', 16}, {U'a', 43}, {U'b', 44}, {U'd', 46}, {U'e', 47}, {U'f', 48}, {U'i', 51},
        {U'j', 52}, {U'k', 53}, {U'l', 54}, {U'm', 55}, {U'n', 56}, {U'o', 57}, {U'p', 58}, {U'r', 60}, {U's', 61}, {U't', 62}, {U'u', 63}, {U'w', 65}, {U'x', 66}, {U'β', 75}, {U'ð', 81},
        {U'ɡ', 92}, {U'ɪ', 102}, {U'ʝ', 103}, {U'ŋ', 112}, {U'ɲ', 114}, {U'θ', 119}, {U'ɾ', 125}, {U'ʃ', 131}, {U'ʧ', 133}, {U'ʊ', 135}, {U'ɣ', 139}, {U'ʎ', 143}, {U'ˈ', 156}, {U'ˌ', 157}};
    const auto it = all.find(c);
    return it == all.end() ? -1 : it->second;
}

struct Model::Impl {
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memory = nullptr;
    std::map<std::string, std::vector<float>> voices;
    std::mutex one;

    ~Impl() {
        if (memory) api().ReleaseMemoryInfo(memory);
        if (session) api().ReleaseSession(session);
        if (env) api().ReleaseEnv(env);
    }
    const std::vector<float>& voice(const std::string& name) {
        auto& v = voices[name];
        if (v.empty()) {
            const std::string bytes = readFile(library::folder() / voiceItem(name).place);
            v.resize(bytes.size() / sizeof(float));
            std::memcpy(v.data(), bytes.data(), v.size() * sizeof(float));
        }
        return v;
    }
};

Model::Model() : impl_(std::make_unique<Impl>()) {
    const OrtApi& o = api();
    check(o.CreateEnv(ORT_LOGGING_LEVEL_FATAL, "ffusion", &impl_->env));
    if (OrtStatus* status = o.DisableTelemetryEvents(impl_->env)) o.ReleaseStatus(status);
    OrtSessionOptions* raw = nullptr;
    check(o.CreateSessionOptions(&raw));
    const std::unique_ptr<OrtSessionOptions, void (*)(OrtSessionOptions*)> options(raw, [](OrtSessionOptions* p) { api().ReleaseSessionOptions(p); });
    check(o.SetIntraOpNumThreads(raw, int(std::clamp(std::thread::hardware_concurrency(), 1u, 4u))));
    // Sin esto, los hilos esperan dando vueltas: con el equipo ocupado, cuesta el doble.
    check(o.AddSessionConfigEntry(raw, "session.intra_op.allow_spinning", "0"));
    // Sin guardar memoria para la próxima vez: las frases son cada una de un tamaño.
    check(o.DisableCpuMemArena(raw));
    check(o.DisableMemPattern(raw));
    check(o.CreateSession(impl_->env, (library::folder() / modelItem().place).c_str(), raw, &impl_->session));
    check(o.CreateCpuMemoryInfo(OrtDeviceAllocator, OrtMemTypeDefault, &impl_->memory));
}

Model::~Model() = default;

std::shared_ptr<Model> Model::open() {
    static std::mutex one;
    static std::weak_ptr<Model> last;
    const std::lock_guard lock(one);
    auto model = last.lock();
    if (!model) last = model = std::shared_ptr<Model>(new Model);
    return model;
}

Model::Output Model::say(const std::vector<int64_t>& tokens, const Recipe& recipe, double speed, std::stop_token stop) {
    const OrtApi& o = api();
    std::vector<int64_t> ids{0};
    ids.insert(ids.end(), tokens.begin(), tokens.end());
    ids.push_back(0);
    if (tokens.size() > kMaxTokens) throw std::logic_error("Demasiados sonidos de una vez");

    const std::lock_guard lock(impl_->one);
    std::array<float, kStyle> style{};
    const auto blend = [&](const auto& parts, size_t from, size_t to) {
        float total = 0;
        for (const auto& [name, amount] : parts) total += amount;
        for (const auto& [name, amount] : parts) {
            const auto& v = impl_->voice(name);
            // Cada voz trae un estilo distinto para cada longitud de frase.
            const size_t row = std::min(tokens.size(), v.size() / kStyle - 1) * kStyle;
            for (size_t k = from; k < to; ++k) style[k] += v[row + k] * amount / total;
        }
    };
    blend(recipe.timbre, 0, kStyle / 2);
    blend(recipe.melody, kStyle / 2, kStyle);
    float pace = float(speed);

    struct Values {
        OrtValue* v[5] = {};
        ~Values() {
            for (OrtValue* p : v)
                if (p) api().ReleaseValue(p);
        }
    } values;
    const int64_t idShape[] = {1, int64_t(ids.size())}, styleShape[] = {1, int64_t(kStyle)}, one[] = {1};
    check(o.CreateTensorWithDataAsOrtValue(impl_->memory, ids.data(), ids.size() * sizeof(int64_t), idShape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &values.v[0]));
    check(o.CreateTensorWithDataAsOrtValue(impl_->memory, style.data(), sizeof style, styleShape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &values.v[1]));
    check(o.CreateTensorWithDataAsOrtValue(impl_->memory, &pace, sizeof pace, one, 1, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &values.v[2]));
    OrtRunOptions* rawRun = nullptr;
    check(o.CreateRunOptions(&rawRun));
    const std::unique_ptr<OrtRunOptions, void (*)(OrtRunOptions*)> options(rawRun, [](OrtRunOptions* p) { api().ReleaseRunOptions(p); });
    const std::stop_callback onStop(stop, [&] {
        if (OrtStatus* status = api().RunOptionsSetTerminate(rawRun)) api().ReleaseStatus(status);
    });
    const char* const in[] = {"input_ids", "style", "speed"};
    const char* const out[] = {"waveform", "durations"};
    OrtStatus* status = o.Run(impl_->session, rawRun, in, values.v, 3, out, 2, values.v + 3);
    if (stop.stop_requested()) {
        if (status) o.ReleaseStatus(status);
        throw Cancelled{};
    }
    check(status);

    const auto read = [&](OrtValue* value) {
        OrtTensorTypeAndShapeInfo* shape = nullptr;
        check(o.GetTensorTypeAndShape(value, &shape));
        size_t count = 0;
        OrtStatus* problem = o.GetTensorShapeElementCount(shape, &count);
        o.ReleaseTensorTypeAndShapeInfo(shape);
        check(problem);
        float* data = nullptr;
        check(o.GetTensorMutableData(value, reinterpret_cast<void**>(&data)));
        return std::vector<float>(data, data + count);
    };
    Output result{read(values.v[3]), {}};
    if (std::any_of(result.samples.begin(), result.samples.end(), [](float v) { return !std::isfinite(v); })) throw std::runtime_error("La voz ha fallado en este procesador");
    for (float d : read(values.v[4])) result.durations.push_back(std::max(1, int(std::nearbyint(d))));
    return result;
}

}  // namespace ff::voice
