#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace solo::audio {

// One producer (ASIO), one consumer (WASAPI). Only the consumer advances read.
// Slow clock correction keeps two independent devices from drifting apart.
class ExternalOutputBuffer final {
 public:
  void Reset(std::size_t capacity, std::size_t target) {
    frames_.assign(capacity, {});
    target_ = std::clamp<std::size_t>(target, 4, capacity / 4);
    read_.store(0);
    write_.store(0);
    overflow_.store(false);
    Recover();
  }
  void Push(const float* left, const float* right, std::size_t count) noexcept {
    if (!left || frames_.empty()) return;
    const auto write = write_.load(std::memory_order_relaxed);
    const auto read = read_.load(std::memory_order_acquire);
    if (count > frames_.size() - static_cast<std::size_t>(write - read)) {
      overflow_.store(true, std::memory_order_release);
      return;
    }
    for (std::size_t i = 0; i < count; ++i) {
      frames_[(write + i) % frames_.size()] = {left[i], right ? right[i] : left[i]};
    }
    write_.store(write + count, std::memory_order_release);
  }
  void Render(float* interleaved, std::size_t count) noexcept {
    std::fill_n(interleaved, count * 2, 0.0F);
    auto read = read_.load(std::memory_order_relaxed);
    const auto write = write_.load(std::memory_order_acquire);
    auto available = static_cast<std::size_t>(write - read);
    if (overflow_.exchange(false, std::memory_order_acq_rel) ||
        available > target_ * 4) {
      read = write - std::min(available, target_);
      read_.store(read, std::memory_order_release);
      available = static_cast<std::size_t>(write - read);
      Recover();
    }
    if (refilling_) {
      if (available < std::max(target_, count + 2)) return;
      refilling_ = false;
    }
    const double desired = std::clamp(
        1.0 + (static_cast<double>(available) - target_) / target_ * 0.002,
        0.995, 1.005);
    ratio_ += (desired - ratio_) *
              (1.0 - std::exp(-static_cast<double>(count) / 12000.0));
    const auto required = static_cast<std::size_t>(
        std::floor(phase_ + ratio_ * count)) + 2;
    if (available < required) {
      // Discard the short tail and refill before playing again, avoiding
      // repeated fragments and rising latency after an underrun.
      read_.store(write, std::memory_order_release);
      Recover();
      return;
    }
    for (std::size_t i = 0; i < count; ++i) {
      const auto offset = static_cast<std::size_t>(phase_);
      const auto& a = frames_[(read + offset) % frames_.size()];
      const auto& b = frames_[(read + offset + 1) % frames_.size()];
      const float fraction = static_cast<float>(phase_ - offset);
      const float gain = std::min(1.0F, static_cast<float>(++fade_) / 64.0F);
      interleaved[i * 2] = (a.left + (b.left - a.left) * fraction) * gain;
      interleaved[i * 2 + 1] = (a.right + (b.right - a.right) * fraction) * gain;
      if (fade_ > 64) fade_ = 64;
      phase_ += ratio_;
    }
    const auto consumed = static_cast<std::uint64_t>(phase_);
    phase_ -= static_cast<double>(consumed);
    read_.store(read + consumed, std::memory_order_release);
  }
 private:
  void Recover() noexcept { refilling_ = true; phase_ = 0; ratio_ = 1; fade_ = 0; }
  struct Frame { float left = 0, right = 0; };
  std::vector<Frame> frames_;
  std::size_t target_ = 4;
  alignas(64) std::atomic<std::uint64_t> read_{0};
  alignas(64) std::atomic<std::uint64_t> write_{0};
  std::atomic<bool> overflow_{false};
  bool refilling_ = true;
  double phase_ = 0, ratio_ = 1;
  unsigned fade_ = 0;
};

}  // namespace solo::audio
