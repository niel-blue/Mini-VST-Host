#pragma once

#include <filesystem>
#include <string>

#include "settings/app_settings.h"

namespace solo::settings {

enum class ConfigLoadStatus {
  kLoaded,
  kMissing,
  kInvalid,
};

struct ConfigLoadResult {
  ConfigLoadStatus status = ConfigLoadStatus::kMissing;
  std::string error;

  [[nodiscard]] auto loaded() const noexcept -> bool {
    return status == ConfigLoadStatus::kLoaded;
  }
  [[nodiscard]] auto missing() const noexcept -> bool {
    return status == ConfigLoadStatus::kMissing;
  }
  [[nodiscard]] auto invalid() const noexcept -> bool {
    return status == ConfigLoadStatus::kInvalid;
  }
};

class ConfigStore final {
 public:
  explicit ConfigStore(std::filesystem::path path = {});

  void SetPath(std::filesystem::path path);

  [[nodiscard]] auto Path() const -> const std::filesystem::path& {
    return path_;
  }

  auto Load(AppSettings& settings) const -> ConfigLoadResult;
  auto Save(AppSettings& settings, std::string& error) const -> bool;

 private:
  std::filesystem::path path_;
};

}  // namespace solo::settings
