#include "plugin/plugin_host.h"
#include "plugin/vst2_host.h"
#include "plugin/vst2_module.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/connectionproxy.h"

namespace solo::plugin {

namespace {

constexpr std::size_t kMaximumPluginStateBytes = 64U * 1024U * 1024U;

auto CopyMemoryStream(const Steinberg::MemoryStream& stream,
                      std::vector<std::uint8_t>& destination,
                      std::string& error) -> bool {
  const auto size = stream.getSize();
  if (size < 0 || static_cast<std::uint64_t>(size) >
                     kMaximumPluginStateBytes) {
    error = "The VST3 state is larger than the supported 64 MiB limit.";
    return false;
  }
  destination.clear();
  if (size == 0) {
    return true;
  }
  const auto* data = stream.getData();
  if (data == nullptr) {
    error = "The VST3 state stream returned no data.";
    return false;
  }
  const auto byte_count = static_cast<std::size_t>(size);
  destination.assign(reinterpret_cast<const std::uint8_t*>(data),
                     reinterpret_cast<const std::uint8_t*>(data) + byte_count);
  return true;
}

auto MakeMemoryStream(const std::vector<std::uint8_t>& data,
                      std::string& error)
    -> std::unique_ptr<Steinberg::MemoryStream> {
  if (data.size() > kMaximumPluginStateBytes ||
      data.size() > static_cast<std::size_t>(std::numeric_limits<Steinberg::TSize>::max())) {
    error = "The saved VST3 state is larger than the supported 64 MiB limit.";
    return nullptr;
  }
  if (data.empty()) {
    return std::make_unique<Steinberg::MemoryStream>();
  }
  return std::make_unique<Steinberg::MemoryStream>(
      const_cast<std::uint8_t*>(data.data()),
      static_cast<Steinberg::TSize>(data.size()));
}

// VST3's stock ConnectionProxy intentionally drops notifications arriving
// from a non-UI thread.  Beatrice sends level and recording messages from its
// realtime processor, so keep a fixed-size reference queue and deliver them
// on the thread that created the proxy.  The queue has no allocation on the
// audio path; overflow drops the oldest update rather than blocking audio.
class QueuedConnectionProxy final
    : public Steinberg::Vst::ConnectionProxy {
 public:
  QueuedConnectionProxy(Steinberg::Vst::IConnectionPoint* source,
                        std::function<void()> dispatch)
      : ConnectionProxy(source), dispatch_(std::move(dispatch)),
        owner_thread_id_(GetCurrentThreadId()) {}

  Steinberg::tresult PLUGIN_API notify(
      Steinberg::Vst::IMessage* message) override {
    if (message == nullptr) {
      return Steinberg::kInvalidArgument;
    }
    if (GetCurrentThreadId() == owner_thread_id_) {
      return ConnectionProxy::notify(message);
    }

    const auto write = write_index_.load(std::memory_order_relaxed);
    const auto next = (write + 1U) % kQueueCapacity;
    if (next == read_index_.load(std::memory_order_acquire)) {
      dropped_messages_.fetch_add(1, std::memory_order_relaxed);
      return Steinberg::kResultFalse;
    }
    messages_[write] = Steinberg::IPtr<Steinberg::Vst::IMessage>(message);
    write_index_.store(next, std::memory_order_release);
    if (dispatch_) {
      dispatch_();
    }
    return Steinberg::kResultTrue;
  }

  void Drain() {
    if (GetCurrentThreadId() != owner_thread_id_) {
      return;
    }
    auto read = read_index_.load(std::memory_order_relaxed);
    const auto write = write_index_.load(std::memory_order_acquire);
    while (read != write) {
      auto message = std::move(messages_[read]);
      read = (read + 1U) % kQueueCapacity;
      if (message && dstConnection) {
        static_cast<void>(dstConnection->notify(message.get()));
      }
    }
    read_index_.store(read, std::memory_order_release);
  }

  void Clear() {
    if (GetCurrentThreadId() != owner_thread_id_) {
      return;
    }
    auto read = read_index_.load(std::memory_order_relaxed);
    const auto write = write_index_.load(std::memory_order_acquire);
    while (read != write) {
      messages_[read].reset();
      read = (read + 1U) % kQueueCapacity;
    }
    read_index_.store(read, std::memory_order_release);
  }

 private:
  static constexpr std::size_t kQueueCapacity = 256;
  std::function<void()> dispatch_;
  const DWORD owner_thread_id_;
  std::array<Steinberg::IPtr<Steinberg::Vst::IMessage>, kQueueCapacity>
      messages_;
  std::atomic<std::size_t> read_index_ = 0;
  std::atomic<std::size_t> write_index_ = 0;
  std::atomic<std::uint64_t> dropped_messages_ = 0;
};

auto ResolvePluginDependencyDirectory(const std::filesystem::path& plugin_path)
    -> std::optional<std::filesystem::path> {
  std::error_code error;
  auto directory = plugin_path / L"Contents" / L"x86_64-win";
  if (std::filesystem::is_directory(directory, error) && !error) {
    return directory;
  }
  error.clear();
  if (std::filesystem::is_directory(plugin_path, error) && !error) {
    return plugin_path;
  }
  error.clear();
  if (std::filesystem::is_regular_file(plugin_path, error) && !error) {
    return plugin_path.parent_path();
  }
  return std::nullopt;
}

auto EnsurePluginDirectoriesEnabled() -> bool {
  static const bool enabled =
      SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) != FALSE;
  return enabled;
}

}  // namespace

PluginHost::PluginHost() : parameter_changes_(32), parameter_transfer_(256) {
  context_.SetEditCallback([this](const Steinberg::Vst::ParamID id,
                                  const Steinberg::Vst::ParamValue value) {
    parameter_transfer_.addChange(id, value, 0);
  });
}

PluginHost::~PluginHost() { Close(); }

auto PluginHost::SetPluginDllDirectory(
    const std::filesystem::path& plugin_path) -> bool {
  RestorePluginDllDirectory();
  const auto directory = ResolvePluginDependencyDirectory(plugin_path);
  if (!directory) return false;
  if (!EnsurePluginDirectoriesEnabled()) return false;
  plugin_dll_directory_cookie_ = AddDllDirectory(directory->c_str());
  return plugin_dll_directory_cookie_ != nullptr;
}

void PluginHost::RestorePluginDllDirectory() noexcept {
  if (plugin_dll_directory_cookie_) {
    RemoveDllDirectory(plugin_dll_directory_cookie_);
    plugin_dll_directory_cookie_ = nullptr;
  }
}

auto PluginHost::IsSupportedClass(const VST3::Hosting::ClassInfo& info) -> bool {
  // Most VST3 processors use the legacy "Audio Module Class" category.  The
  // SDK also defines the more descriptive Fx and Instrument categories.  A
  // host must not assume that every useful processor is an effect: synths and
  // samplers are valid VST3 audio processors too.
  const auto& category = info.category();
  return category == kVstAudioEffectClass ||
         category == Steinberg::Vst::PlugType::kFx ||
         category.rfind("Fx|", 0) == 0 ||
         category == Steinberg::Vst::PlugType::kInstrument ||
         category.rfind("Instrument|", 0) == 0;
}

auto IsAudioProcessorClass(const VST3::Hosting::PluginFactory& factory,
                          const VST3::Hosting::ClassInfo& info) -> bool {
  // A VST3 vendor may register an audio processor with a custom category
  // (for example, a media player or DAW utility).  Category strings are only
  // metadata, so probe the actual component interface before excluding it.
  auto component = factory.createInstance<Steinberg::Vst::IComponent>(info.ID());
  if (!component) {
    return false;
  }
  return static_cast<bool>(
      Steinberg::FUnknownPtr<Steinberg::Vst::IAudioProcessor>(component));
}

auto PluginHost::ListAudioPlugins(const std::filesystem::path& path,
                                  std::string& error)
    -> std::vector<PluginClassInfo> {
  error.clear();
  if (IsVst2Path(path)) return Vst2Host::List(path, error);
  const auto directory = ResolvePluginDependencyDirectory(path);
  if (!directory || !EnsurePluginDirectoriesEnabled()) {
    error = "The VST3 dependency DLL directory could not be configured.";
    return {};
  }
  const auto cookie = AddDllDirectory(directory->c_str());
  if (!cookie) { error = "The VST3 DLL directory could not be added."; return {}; }
  const auto utf8_path = path.u8string();
  const auto module_path = std::string(
      reinterpret_cast<const char*>(utf8_path.data()), utf8_path.size());
  std::string module_error;
  auto module = VST3::Hosting::Module::create(module_path, module_error);
  if (!module) {
    RemoveDllDirectory(cookie);
    error = module_error.empty() ? "The VST3 module could not be loaded."
                                 : std::move(module_error);
    return {};
  }
  const auto& factory = module->getFactory();
  factory.setHostContext(&context_.Application());
  std::vector<PluginClassInfo> result;
  for (const auto& info : factory.classInfos()) {
    if (!IsSupportedClass(info) && !IsAudioProcessorClass(factory, info)) {
      continue;
    }
    result.push_back({.class_id = info.ID(),
                      .name = info.name(),
                      .category = info.category(),
                      .vendor = info.vendor(),
                      .version = info.version()});
  }
  // FreeLibrary must run while the bundle's dependency directory is still
  // active.  Restore the process setting only after the module is released.
  module.reset();
  RemoveDllDirectory(cookie);
  if (result.empty()) {
    error = "The VST3 module contains no supported audio processor class.";
  }
  return result;
}

auto PluginHost::Load(const std::filesystem::path& path,
                      const std::optional<VST3::UID>& selected_class,
                      HWND editor_parent,
                      const std::optional<PluginState>& persisted_state,
                      const bool attach_editor)
    -> bool {
  Close();
  last_error_.clear();
  state_warning_.clear();
  if (IsVst2Path(path)) {
    vst2_ = std::make_unique<Vst2Host>();
    vst2_->SetRestartCallback(restart_callback_);
    if (!vst2_->Load(path, selected_class, persisted_state)) return Fail(vst2_->LastError());
    plugin_path_ = path; plugin_name_ = vst2_->Name(); class_id_ = vst2_->ClassId();
    state_warning_ = vst2_->StateWarning();
    input_channels_ = std::min(2, vst2_->Inputs()); output_channels_ = std::min(2, vst2_->Outputs());
    if (attach_editor && !AttachEditor(editor_parent)) return Fail(last_error_);
    return true;
  }
  if (path.empty() || (attach_editor && editor_parent == nullptr)) {
    return Fail("The VST3 path or editor parent window is invalid.");
  }
  if (!SetPluginDllDirectory(path)) {
    return Fail("The VST3 dependency DLL directory could not be configured.");
  }
  const auto utf8_path = path.u8string();
  const auto module_path = std::string(
      reinterpret_cast<const char*>(utf8_path.data()), utf8_path.size());
  std::string module_error;
  module_ = VST3::Hosting::Module::create(module_path, module_error);
  if (!module_) {
    return Fail(module_error.empty() ? "The VST3 module could not be loaded."
                                    : std::move(module_error));
  }

  const auto& factory = module_->getFactory();
  factory.setHostContext(&context_.Application());
  const auto classes = factory.classInfos();
  const VST3::Hosting::ClassInfo* candidate = nullptr;
  auto processor_count = 0;
  for (const auto& info : classes) {
    if (!IsSupportedClass(info) && !IsAudioProcessorClass(factory, info)) {
      continue;
    }
    ++processor_count;
    if (!selected_class.has_value() || info.ID() == *selected_class) {
      if (candidate == nullptr) {
        candidate = &info;
      }
    }
  }
  if (candidate == nullptr) {
    return Fail(selected_class.has_value()
                    ? "The selected VST3 processor class was not found."
                    : "The VST3 module contains no supported audio processor class.");
  }
  if (processor_count > 1 && !selected_class.has_value()) {
    return Fail("The VST3 package contains multiple processor classes; select a class first.");
  }
  plugin_name_ = candidate->name();
  plugin_path_ = path;
  class_id_ = candidate->ID();

  component_ = factory.createInstance<Steinberg::Vst::IComponent>(candidate->ID());
  if (!component_) {
    return Fail("The VST3 processor component could not be created.");
  }
  auto component_base = Steinberg::FUnknownPtr<Steinberg::IPluginBase>(component_);
  if (!component_base || component_base->initialize(&context_.Application()) !=
                             Steinberg::kResultOk) {
    return Fail("The VST3 processor component could not be initialized.");
  }
  processor_ = Steinberg::FUnknownPtr<Steinberg::Vst::IAudioProcessor>(component_);
  if (!processor_) {
    return Fail("The selected VST3 class is not an audio processor.");
  }

  void* single_component_controller = nullptr;
  if (component_->queryInterface(Steinberg::Vst::IEditController::iid,
                                 &single_component_controller) ==
      Steinberg::kResultTrue) {
    controller_ = Steinberg::IPtr<Steinberg::Vst::IEditController>::adopt(
        static_cast<Steinberg::Vst::IEditController*>(
            single_component_controller));
    controller_is_component_ = true;
  } else {
    Steinberg::TUID controller_id{};
    if (component_->getControllerClassId(controller_id) != Steinberg::kResultTrue) {
      return Fail("The VST3 processor has no edit controller.");
    }
    controller_ = factory.createInstance<Steinberg::Vst::IEditController>(
        VST3::UID(controller_id));
    if (!controller_) {
      return Fail("The VST3 edit controller could not be created.");
    }
    auto controller_base =
        Steinberg::FUnknownPtr<Steinberg::IPluginBase>(controller_);
    if (!controller_base ||
        controller_base->initialize(&context_.Application()) !=
            Steinberg::kResultOk) {
      return Fail("The VST3 edit controller could not be initialized.");
    }
    if (!ConnectComponents()) {
      return Fail("The VST3 component and controller could not be connected.");
    }
  }
  if (controller_->setComponentHandler(&context_.Handler()) !=
      Steinberg::kResultTrue) {
    return Fail("The VST3 edit controller rejected the host handler.");
  }
  if (persisted_state.has_value() && !persisted_state->empty()) {
    std::string state_error;
    if (!RestoreState(*persisted_state, state_error)) {
      state_warning_ = state_error.empty()
                           ? "The saved VST3 state could not be restored."
                           : std::move(state_error);
    }
  }
  if (!InspectAudioBuses()) {
    return false;
  }
  if (!attach_editor) return true;
  if (!AttachEditor(editor_parent)) return Fail(last_error_);
  return true;
}

auto PluginHost::ViewHostWindow() const -> HWND {
  return vst2_ ? vst2_->Window() : view_host_.Window();
}
auto PluginHost::ViewPreferredSize() const -> SIZE {
  return vst2_ ? vst2_->PreferredSize() : view_host_.PreferredSize();
}
auto PluginHost::ViewCanResize() const noexcept -> bool {
  return !vst2_ && view_host_.CanResize();
}
auto PluginHost::AttachEditor(HWND parent) -> bool {
  if (vst2_) {
    if (vst2_->AttachEditor(parent)) return true;
    last_error_ = vst2_->LastError(); return false;
  }
  if (view_host_.Window()) return true;
  if (!controller_ || !parent) {
    last_error_ = "The VST3 editor is not ready.";
    return false;
  }
  auto* const view = controller_->createView(Steinberg::Vst::ViewType::kEditor);
  if (!view) {
    last_error_ = "The VST3 processor does not provide an editor view.";
    return false;
  }
  if (!view_host_.Attach(view, parent)) {
    last_error_ = view_host_.LastError().empty()
        ? "The VST3 editor view could not be attached." : view_host_.LastError();
    return false;
  }
  return true;
}
void PluginHost::Close() {
  StopProcessing();
  vst2_.reset();
  // The view must be detached before controller/component teardown.
  view_host_.Detach();
  if (controller_) {
    controller_->setComponentHandler(nullptr);
  }
  DisconnectComponents();
  TerminateInstances();
  processor_ = nullptr;
  component_ = nullptr;
  controller_ = nullptr;
  controller_is_component_ = false;
  module_.reset();
  RestorePluginDllDirectory();
  plugin_path_.clear();
  plugin_name_.clear();
  class_id_ = VST3::UID{};
  state_warning_.clear();
  input_channels_ = 0;
  output_channels_ = 0;
}

auto PluginHost::CaptureState(PluginState& state, std::string& error) const
    -> bool {
  error.clear();
  state = {};
  if (vst2_) return vst2_->CaptureState(state, error);
  if (!component_ || !controller_) {
    error = "The VST3 processor is not loaded.";
    return false;
  }

  Steinberg::MemoryStream component_stream;
  const auto component_result = component_->getState(&component_stream);
  if (component_result == Steinberg::kNotImplemented) {
    // Some simple processors expose only controller state.  Keep the empty
    // component section and still preserve whatever the controller provides.
  } else if (component_result != Steinberg::kResultTrue) {
    error = "The VST3 component rejected state capture.";
    return false;
  } else if (!CopyMemoryStream(component_stream, state.component, error)) {
    return false;
  }

  Steinberg::MemoryStream controller_stream;
  const auto controller_result = controller_->getState(&controller_stream);
  if (controller_result == Steinberg::kNotImplemented) {
    return true;
  }
  if (controller_result != Steinberg::kResultTrue) {
    error = "The VST3 controller rejected state capture.";
    return false;
  }
  return CopyMemoryStream(controller_stream, state.controller, error);
}

auto PluginHost::RestoreState(const PluginState& state, std::string& error)
    -> bool {
  error.clear();
  if (!component_ || !controller_) {
    error = "The VST3 processor is not loaded.";
    return false;
  }
  if (!state.component.empty()) {
    auto component_stream = MakeMemoryStream(state.component, error);
    if (!component_stream ||
        component_->setState(component_stream.get()) != Steinberg::kResultTrue) {
      if (error.empty()) {
        error = "The VST3 component rejected the saved state.";
      }
      return false;
    }
    auto controller_component_stream = MakeMemoryStream(state.component, error);
    if (!controller_component_stream ||
        controller_->setComponentState(controller_component_stream.get()) !=
            Steinberg::kResultTrue) {
      if (error.empty()) {
        error = "The VST3 controller rejected the component state.";
      }
      return false;
    }
  }
  if (!state.controller.empty()) {
    auto controller_stream = MakeMemoryStream(state.controller, error);
    if (!controller_stream ||
        controller_->setState(controller_stream.get()) != Steinberg::kResultTrue) {
      if (error.empty()) {
        error = "The VST3 controller rejected the saved controller state.";
      }
      return false;
    }
  }
  return true;
}

auto PluginHost::Prepare(const double sample_rate,
                         const Steinberg::int32 max_block_size) -> bool {
  if (vst2_) {
    if (vst2_->Prepare(sample_rate, max_block_size)) return true;
    last_error_ = vst2_->LastError(); return false;
  }
  if (!processor_ || !component_ || sample_rate <= 0.0 || max_block_size <= 0 ||
      output_channels_ < 1) {
    return Fail("The VST3 processor is not ready for audio preparation.");
  }

  StopProcessing();
  // This host routes only the main stereo/mono buses. Explicitly deactivate
  // Re-read bus layouts after deactivation; a plug-in can change them at runtime.
  if (!InspectAudioBuses()) return false;
  // every other bus instead of inheriting a plug-in's default activation.
  for (const auto direction : {Steinberg::Vst::kInput, Steinberg::Vst::kOutput}) {
    const auto count = component_->getBusCount(Steinberg::Vst::kAudio, direction);
    for (Steinberg::int32 bus = 1; bus < count; ++bus) {
      if (component_->activateBus(Steinberg::Vst::kAudio, direction, bus, false) !=
          Steinberg::kResultTrue) {
        return Fail("The VST3 auxiliary audio bus could not be deactivated.");
      }
    }
  }
  if ((input_channels_ > 0 &&
       component_->activateBus(Steinberg::Vst::kAudio,
                               Steinberg::Vst::kInput, 0, true) !=
           Steinberg::kResultTrue) ||
      component_->activateBus(Steinberg::Vst::kAudio,
                              Steinberg::Vst::kOutput, 0, true) !=
          Steinberg::kResultTrue) {
    return Fail("The VST3 audio buses could not be activated.");
  }

  Steinberg::Vst::ProcessSetup setup{};
  setup.processMode = Steinberg::Vst::kRealtime;
  setup.symbolicSampleSize = Steinberg::Vst::kSample32;
  setup.sampleRate = sample_rate;
  setup.maxSamplesPerBlock = max_block_size;
  if (processor_->setupProcessing(setup) != Steinberg::kResultTrue) {
    return Fail("The VST3 processor rejected the audio setup.");
  }
  // The backend owns the realtime sample arrays.  Ask HostProcessData to
  // allocate only its bus/channel pointer tables (bufferSamples == 0);
  // otherwise prepare() allocates sample arrays and setChannelBuffer() below
  // would replace those owning pointers with ASIO/WASAPI memory.  The SDK
  // would then delete the external buffers during unprepare(), corrupting the
  // heap during an ordinary stop or plugin replacement.
  if (!process_data_.prepare(*component_, 0, Steinberg::Vst::kSample32)) {
    return Fail("The VST3 process buffers could not be prepared.");
  }
  // HostProcessData includes *all* buses, not just bus 0. Its pointer-only
  // allocation leaves auxiliary channels null, which crashes processors such
  // as TDR Nova when they read their sidechain. Allocate these small buffers
  // once here; the realtime callback never allocates or changes routing.
  for (Steinberg::int32 bus = 1; bus < process_data_.numInputs; ++bus) {
    auto& buffers = process_data_.inputs[bus];
    buffers.silenceFlags = Steinberg::Vst::HostProcessData::kAllChannelsSilent;
    for (Steinberg::int32 channel = 0; channel < buffers.numChannels; ++channel) {
      auxiliary_input_buffers_.emplace_back(max_block_size, 0.0F);
      buffers.channelBuffers32[channel] = auxiliary_input_buffers_.back().data();
    }
  }
  for (Steinberg::int32 bus = 1; bus < process_data_.numOutputs; ++bus) {
    auto& buffers = process_data_.outputs[bus];
    buffers.silenceFlags = 0;
    for (Steinberg::int32 channel = 0; channel < buffers.numChannels; ++channel) {
      auxiliary_output_buffers_.emplace_back(max_block_size, 0.0F);
      buffers.channelBuffers32[channel] = auxiliary_output_buffers_.back().data();
    }
  }
  sample_rate_ = sample_rate;
  max_block_size_ = max_block_size;
  prepared_ = true;
  return true;
}

auto PluginHost::StartProcessing() -> bool {
  if (vst2_) {
    if (vst2_->StartProcessing()) return true;
    last_error_ = vst2_->LastError(); return false;
  }
  if (!prepared_ || !processor_ || !component_) {
    last_error_ = "The VST3 processor is not prepared for processing.";
    return false;
  }
  if (processing_) {
    return true;
  }
  const auto active_result = component_->setActive(true);
  if (active_result != Steinberg::kResultTrue) {
    last_error_ = "The VST3 component could not be activated (result " +
                  std::to_string(static_cast<long>(active_result)) + ").";
    return false;
  }
  const auto processing_result = processor_->setProcessing(true);
  // Beatrice Forge's Processor intentionally relies on the VST3 SDK base
  // implementation, which returns kNotImplemented for this optional state
  // notification while process() remains fully usable.  Treat that result as
  // success, but continue to reject an actual failure result.
  if (processing_result != Steinberg::kResultTrue &&
      processing_result != Steinberg::kNotImplemented) {
    component_->setActive(false);
    last_error_ =
        "The VST3 processor could not start processing (result " +
        std::to_string(static_cast<long>(processing_result)) + ").";
    return false;
  }
  processing_ = true;
  processing_latency_samples_ = processor_->getLatencySamples();
  return true;
}

auto PluginHost::HasProcessingLatencyChange() const -> bool {
  if (vst2_) return vst2_->LatencyChanged();
  return processing_ && processor_ &&
         processor_->getLatencySamples() != processing_latency_samples_;
}

void PluginHost::StopProcessing() noexcept {
  if (vst2_) { vst2_->StopProcessing(); return; }
  if (processor_ && processing_) {
    processor_->setProcessing(false);
  }
  processing_ = false;
  if (component_ && prepared_) {
    component_->setActive(false);
  }
  if (prepared_) {
    // setChannelBuffer() points the SDK's channel slots at backend-owned
    // realtime arrays.  Detach those pointers before HostProcessData releases
    // its pointer tables so no external ASIO/WASAPI buffer can be deleted by
    // the SDK.
    for (Steinberg::int32 channel = 0; channel < input_channels_; ++channel) {
      static_cast<void>(process_data_.setChannelBuffer(
          Steinberg::Vst::kInput, 0, channel, nullptr));
    }
    for (Steinberg::int32 channel = 0; channel < output_channels_; ++channel) {
      static_cast<void>(process_data_.setChannelBuffer(
          Steinberg::Vst::kOutput, 0, channel, nullptr));
    }
    process_data_.unprepare();
  }
  auxiliary_input_buffers_.clear();
  auxiliary_output_buffers_.clear();
  prepared_ = false;
  sample_rate_ = 0.0;
  max_block_size_ = 0;
}

auto PluginHost::Process(const solo::audio::AudioProcessBlock& block) noexcept
    -> bool {
  if (vst2_) return vst2_->Process(block);
  auto silence_outputs = [&block]() noexcept {
    if (block.output_left != nullptr && block.num_samples > 0) {
      std::fill_n(block.output_left, block.num_samples, 0.0F);
    }
    if (block.output_right != nullptr && block.num_samples > 0) {
      std::fill_n(block.output_right, block.num_samples, 0.0F);
    }
  };
  if (!processing_ || !processor_ || !prepared_ || block.num_samples <= 0 ||
      block.num_samples > max_block_size_ || block.output_left == nullptr ||
      process_data_.outputs == nullptr ||
      (input_channels_ > 0 &&
       (block.input_left == nullptr || process_data_.inputs == nullptr))) {
    silence_outputs();
    return false;
  }

  process_data_.processMode = Steinberg::Vst::kRealtime;
  process_data_.symbolicSampleSize = Steinberg::Vst::kSample32;
  process_data_.numSamples = block.num_samples;
  process_data_.inputParameterChanges = nullptr;
  process_data_.outputParameterChanges = nullptr;
  parameter_changes_.clearQueue();
  parameter_transfer_.transferChangesTo(parameter_changes_);
  process_data_.inputParameterChanges = &parameter_changes_;

  auto* const output_left = block.output_left;
  auto* const output_right = block.output_right != nullptr
                                 ? block.output_right
                                 : block.output_left;
  if ((input_channels_ > 0 &&
       (!process_data_.setChannelBuffer(
           Steinberg::Vst::kInput, 0, 0,
           const_cast<float*>(block.input_left)) ||
        (input_channels_ > 1 &&
         !process_data_.setChannelBuffer(
             Steinberg::Vst::kInput, 0, 1,
             const_cast<float*>(block.input_right != nullptr
                                    ? block.input_right
                                    : block.input_left))))) ||
      !process_data_.setChannelBuffer(Steinberg::Vst::kOutput, 0, 0,
                                      output_left) ||
      (output_channels_ > 1 &&
       !process_data_.setChannelBuffer(Steinberg::Vst::kOutput, 0, 1,
                                       output_right))) {
    silence_outputs();
    return false;
  }
  if (input_channels_ > 0) {
    process_data_.inputs[0].silenceFlags =
        block.input_silent ? Steinberg::Vst::HostProcessData::kAllChannelsSilent
                           : 0;
  }
  process_data_.outputs[0].silenceFlags = 0;
  for (auto& buffer : auxiliary_input_buffers_) {
    std::fill_n(buffer.data(), block.num_samples, 0.0F);
  }
  for (Steinberg::int32 bus = 1; bus < process_data_.numInputs; ++bus) {
    process_data_.inputs[bus].silenceFlags =
        Steinberg::Vst::HostProcessData::kAllChannelsSilent;
  }
  for (Steinberg::int32 bus = 1; bus < process_data_.numOutputs; ++bus) {
    process_data_.outputs[bus].silenceFlags = 0;
  }
  if (processor_->process(process_data_) != Steinberg::kResultTrue) {
    silence_outputs();
    return false;
  }
  if (output_channels_ == 1 && block.output_right != nullptr) {
    std::copy_n(block.output_left, block.num_samples, block.output_right);
  }
  return true;
}

void PluginHost::SetEditCallback(HostContext::EditCallback callback) {
  context_.SetEditCallback(std::move(callback));
}

void PluginHost::SetRestartCallback(HostContext::RestartCallback callback) {
  restart_callback_ = callback;
  if (vst2_) vst2_->SetRestartCallback(callback);
  context_.SetRestartCallback(std::move(callback));
}

void PluginHost::SetConnectionMessageCallback(
    std::function<void()> callback) {
  connection_message_callback_ = std::move(callback);
}

void PluginHost::DrainPendingMessages() {
  if (vst2_) { vst2_->DrainPendingMessages(); return; }
  if (component_proxy_) {
    static_cast<QueuedConnectionProxy*>(component_proxy_.get())->Drain();
  }
  if (controller_proxy_) {
    static_cast<QueuedConnectionProxy*>(controller_proxy_.get())->Drain();
  }
}

auto PluginHost::Fail(std::string message) -> bool {
  last_error_ = std::move(message);
  Close();
  return false;
}

auto PluginHost::ConnectComponents() -> bool {
  if (!component_ || !controller_) {
    return false;
  }
  auto component_point =
      Steinberg::FUnknownPtr<Steinberg::Vst::IConnectionPoint>(component_);
  auto controller_point =
      Steinberg::FUnknownPtr<Steinberg::Vst::IConnectionPoint>(controller_);
  if (!component_point || !controller_point) {
    return false;
  }
  component_proxy_ = Steinberg::owned(new QueuedConnectionProxy(
      component_point.getInterface(), connection_message_callback_));
  controller_proxy_ = Steinberg::owned(new QueuedConnectionProxy(
      controller_point.getInterface(), connection_message_callback_));
  return component_proxy_->connect(controller_point.getInterface()) ==
             Steinberg::kResultTrue &&
         controller_proxy_->connect(component_point.getInterface()) ==
             Steinberg::kResultTrue;
}

void PluginHost::DisconnectComponents() {
  if (component_proxy_) {
    component_proxy_->disconnect();
  }
  if (controller_proxy_) {
    controller_proxy_->disconnect();
  }
  component_proxy_ = nullptr;
  controller_proxy_ = nullptr;
}

auto PluginHost::InspectAudioBuses() -> bool {
  if (!component_ || !processor_) {
    return Fail("The VST3 audio processor is not available.");
  }
  const auto input_bus_count =
      component_->getBusCount(Steinberg::Vst::kAudio,
                              Steinberg::Vst::kInput);
  const auto output_bus_count =
      component_->getBusCount(Steinberg::Vst::kAudio,
                              Steinberg::Vst::kOutput);
  if (output_bus_count < 1) {
    return Fail("The VST3 processor has no main audio output bus.");
  }
  Steinberg::Vst::BusInfo input{};
  Steinberg::Vst::BusInfo output{};
  if ((input_bus_count > 0 &&
       component_->getBusInfo(Steinberg::Vst::kAudio,
                              Steinberg::Vst::kInput, 0, input) !=
           Steinberg::kResultTrue) ||
      component_->getBusInfo(Steinberg::Vst::kAudio,
                             Steinberg::Vst::kOutput, 0, output) !=
          Steinberg::kResultTrue) {
    return Fail("The VST3 main audio bus information could not be read.");
  }
  input_channels_ = input.channelCount;
  output_channels_ = output.channelCount;
  if (input_channels_ < 0 || input_channels_ > 2 || output_channels_ < 1 ||
      output_channels_ > 2) {
    return Fail("The VST3 main audio buses must be mono or stereo (or input-less for an instrument).");
  }
  if (processor_->canProcessSampleSize(
          Steinberg::Vst::SymbolicSampleSizes::kSample32) !=
      Steinberg::kResultTrue) {
    return Fail("The VST3 processor does not support 32-bit floating point processing.");
  }
  return true;
}

void PluginHost::TerminateInstances() {
  if (component_) {
    if (auto base = Steinberg::FUnknownPtr<Steinberg::IPluginBase>(component_)) {
      base->terminate();
    }
  }
  if (controller_ && !controller_is_component_) {
    if (auto base = Steinberg::FUnknownPtr<Steinberg::IPluginBase>(controller_)) {
      base->terminate();
    }
  }
}

}  // namespace solo::plugin
