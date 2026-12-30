#pragma once

#include <string>
#include <vector>

namespace solo::audio {

struct AudioDeviceInfo {
  std::string id;
  std::string name;
  bool is_input = false;
  bool is_output = false;
};

class AudioDeviceRegistry final {
 public:
  auto Enumerate(std::string& error) const -> std::vector<AudioDeviceInfo>;
  auto DefaultInputId(std::string& error) const -> std::string;
  auto DefaultOutputId(std::string& error) const -> std::string;
};

}  // namespace solo::audio
