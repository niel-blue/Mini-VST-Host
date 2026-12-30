#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace solo::audio {

// Single-producer/single-consumer queue. The vector is allocated by the
// owner before audio starts; PushBlock and PopBlock never allocate or lock.
class StereoRingBuffer final {
 public:
  explicit StereoRingBuffer(std::size_t capacity)
      : frames_(std::max<std::size_t>(capacity, 1)) {}

  StereoRingBuffer(const StereoRingBuffer&) = delete;
  auto operator=(const StereoRingBuffer&) -> StereoRingBuffer& = delete;

  void PushBlock(const float* left, const float* right,
                 std::size_t count) noexcept {
    if (left == nullptr || count == 0) {
      return;
    }
    const auto write = write_.load(std::memory_order_relaxed);
    const auto read = read_.load(std::memory_order_acquire);
    const auto used = write > read ? std::min(write - read, frames_.size()) : 0;
    if (count > frames_.size() - used) {
      overflow_frames_.fetch_add(count, std::memory_order_relaxed);
      return;
    }
    for (std::size_t index = 0; index < count; ++index) {
      frames_[(write + index) % frames_.size()] = {
          left[index], right != nullptr ? right[index] : left[index]};
    }
    write_.store(write + count, std::memory_order_release);
  }

  auto PopBlock(float* left, float* right, std::size_t count) noexcept
      -> std::size_t {
    if (left == nullptr || count == 0) {
      return 0;
    }
    const auto read = read_.load(std::memory_order_relaxed);
    const auto write = write_.load(std::memory_order_acquire);
    const auto available =
        write > read ? std::min(write - read, frames_.size()) : 0;
    const auto copied = std::min(count, available);
    for (std::size_t index = 0; index < copied; ++index) {
      const auto& frame = frames_[(read + index) % frames_.size()];
      left[index] = frame.first;
      if (right != nullptr) {
        right[index] = frame.second;
      }
    }
    for (std::size_t index = copied; index < count; ++index) {
      left[index] = 0.0F;
      if (right != nullptr) {
        right[index] = 0.0F;
      }
    }
    if (copied != 0) {
      read_.store(read + copied, std::memory_order_release);
    }
    if (copied < count) {
      underrun_frames_.fetch_add(count - copied, std::memory_order_relaxed);
    }
    return copied;
  }

  [[nodiscard]] auto Size() const noexcept -> std::size_t {
    const auto write = write_.load(std::memory_order_acquire);
    const auto read = read_.load(std::memory_order_acquire);
    return write > read ? std::min(write - read, frames_.size()) : 0;
  }

  [[nodiscard]] auto Capacity() const noexcept -> std::size_t {
    return frames_.size();
  }

  [[nodiscard]] auto UnderrunFrames() const noexcept -> std::uint64_t {
    return underrun_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] auto OverflowFrames() const noexcept -> std::uint64_t {
    return overflow_frames_.load(std::memory_order_relaxed);
  }

 private:
  std::vector<std::pair<float, float>> frames_;
  std::atomic<std::size_t> read_ = 0;
  std::atomic<std::size_t> write_ = 0;
  std::atomic<std::uint64_t> underrun_frames_ = 0;
  std::atomic<std::uint64_t> overflow_frames_ = 0;
};

}  // namespace solo::audio
