#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <Windows.h>
#include "app/plugin_library.h"

int main() {
  namespace fs = std::filesystem;
  const auto temp = fs::temp_directory_path();
  const auto workspace = temp / ("MiniVstHostLibraryTest-" +
      std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
  std::error_code ec;
  if (!fs::equivalent(workspace.parent_path(), temp, ec) || ec ||
      workspace.filename().wstring().find(L"MiniVstHostLibraryTest-") != 0)
    return 1;
  const auto first = workspace / "first";
  const auto second = workspace / "second";
  fs::create_directories(first / "Alpha.vst3" / "Contents" / "hidden.vst3", ec);
  fs::create_directories(first / "Disabled.vst3.disabled", ec);
  fs::create_directories(second / "Beta.vst3", ec);
  if (ec) return 2;
  fs::create_directories(first / "Vendor" / "Effects", ec);
  if (ec) return 2;
  {
    std::ofstream loose_module(first / "Vendor" / "Effects" / "Simple.vst3",
                               std::ios::binary);
    std::ofstream bundled_module(first / "Alpha.vst3" / "Contents" /
                                     "hidden.vst3" / "Hidden.vst3",
                                 std::ios::binary);
    if (!loose_module || !bundled_module) return 2;
  }
  const auto linked_bundle = first / "Linked Alpha.vst3";
  fs::create_directory_symlink(first / "Alpha.vst3", linked_bundle, ec);
  const bool has_symlink = !ec;
  ec.clear();
  solo::app::PluginLibrary library;
  if (library.Folders().size() != 1 || library.CanRemoveFolder(0)) return 9;
  library.RemoveFolder(0);
  if (library.Folders().size() != 1) return 10;
  std::string error;
  if (!library.AddFolder(first, error) || !library.AddFolder(second, error))
    return 3;
  if (library.AddFolder(first, error)) return 4;
  const auto same_path = [](const fs::path& left, const fs::path& right) {
    const auto left_text = left.lexically_normal().wstring();
    const auto right_text = right.lexically_normal().wstring();
    return left_text.size() == right_text.size() &&
        CompareStringOrdinal(left_text.data(), static_cast<int>(left_text.size()),
                             right_text.data(), static_cast<int>(right_text.size()),
                             TRUE) == CSTR_EQUAL;
  };
  const auto workspace_prefix = workspace.wstring() + L"\\";
  const auto test_packages = [&](const auto& source) {
    auto result = source.Scan();
    std::erase_if(result, [&](const auto& path) {
      const auto candidate = path.wstring();
      return candidate.size() < workspace_prefix.size() ||
          CompareStringOrdinal(candidate.data(), static_cast<int>(workspace_prefix.size()),
                               workspace_prefix.data(),
                               static_cast<int>(workspace_prefix.size()), TRUE) !=
              CSTR_EQUAL;
    });
    return result;
  };
  const auto packages = test_packages(library);
  if (packages.size() != (has_symlink ? 4U : 3U) ||
      std::none_of(packages.begin(), packages.end(), [](const auto& path) {
        return path.filename() == L"Alpha.vst3";
      }) ||
      std::none_of(packages.begin(), packages.end(), [](const auto& path) {
        return path.filename() == L"Beta.vst3";
      }) ||
      std::none_of(packages.begin(), packages.end(), [&](const auto& path) {
        return same_path(path, first / "Vendor" / "Effects" / "Simple.vst3");
      }) ||
      std::any_of(packages.begin(), packages.end(), [](const auto& path) {
        return path.filename() == L"Hidden.vst3";
      }) ||
      (has_symlink && std::none_of(packages.begin(), packages.end(), [&](const auto& path) {
        return same_path(path, linked_bundle);
      }))) return 5;
  fs::rename(second, workspace / "offline", ec);
  if (ec) return 6;
  solo::app::PluginLibrary reloaded;
  reloaded.SetFolders(library.Folders());
  const auto remaining_packages = has_symlink ? 3U : 2U;
  if (reloaded.Folders().size() != 3 || reloaded.CanRemoveFolder(0) ||
      !reloaded.CanRemoveFolder(1) ||
      test_packages(reloaded).size() != remaining_packages) return 7;
  reloaded.SetFolders({});
  if (reloaded.Folders().size() != 1 || reloaded.CanRemoveFolder(0)) return 11;
  fs::remove_all(workspace, ec);
  return ec ? 8 : 0;
}
