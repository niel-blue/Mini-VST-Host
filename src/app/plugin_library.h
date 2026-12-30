#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace solo::app {

class PluginLibrary final {
 public:
  PluginLibrary();
  [[nodiscard]] auto CanRemoveFolder(size_t index) const -> bool;
  void SetFolders(std::vector<std::filesystem::path> folders);
  auto AddFolder(const std::filesystem::path& path, std::string& error) -> bool;
  void RemoveFolder(size_t index);
  [[nodiscard]] auto Folders() const -> const std::vector<std::filesystem::path>& {
    return folders_;
  }
  [[nodiscard]] auto Scan() const -> std::vector<std::filesystem::path>;
  static auto IsVst3Package(const std::filesystem::path& path) -> bool;
  static auto IsVst2ModuleFile(const std::filesystem::path& path) -> bool;
  static auto IsVst3ModuleFile(const std::filesystem::path& path) -> bool;

 private:
  std::vector<std::filesystem::path> folders_;
};

}  // namespace solo::app
