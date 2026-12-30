#pragma once

#include <string>
#include <vector>

namespace solo::audio {

struct AsioDriverInfo {
  // CLSID text is the stable selection key when the SDK exposes it. The
  // driver name remains available as a fallback for older registrations.
  std::string id;
  std::string name;
  bool available = false;
  std::string error;
};

// Enumerates registered ASIO drivers without opening third-party drivers.
// Channel counts and formats are intentionally obtained by AsioBackend only
// for the driver selected by the user.
class AsioDriverRegistry final {
 public:
  auto Enumerate(std::string& error) const -> std::vector<AsioDriverInfo>;
};

}  // namespace solo::audio
