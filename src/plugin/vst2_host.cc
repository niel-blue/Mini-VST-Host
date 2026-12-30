#include "plugin/vst2_host.h"
#include "plugin/vst2_module.h"
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <limits>
#include <utility>
namespace solo::plugin {
namespace {
constexpr std::size_t kMaximumState = 64U * 1024U * 1024U;
thread_local Vst2Host* creating_host = nullptr;
thread_local bool in_process = false;
auto MakeId(std::int32_t value) -> VST3::UID {
  char id[33]{};
  std::snprintf(id, sizeof(id), "565354320000000000000000%08X", static_cast<unsigned>(value));
  return *VST3::UID::fromString(std::string(id));
}
auto ShellId(const VST3::UID& id) -> std::int32_t {
  const auto text = id.toString();
  if (text.size() != 32 || text.substr(0, 24) != "565354320000000000000000") return 0;
  return static_cast<std::int32_t>(std::stoul(text.substr(24), nullptr, 16));
}
auto Text(vst2::Effect* effect, int op) -> std::string {
  char buffer[256]{};
  effect->dispatcher(effect, op, 0, 0, buffer, 0);
  buffer[255] = 0;
  const int count = MultiByteToWideChar(CP_ACP, 0, buffer, -1, nullptr, 0);
  if (count <= 1) return {};
  std::wstring wide(count, 0);
  MultiByteToWideChar(CP_ACP, 0, buffer, -1, wide.data(), count);
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
  std::string utf8(bytes, 0);
  WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, utf8.data(), bytes, nullptr, nullptr);
  utf8.pop_back();
  return utf8;
}
auto Wide(const std::string& value) -> std::wstring {
  const int count = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
  std::wstring text(std::max(1, count), 0);
  MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, text.data(), count);
  text.pop_back(); return text;
}
void Append(std::vector<std::uint8_t>& data, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) data.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
auto Read(const std::vector<std::uint8_t>& data, std::size_t pos) -> std::uint32_t {
  return data[pos] | (static_cast<std::uint32_t>(data[pos+1]) << 8) |
      (static_cast<std::uint32_t>(data[pos+2]) << 16) |
      (static_cast<std::uint32_t>(data[pos+3]) << 24);
}
}
Vst2Host::~Vst2Host() { Close(); }
auto Vst2Host::Dispatch(int op, int index, std::intptr_t value, void* ptr, float opt) const -> std::intptr_t {
  return effect_ && effect_->dispatcher ? effect_->dispatcher(effect_, op, index, value, ptr, opt) : 0;
}
auto Vst2Host::Fail(std::string error) -> bool { error_ = std::move(error); Close(); return false; }
auto Vst2Host::Open(const std::filesystem::path& path, std::int32_t shell_id) -> bool {
  Close(); error_.clear(); warning_.clear();
  switch (InspectVst2Module(path)) {
    case Vst2ModuleStatus::kWrongArchitecture:
      return Fail("This DLL is not a 64-bit (x64) plug-in. 32-bit VST2 DLLs are not supported.");
    case Vst2ModuleStatus::kNotPlugin:
      return Fail("This DLL has no VST2 entry point (VSTPluginMain/main).");
    case Vst2ModuleStatus::kInvalid: return Fail("The VST2 DLL could not be read or is invalid.");
    case Vst2ModuleStatus::kSupported: break;
  }
  path_ = path; shell_id_ = shell_id;
  const auto dir = path.parent_path().wstring();
  const int bytes = WideCharToMultiByte(CP_ACP, 0, dir.c_str(), -1, nullptr, 0, nullptr, nullptr);
  directory_.resize(bytes);
  WideCharToMultiByte(CP_ACP, 0, dir.c_str(), -1, directory_.data(), bytes, nullptr, nullptr);
  static const bool search_enabled = SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) != FALSE;
  if (!search_enabled || !(directory_cookie_ = AddDllDirectory(dir.c_str())))
    return Fail("The VST2 dependency directory could not be configured.");
  module_ = LoadLibraryExW(path.c_str(), nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!module_) {
    const auto code = GetLastError();
    const auto utf8 = path.u8string();
    std::string message = "The VST2 DLL could not be loaded (Windows error " + std::to_string(code) + ").";
    if (code == ERROR_DLL_INIT_FAILED)
      message += "\nWindows rejected DLL initialization before the VST2 entry point ran.";
    else if (code == ERROR_MOD_NOT_FOUND)
      message += "\nThe DLL or one of its dependencies was not found.";
    message += "\n\n" + std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    return Fail(std::move(message));
  }
  auto entry = reinterpret_cast<vst2::Entry>(GetProcAddress(module_, "VSTPluginMain"));
  if (!entry) entry = reinterpret_cast<vst2::Entry>(GetProcAddress(module_, "main"));
  if (!entry) return Fail("The VST2 entry point could not be resolved.");
  const auto previous = creating_host; creating_host = this;
  try { effect_ = entry(&Callback); }
  catch (...) { creating_host = previous; return Fail("The VST2 DLL threw an exception during creation."); }
  creating_host = previous;
  if (!effect_ || effect_->magic != vst2::kMagic || !effect_->dispatcher) {
    effect_ = nullptr;
    return Fail("The DLL did not return a valid VST2 effect.");
  }
  effect_->user = this;
  opened_ = true; Dispatch(0); // effOpen
  Dispatch(10, 0, 0, nullptr, static_cast<float>(sample_rate_));
  Dispatch(11, 0, block_size_);
  name_ = Text(effect_, 45);
  if (name_.empty()) {
    const auto name = path.stem().u8string();
    name_.assign(reinterpret_cast<const char*>(name.data()), name.size());
  }
  class_id_ = MakeId(effect_->uniqueID);
  return true;
}
auto Vst2Host::List(const std::filesystem::path& path, std::string& error) -> std::vector<PluginClassInfo> {
  Vst2Host host;
  if (!host.Open(path, 0)) { error = host.LastError(); return {}; }
  error.clear();
  const auto vendor = Text(host.effect_, 47);
  const auto version = std::to_string(host.Dispatch(49));
  std::vector<PluginClassInfo> result;
  if (host.Dispatch(35) == 10) { // shell container
    for (int i = 0; i < 4096; ++i) {
      char name[256]{};
      const auto id = host.Dispatch(70, 0, 0, name);
      if (!id) break;
      name[255] = 0;
      result.push_back({MakeId(static_cast<std::int32_t>(id)), name, "VST2", vendor, version});
    }
  } else {
    result.push_back({host.class_id_, host.name_, "VST2", vendor, version});
  }
  if (result.empty()) error = "The VST2 shell contains no plug-ins.";
  return result;
}
auto Vst2Host::Load(const std::filesystem::path& path, const std::optional<VST3::UID>& selected,
                    const std::optional<PluginState>& state) -> bool {
  const auto id = selected ? ShellId(*selected) : 0;
  if (selected && MakeId(id) != *selected) return Fail("The saved VST2 identifier is invalid.");
  if (!Open(path, id)) return false;
  if (selected && class_id_ != *selected) return Fail("The VST2 identifier no longer matches this DLL.");
  if (Dispatch(35) == 10) return Fail("Select a plug-in from this VST2 shell first.");
  if (effect_->inputs < 0 || effect_->inputs > 64 || effect_->outputs < 1 || effect_->outputs > 64 ||
      effect_->parameters < 0 || effect_->parameters > 65536 ||
      (!effect_->processReplacing && !effect_->process))
    return Fail("The VST2 audio layout or processing function is not supported.");
  if (state && !state->empty() && !Restore(*state, warning_)) {
    if (warning_.empty()) warning_ = "The saved VST2 settings could not be restored.";
  }
  return true;
}
auto Vst2Host::CaptureState(PluginState& state, std::string& error) const -> bool {
  state = {}; error.clear();
  if (!effect_) { error = "No VST2 plug-in is loaded."; return false; }
  void* chunk = nullptr;
  auto chunkBytes = (effect_->flags & (1 << 5)) ? Dispatch(23, 0, 0, &chunk) : 0;
  std::uint32_t kind = 1; // bank chunk
  if (chunkBytes <= 0 || !chunk) {
    chunk = nullptr; kind = 2;
    chunkBytes = (effect_->flags & (1 << 5)) ? Dispatch(23, 1, 0, &chunk) : 0;
  }
  if (chunkBytes > static_cast<std::intptr_t>(kMaximumState - 24)) {
    error = "The VST2 state exceeds the 64 MiB limit."; return false;
  }
  if (chunkBytes <= 0 || !chunk) {
    kind = 0;
    if (effect_->parameters && !effect_->getParameter) {
      error = "The VST2 plug-in provides neither chunks nor readable parameters."; return false;
    }
  }
  auto& data = state.component;
  const char magic[8] = {'M','V','H','V','S','T','2',0};
  data.assign(magic, magic + 8);
  Append(data, static_cast<std::uint32_t>(effect_->uniqueID));
  Append(data, kind);
  Append(data, static_cast<std::uint32_t>(Dispatch(3)));
  Append(data, static_cast<std::uint32_t>(effect_->parameters));
  if (kind) {
    const auto* bytes = static_cast<const std::uint8_t*>(chunk);
    data.insert(data.end(), bytes, bytes + chunkBytes);
  } else {
    for (int i = 0; i < effect_->parameters; ++i) {
      const auto value = effect_->getParameter(effect_, i);
      if (!std::isfinite(value)) { state = {}; error = "The VST2 parameter is invalid."; return false; }
      std::uint32_t bits = 0; std::memcpy(&bits, &value, 4); Append(data, bits);
    }
  }
  return true;
}
auto Vst2Host::Restore(const PluginState& state, std::string& error) -> bool {
  const auto& data = state.component;
  if (data.size() < 24 || data.size() > kMaximumState ||
      std::memcmp(data.data(), "MVHVST2\0", 8) ||
      Read(data, 8) != static_cast<std::uint32_t>(effect_->uniqueID)) {
    error = "The saved VST2 state has an invalid header or plug-in identifier."; return false;
  }
  const auto kind = Read(data, 12), program = Read(data, 16), count = Read(data, 20);
  if (kind > 2 || (kind == 0 && (count != static_cast<std::uint32_t>(effect_->parameters) ||
      data.size() != 24ULL + count * 4ULL || (count && !effect_->setParameter)))) {
    error = "The saved VST2 state has an invalid format."; return false;
  }
  // Validate all parameter bytes before changing any program/parameter.
  if (!kind) for (std::uint32_t i = 0; i < count; ++i) {
    const auto bits = Read(data, 24 + i * 4); float value = 0; std::memcpy(&value, &bits, 4);
    if (!std::isfinite(value) || value < 0 || value > 1) {
      error = "The saved VST2 parameter is outside its valid range."; return false;
    }
  }
  if (effect_->programs > 0 && program < static_cast<std::uint32_t>(effect_->programs))
    Dispatch(2, 0, program);
  if (kind) {
    if (!(effect_->flags & (1 << 5)) || data.size() == 24) {
      error = "The VST2 plug-in does not accept the saved chunk."; return false;
    }
    // VST2 does not specify a success return for setChunk; do not reject zero.
    Dispatch(24, kind == 2 ? 1 : 0, static_cast<std::intptr_t>(data.size() - 24),
             const_cast<std::uint8_t*>(data.data() + 24));
    // A bank chunk may reset the selected program; restore its index last.
    if (kind == 1 && effect_->programs > 0 && program < static_cast<std::uint32_t>(effect_->programs))
      Dispatch(2, 0, program);
  } else for (std::uint32_t i = 0; i < count; ++i) {
    const auto bits = Read(data, 24 + i * 4); float value = 0; std::memcpy(&value, &bits, 4);
    effect_->setParameter(effect_, i, value);
  }
  return true;
}
auto Vst2Host::Prepare(double rate, std::int32_t frames) -> bool {
  StopProcessing();
  if (!effect_ || rate <= 0 || !std::isfinite(rate) || frames < 1 || frames > 1048576)
    return Fail("The VST2 audio configuration is invalid.");
  sample_rate_ = rate; block_size_ = frames;
  Dispatch(10, 0, 0, nullptr, static_cast<float>(rate)); Dispatch(11, 0, frames);
  if (effect_->inputs < 0 || effect_->inputs > 64 || effect_->outputs < 1 || effect_->outputs > 64)
    return Fail("The VST2 channel count is not supported.");
  input_buffers_.assign(std::max(1, effect_->inputs), std::vector<float>(frames));
  output_buffers_.assign(std::max(2, effect_->outputs), std::vector<float>(frames));
  inputs_.clear(); outputs_.clear();
  for (auto& buffer : input_buffers_) inputs_.push_back(buffer.data());
  for (auto& buffer : output_buffers_) outputs_.push_back(buffer.data());
  time_ = {}; time_.sampleRate = rate; time_.tempo = 120;
  time_rate_.store(rate, std::memory_order_relaxed);
  prepared_ = true; io_changed_.store(false);
  return true;
}
auto Vst2Host::StartProcessing() -> bool {
  if (!effect_ || !prepared_) { error_ = "The VST2 plug-in is not prepared."; return false; }
  if (running_) return true;
  Dispatch(12, 0, 1); Dispatch(71);
  latency_ = effect_->initialDelay; running_ = true; return true;
}
void Vst2Host::StopProcessing() noexcept {
  if (effect_ && running_) { Dispatch(72); Dispatch(12, 0, 0); }
  running_ = false; prepared_ = false;
  inputs_.clear(); outputs_.clear(); input_buffers_.clear(); output_buffers_.clear();
}
auto Vst2Host::Process(const solo::audio::AudioProcessBlock& block) noexcept -> bool {
  const auto silence = [&] {
    if (block.num_samples > 0) {
      if (block.output_left) std::fill_n(block.output_left, block.num_samples, 0.0f);
      if (block.output_right) std::fill_n(block.output_right, block.num_samples, 0.0f);
    }
  };
  if (!running_ || !effect_ || block.num_samples < 1 || block.num_samples > block_size_ ||
      !block.output_left) { silence(); return false; }
  // Keep the device callback alive until the UI thread rebuilds the buffers.
  // A transient I/O-change notification must not permanently stop audio.
  if (io_changed_.load(std::memory_order_acquire) ||
      (effect_->inputs != static_cast<int>(input_buffers_.size()) && effect_->inputs != 0) ||
      (effect_->outputs != static_cast<int>(output_buffers_.size()) && effect_->outputs != 1)) {
    io_changed_.store(true, std::memory_order_release); silence(); return true;
  }
  for (auto& buffer : input_buffers_) std::fill_n(buffer.data(), block.num_samples, 0.0f);
  // Private input copies also protect preceding chain slots from legacy
  // processors that write to their input arrays. Auxiliary channels stay zero.
  if (effect_->inputs > 0 && block.input_left)
    std::copy_n(block.input_left, block.num_samples, inputs_[0]);
  if (effect_->inputs > 1 && (block.input_right || block.input_left))
    std::copy_n(block.input_right ? block.input_right : block.input_left, block.num_samples, inputs_[1]);
  for (auto& buffer : output_buffers_) std::fill_n(buffer.data(), block.num_samples, 0.0f);
  time_.flags = 2; // transport playing; no invented tempo/MIDI support
  const auto previous = in_process; in_process = true;
  try {
    if ((effect_->flags & (1 << 4)) && effect_->processReplacing)
      effect_->processReplacing(effect_, inputs_.data(), outputs_.data(), block.num_samples);
    else if (effect_->process) effect_->process(effect_, inputs_.data(), outputs_.data(), block.num_samples);
    else effect_->processReplacing(effect_, inputs_.data(), outputs_.data(), block.num_samples);
  } catch (...) { in_process = previous; silence(); return false; }
  in_process = previous; time_.samplePos += block.num_samples;
  std::copy_n(outputs_[0], block.num_samples, block.output_left);
  if (block.output_right)
    std::copy_n(outputs_[effect_->outputs == 1 ? 0 : 1], block.num_samples, block.output_right);
  return true;
}
auto Vst2Host::LatencyChanged() const -> bool {
  return running_ && effect_ && (io_changed_.load() || effect_->initialDelay != latency_);
}
void Vst2Host::DrainPendingMessages() {
  if (io_changed_.load(std::memory_order_acquire) && restart_)
    restart_(Steinberg::Vst::kIoChanged);
}
std::intptr_t __cdecl Vst2Host::Callback(vst2::Effect* effect, std::int32_t op, std::int32_t index,
                                       std::intptr_t value, void* ptr, float) {
  auto* host = creating_host ? creating_host : (effect ? static_cast<Vst2Host*>(effect->user) : nullptr);
  if (op == 1) return 2400;
  if (op == 32 || op == 33) {
    if (!ptr) return 0;
    std::strcpy(static_cast<char*>(ptr), op == 32 ? "MiniVstHost" : "Mini VST Host"); return 1;
  }
  if (op == 34) return 100;
  if (op == 37) {
    if (!ptr) return 0;
    const auto* feature = static_cast<const char*>(ptr);
    return !std::strcmp(feature, "sizeWindow") || !std::strcmp(feature, "startStopProcess") ? 1 : 0;
  }
  if (op == 38) return 1; // English
  if (!host) return 0;
  switch (op) {
    case 0: case 14: case 42: case 43: case 44: return 1;
    case 2: return host->shell_id_;
    case 4: return index < 2 ? 0 : 1; // main mono/stereo pins connected
    case 7: {
      if (in_process) return reinterpret_cast<std::intptr_t>(&host->time_);
      // Editors and state restoration also request time information. Use a
      // thread-local stopped snapshot without reading the audio thread's data.
      thread_local vst2::TimeInfo stopped_time;
      stopped_time = {};
      stopped_time.sampleRate = host->time_rate_.load(std::memory_order_relaxed);
      stopped_time.tempo = 120; // fallback only: tempo-valid flag stays unset
      return reinterpret_cast<std::intptr_t>(&stopped_time);
    }
    case 13: host->io_changed_.store(true, std::memory_order_release); return 1;
    case 15:
      if (!host->window_ || index < 1 || index > 16384 || value < 1 || value > 16384) return 0;
      host->resize_width_.store(index); host->resize_height_.store(static_cast<int>(value));
      PostMessageW(host->window_, WM_APP + 1, 0, 0); return 1;
    case 16: return static_cast<std::intptr_t>(host->sample_rate_);
    case 17: return host->block_size_;
    case 22: return 1; // replacing
    case 23: return in_process ? 2 : 1; // realtime / user thread
    case 24: return 1; // automation off
    case 41: return reinterpret_cast<std::intptr_t>(host->directory_.c_str());
    default: return 0;
  }
}
auto Vst2Host::AttachEditor(HWND parent) -> bool {
  if (window_) return true;
  if (!effect_ || !parent) { error_ = "The VST2 editor parent is invalid."; return false; }
  WNDCLASSW klass{};
  klass.hInstance = GetModuleHandleW(nullptr); klass.lpfnWndProc = &WindowProc;
  klass.lpszClassName = L"MiniVstHostVst2View";
  klass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  klass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  if (!RegisterClassW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    error_ = "The VST2 editor window class could not be registered."; return false;
  }
  window_ = CreateWindowExW(0, klass.lpszClassName, L"VST2 Editor",
      WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
      0, 0, size_.cx, size_.cy, parent, nullptr, klass.hInstance, this);
  if (!window_) { error_ = "The VST2 editor host could not be created."; return false; }
  if (effect_->flags & 1) {
    editor_open_ = true; Dispatch(14, 0, 0, window_);
    vst2::EditorRect* rect = nullptr;
    Dispatch(13, 0, 0, &rect);
    if (rect && rect->right > rect->left && rect->bottom > rect->top)
      size_ = {rect->right - rect->left, rect->bottom - rect->top};
  } else {
    // VST2 processors without their own editor still have usable parameters.
    size_ = {440, std::clamp(effect_->parameters * 46 + 12, 80, 360)};
    SetWindowLongPtrW(window_, GWL_STYLE, GetWindowLongPtrW(window_, GWL_STYLE) | WS_VSCROLL);
    for (int i = 0; i < std::min(16, effect_->parameters); ++i) {
      char name[256]{}; Dispatch(8, i, 0, name); name[255] = 0;
      std::string label = name[0] ? name : ("Parameter " + std::to_string(i + 1));
      const auto wide = Wide(label);
      labels_.push_back(CreateWindowExW(0, L"STATIC", wide.c_str(), WS_CHILD | WS_VISIBLE,
          12, 0, 410, 18, window_, nullptr, klass.hInstance, nullptr));
      sliders_.push_back(CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ,
          12, 0, 410, 24, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(i + 1)), klass.hInstance, nullptr));
      SendMessageW(sliders_.back(), TBM_SETRANGE, TRUE, MAKELPARAM(0, 1000));
      SendMessageW(labels_.back(), WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    }
    if (effect_->parameters == 0)
      CreateWindowExW(0, L"STATIC", L"This plug-in has no editable parameters.", WS_CHILD | WS_VISIBLE,
          12, 12, 410, 22, window_, nullptr, klass.hInstance, nullptr);
    UpdateParameterLabels(); LayoutParameters();
  }
  SetWindowPos(window_, nullptr, 0, 0, size_.cx, size_.cy, SWP_NOZORDER | SWP_NOACTIVATE);
  SetTimer(window_, 1, 50, nullptr); return true;
}
void Vst2Host::UpdateParameterLabels() {
  if (!effect_ || !effect_->getParameter) return;
  for (std::size_t i = 0; i < sliders_.size(); ++i) {
    const int parameter = GetDlgCtrlID(sliders_[i]) - 1;
    if (parameter < 0 || parameter >= effect_->parameters) continue;
    const auto value = effect_->getParameter(effect_, parameter);
    if (std::isfinite(value) && GetCapture() != sliders_[i])
      SendMessageW(sliders_[i], TBM_SETPOS, TRUE, static_cast<LPARAM>(std::clamp(value, 0.0f, 1.0f) * 1000));
  }
}
void Vst2Host::LayoutParameters() {
  if (editor_open_ || !effect_) return;
  RECT client{}; GetClientRect(window_, &client);
  SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
  info.nMax = std::max(0, effect_->parameters * 46 + 12 - 1);
  info.nPage = static_cast<UINT>(std::max<LONG>(0, client.bottom));
  scroll_ = std::clamp(scroll_, 0, std::max(0, info.nMax + 1 - static_cast<int>(info.nPage)));
  info.nPos = scroll_; SetScrollInfo(window_, SB_VERT, &info, TRUE);
  for (std::size_t i = 0; i < sliders_.size(); ++i) {
    const int parameter = scroll_ / 46 + static_cast<int>(i);
    const bool visible = parameter < effect_->parameters;
    ShowWindow(labels_[i], visible ? SW_SHOW : SW_HIDE); ShowWindow(sliders_[i], visible ? SW_SHOW : SW_HIDE);
    if (!visible) continue;
    SetWindowLongPtrW(sliders_[i], GWLP_ID, parameter + 1);
    char name[256]{}; Dispatch(8, parameter, 0, name); name[255] = 0;
    const auto text = Wide(name[0] ? std::string(name) : "Parameter " + std::to_string(parameter + 1));
    SetWindowTextW(labels_[i], text.c_str());
    const int y = 8 + static_cast<int>(i) * 46 - scroll_ % 46;
    SetWindowPos(labels_[i], nullptr, 12, y, client.right - 24, 18, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(sliders_[i], nullptr, 12, y + 18, client.right - 24, 24, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  UpdateParameterLabels();
}
LRESULT CALLBACK Vst2Host::WindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
  auto* host = reinterpret_cast<Vst2Host*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    host = static_cast<Vst2Host*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host)); host->window_ = window;
  }
  if (host) {
    if (message == WM_TIMER && IsWindowVisible(window)) {
      if (host->editor_open_) host->Dispatch(19); else host->UpdateParameterLabels(); return 0;
    }
    if (message == WM_APP + 1) {
      const auto width = host->resize_width_.exchange(0), height = host->resize_height_.exchange(0);
      if (width > 0 && height > 0) {
        host->size_ = {width, height};
        SetWindowPos(window, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        PostMessageW(GetParent(window), WM_APP + 3, 0, 0);
      } return 0;
    }
    if (message == WM_SIZE && !host->editor_open_) { host->LayoutParameters(); return 0; }
    if (message == WM_HSCROLL && lp && host->effect_ && host->effect_->setParameter) {
      const auto index = GetDlgCtrlID(reinterpret_cast<HWND>(lp)) - 1;
      if (index >= 0 && index < host->effect_->parameters) {
        const auto position = SendMessageW(reinterpret_cast<HWND>(lp), TBM_GETPOS, 0, 0);
        host->effect_->setParameter(host->effect_, index, static_cast<float>(position) / 1000.0f);
      } return 0;
    }
    if (message == WM_VSCROLL || message == WM_MOUSEWHEEL) {
      if (message == WM_MOUSEWHEEL) host->scroll_ -= GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * 46;
      else {
        SCROLLINFO info{sizeof(info), SIF_TRACKPOS | SIF_PAGE}; GetScrollInfo(window, SB_VERT, &info);
        switch (LOWORD(wp)) {
          case SB_LINEUP: host->scroll_ -= 46; break;
          case SB_LINEDOWN: host->scroll_ += 46; break;
          case SB_PAGEUP: host->scroll_ -= info.nPage; break;
          case SB_PAGEDOWN: host->scroll_ += info.nPage; break;
          case SB_THUMBTRACK: host->scroll_ = info.nTrackPos; break;
        }
      }
      host->LayoutParameters(); return 0;
    }
  }
  return DefWindowProcW(window, message, wp, lp);
}
void Vst2Host::Close() {
  StopProcessing();
  if (window_) KillTimer(window_, 1);
  if (editor_open_) { Dispatch(15); editor_open_ = false; }
  if (window_) { DestroyWindow(window_); window_ = nullptr; }
  labels_.clear(); sliders_.clear();
  if (effect_ && opened_) Dispatch(1);
  effect_ = nullptr; opened_ = false;
  if (module_) { FreeLibrary(module_); module_ = nullptr; }
  if (directory_cookie_) { RemoveDllDirectory(directory_cookie_); directory_cookie_ = nullptr; }
  io_changed_.store(false); size_ = {440, 260}; scroll_ = 0;
}
}