#include "ff/player.h"

// Provisional: lleva el tiempo pero no suena. Lo sustituye el taller de sonido.
namespace ff {

struct Player::Impl {
    Sound sound;
    std::string problem;
    bool playing = false;
    double at = 0;
};
Player::Player(Output) : impl_(std::make_unique<Impl>()) {}
Player::~Player() = default;
void Player::load(Sound sound) { impl_->sound = std::move(sound), impl_->playing = false; }
void Player::play() { impl_->playing = true, impl_->problem = "Esta versión todavía no reproduce sonido"; }
void Player::pause() { impl_->playing = false; }
bool Player::playing() const { return impl_->playing; }
void Player::seek(double seconds) { impl_->at = seconds; }
double Player::position() const { return impl_->at; }
double Player::seconds() const { return impl_->sound.seconds(); }
void Player::setVolume(float) {}
const std::string& Player::problem() const { return impl_->problem; }

}  // namespace ff
