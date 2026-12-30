#pragma once
#include <cstddef>
#include <memory>
#include <string>

namespace solo::audio {
// Optional shared-mode output. Never calls VST code or blocks the ASIO callback.
class WasapiOutput final {
 public:
  WasapiOutput();
  ~WasapiOutput();
  auto Start(const std::string& device_id, double rate, std::size_t block_frames)
      -> std::string;
  void Stop() noexcept;
  void Push(const float* left, const float* right, std::size_t frames) noexcept;
  auto LastError() const -> std::string;
 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace solo::audio
