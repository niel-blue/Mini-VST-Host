#pragma once

#include <functional>

#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"

namespace solo::plugin {

class HostContext final {
 public:
  using EditCallback =
      std::function<void(Steinberg::Vst::ParamID, Steinberg::Vst::ParamValue)>;
  using RestartCallback = std::function<void(Steinberg::int32)>;

  HostContext();
  ~HostContext() = default;

  HostContext(const HostContext&) = delete;
  auto operator=(const HostContext&) -> HostContext& = delete;

  [[nodiscard]] auto Application() -> Steinberg::Vst::HostApplication& {
    return application_;
  }
  [[nodiscard]] auto Handler()
      -> Steinberg::Vst::IComponentHandler& {
    return component_handler_;
  }

  void SetEditCallback(EditCallback callback);
  void SetRestartCallback(RestartCallback callback);

 private:
  class ComponentHandler final : public Steinberg::Vst::IComponentHandler {
   public:
    ComponentHandler();
    ~ComponentHandler() noexcept;

    void SetEditCallback(EditCallback callback);
    void SetRestartCallback(RestartCallback callback);

    Steinberg::tresult PLUGIN_API beginEdit(
        Steinberg::Vst::ParamID id) override;
    Steinberg::tresult PLUGIN_API performEdit(
        Steinberg::Vst::ParamID id,
        Steinberg::Vst::ParamValue value_normalized) override;
    Steinberg::tresult PLUGIN_API endEdit(
        Steinberg::Vst::ParamID id) override;
    Steinberg::tresult PLUGIN_API restartComponent(
        Steinberg::int32 flags) override;

    Steinberg::tresult PLUGIN_API queryInterface(
        const char* iid, void** obj) override;
    Steinberg::uint32 PLUGIN_API addRef() override;
    Steinberg::uint32 PLUGIN_API release() override;

   private:
    EditCallback edit_callback_;
    RestartCallback restart_callback_;
  };

  Steinberg::Vst::HostApplication application_;
  ComponentHandler component_handler_;
};

}  // namespace solo::plugin
