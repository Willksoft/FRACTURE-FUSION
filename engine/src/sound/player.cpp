#include "ff/player.h"

#include <miniaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>

namespace ff {
namespace {

using Clock = std::chrono::steady_clock;

int64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

}  // namespace

struct Player::Impl {
    Output output;
    Sound sound{48000, 2, {}};
    std::string problem;
    ma_context context{};
    ma_device device{};
    bool hasContext = false, hasDevice = false, running = false;
    double latency = 0;       ///< Segundos entre que se entrega una muestra y se oye.
    double started = 0;       ///< Segundo en el que empezó a sonar.
    mutable double shown = 0;  ///< Para que el reloj no vuelva atrás.
    std::atomic<float> volume{1};
    // Lo escribe el hilo de la tarjeta.
    std::atomic<int64_t> next{0}, stamp{0};

    static void fill(ma_device* device, void* to, const void*, ma_uint32 frames) {
        Impl& p = *static_cast<Impl*>(device->pUserData);
        const auto channels = size_t(p.sound.channels);
        const int64_t at = p.next.load(), count = std::clamp<int64_t>(int64_t(p.sound.frames()) - at, 0, frames);
        auto* out = static_cast<float*>(to);  // llega puesto a cero
        const float gain = p.volume;
        for (size_t i = 0; i < size_t(count) * channels; ++i) out[i] = p.sound.samples[size_t(at) * channels + i] * gain;
        p.stamp = now();
        p.next = at + frames;
    }

    void close() {
        if (hasDevice) ma_device_uninit(&device);
        hasDevice = false;
    }
    bool open() {
        if (hasDevice) return true;
        problem.clear();
        if (!hasContext) {
            const ma_backend silent[] = {ma_backend_null};
            // Sin tarjeta, miniaudio probaría al final una de mentira: mejor decirlo.
            const ma_backend real[] = {ma_backend_wasapi, ma_backend_dsound, ma_backend_winmm, ma_backend_coreaudio, ma_backend_pulseaudio, ma_backend_alsa, ma_backend_jack};
            const bool quiet = output == Output::Nothing;
            hasContext = ma_context_init(quiet ? silent : real, quiet ? 1 : ma_uint32(std::size(real)), nullptr, &context) == MA_SUCCESS;
        }
        if (hasContext) {
            ma_device_config config = ma_device_config_init(ma_device_type_playback);
            config.playback.format = ma_format_f32;
            config.playback.channels = ma_uint32(sound.channels);
            config.sampleRate = ma_uint32(sound.rate);
            config.dataCallback = fill;
            config.pUserData = this;
            hasDevice = ma_device_init(&context, &config, &device) == MA_SUCCESS;
        }
        if (!hasDevice) {
            problem = "No se encuentra ninguna tarjeta de sonido: la animación avanza en silencio";
            return false;
        }
        latency = double(device.playback.internalPeriodSizeInFrames) * device.playback.internalPeriods / std::max(1u, device.playback.internalSampleRate);
        return true;
    }
    void stop() {
        if (running && hasDevice) ma_device_stop(&device);
        running = false;
    }
    double length() const { return sound.seconds(); }
    double heard() const {
        if (!running) return shown;
        const int64_t at = stamp;
        const double elapsed = at == 0 ? 0 : double(now() - at) * 1e-9, given = double(next.load()) / sound.rate;
        const double t = hasDevice ? std::min(given, given - latency + elapsed) : started + elapsed;
        return shown = std::min(length(), std::max(shown, t));
    }
};

Player::Player(Output output) : impl_(std::make_unique<Impl>()) { impl_->output = output; }

Player::~Player() {
    impl_->close();
    if (impl_->hasContext) ma_context_uninit(&impl_->context);
}

void Player::load(Sound sound) {
    pause();
    if (sound.channels < 1 || sound.rate < 1) sound = {48000, 2, {}};
    if (sound.rate != impl_->sound.rate || sound.channels != impl_->sound.channels) impl_->close();
    impl_->sound = std::move(sound);
    seek(impl_->shown);
}

void Player::play() {
    Impl& p = *impl_;
    if (playing()) return;
    pause();
    if (p.shown >= p.length()) return;
    p.next = int64_t(p.shown * p.sound.rate);
    p.started = p.shown;
    p.open();
    p.stamp = p.hasDevice ? 0 : now();
    if (p.hasDevice && ma_device_start(&p.device) != MA_SUCCESS) {
        // La tarjeta ha dejado de estar, como unos auriculares que se quitan.
        p.close();
        p.problem = "La tarjeta de sonido no responde: la animación avanza en silencio";
        p.stamp = now();
    }
    p.running = true;
}

void Player::pause() {
    position();
    impl_->stop();
}

bool Player::playing() const { return impl_->running && impl_->heard() < impl_->length(); }

void Player::seek(double seconds) {
    const bool go = playing();
    impl_->stop();
    impl_->shown = std::clamp(seconds, 0., impl_->length());
    if (go) play();
}

double Player::position() const { return impl_->heard(); }
double Player::seconds() const { return impl_->length(); }
void Player::setVolume(float volume) { impl_->volume = std::clamp(volume, 0.f, 4.f); }
const std::string& Player::problem() const { return impl_->problem; }

}  // namespace ff
