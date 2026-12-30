#include "app/plugin_library.h"
#include "plugin/vst2_module.h"

#include <algorithm>
#include <cwctype>
#include <set>
#include <string>
#include <system_error>

namespace solo::app {
namespace {
const std::filesystem::path kDefaultFolder = LR"(C:\Program Files\Common Files\VST3)";
auto Key(const std::filesystem::path& path) -> std::wstring {
  auto value = path.lexically_normal().wstring();
  std::transform(value.begin(), value.end(), value.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return value;
}
}

PluginLibrary::PluginLibrary() : folders_{kDefaultFolder} {}

auto PluginLibrary::CanRemoveFolder(size_t index) const -> bool {
  return index < folders_.size() && Key(folders_[index]) != Key(kDefaultFolder);
}

void PluginLibrary::SetFolders(std::vector<std::filesystem::path> folders) {
  folders_ = {kDefaultFolder};
  std::set<std::wstring> seen{Key(kDefaultFolder)};
  for (auto& folder : folders) {
    if (folders_.size() >= 64 || !folder.is_absolute()) continue;
    folder = folder.lexically_normal();
    if (seen.insert(Key(folder)).second) folders_.push_back(std::move(folder));
  }
}

auto PluginLibrary::AddFolder(const std::filesystem::path& path,
                              std::string& error) -> bool {
  error.clear();
  if (folders_.size() >= 64) {
    error = "Up to 64 plugin folders can be registered.";
    return false;
  }
  std::error_code ec;
  auto absolute = std::filesystem::absolute(path, ec);
  if (ec || !std::filesystem::is_directory(absolute, ec) || ec) {
    error = "The selected plugin folder is not available.";
    return false;
  }
  auto canonical = std::filesystem::weakly_canonical(absolute, ec);
  if (ec) canonical = absolute.lexically_normal();
  const auto key = Key(canonical);
  for (const auto& current : folders_) {
    if (Key(current) == key) {
      error = "This plugin folder is already registered.";
      return false;
    }
  }
  folders_.push_back(std::move(canonical));
  return true;
}

void PluginLibrary::RemoveFolder(size_t index) {
  if (CanRemoveFolder(index))
    folders_.erase(folders_.begin() + static_cast<std::ptrdiff_t>(index));
}

auto PluginLibrary::IsVst3Package(const std::filesystem::path& path) -> bool {
  auto extension = path.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  std::error_code ec;
  return extension == L".vst3" && std::filesystem::is_directory(path, ec) && !ec;
}

auto PluginLibrary::IsVst3ModuleFile(const std::filesystem::path& path) -> bool {
  auto extension = path.extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  std::error_code ec;
  return extension == L".vst3" && std::filesystem::is_regular_file(path, ec) &&
         !ec;
}

auto PluginLibrary::IsVst2ModuleFile(const std::filesystem::path& path) -> bool {
  return solo::plugin::IsVst2Path(path) &&
      solo::plugin::InspectVst2Module(path) == solo::plugin::Vst2ModuleStatus::kSupported;
}

auto PluginLibrary::Scan() const -> std::vector<std::filesystem::path> {
  std::vector<std::filesystem::path> packages;
  std::set<std::wstring> seen;
  for (const auto& folder : folders_) {
    if (IsVst3Package(folder)) {
      if (seen.insert(Key(folder)).second) packages.push_back(folder);
      continue;
    }
    std::error_code ec;
    auto it = std::filesystem::recursive_directory_iterator(
        folder, std::filesystem::directory_options::skip_permission_denied, ec);
    const auto end = std::filesystem::recursive_directory_iterator{};
    while (it != end && packages.size() < 10000) {
      const auto path = it->path();
      const bool symlink = it->is_symlink(ec);
      if (ec) { ec.clear(); it.increment(ec); continue; }
      if (symlink) {
        it.disable_recursion_pending();
        if (IsVst3Package(path) && seen.insert(Key(path)).second) {
          packages.push_back(path);
        } else if ((IsVst3ModuleFile(path) || IsVst2ModuleFile(path)) && seen.insert(Key(path)).second) {
          packages.push_back(path);
        }
      } else if (IsVst3Package(path)) {
        it.disable_recursion_pending();
        if (seen.insert(Key(path)).second) packages.push_back(path);
      } else if ((IsVst3ModuleFile(path) || IsVst2ModuleFile(path)) && seen.insert(Key(path)).second) {
        packages.push_back(path);
      }
      it.increment(ec);
      if (ec) ec.clear();
    }
  }
  std::sort(packages.begin(), packages.end(),
            [](const auto& a, const auto& b) {
              const auto name_a = Key(a.filename());
              const auto name_b = Key(b.filename());
              return name_a == name_b ? Key(a) < Key(b) : name_a < name_b;
            });
  return packages;
}

}  // namespace solo::app
