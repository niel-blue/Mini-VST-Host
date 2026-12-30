#include "plugin/host_context.h"

#include <utility>

#include "pluginterfaces/base/funknown.h"

namespace solo::plugin {

HostContext::ComponentHandler::ComponentHandler() = default;

HostContext::ComponentHandler::~ComponentHandler() noexcept = default;

void HostContext::ComponentHandler::SetEditCallback(EditCallback callback) {
  edit_callback_ = std::move(callback);
}

void HostContext::ComponentHandler::SetRestartCallback(
    RestartCallback callback) {
  restart_callback_ = std::move(callback);
}

Steinberg::tresult PLUGIN_API HostContext::ComponentHandler::beginEdit(
    Steinberg::Vst::ParamID /*id*/) {
  return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API HostContext::ComponentHandler::performEdit(
    const Steinberg::Vst::ParamID id,
    const Steinberg::Vst::ParamValue value_normalized) {
  if (edit_callback_) {
    edit_callback_(id, value_normalized);
  }
  return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API HostContext::ComponentHandler::endEdit(
    Steinberg::Vst::ParamID /*id*/) {
  return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API HostContext::ComponentHandler::restartComponent(
    const Steinberg::int32 flags) {
  if (restart_callback_) {
    restart_callback_(flags);
  }
  return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API HostContext::ComponentHandler::queryInterface(
    const char* iid, void** obj) {
  if (obj == nullptr) {
    return Steinberg::kInvalidArgument;
  }
  *obj = nullptr;
  if (Steinberg::FUnknownPrivate::iidEqual(iid,
                                            Steinberg::FUnknown::iid) ||
      Steinberg::FUnknownPrivate::iidEqual(
          iid, Steinberg::Vst::IComponentHandler::iid)) {
    *obj = static_cast<Steinberg::Vst::IComponentHandler*>(this);
    addRef();
    return Steinberg::kResultTrue;
  }
  return Steinberg::kNoInterface;
}

Steinberg::uint32 PLUGIN_API HostContext::ComponentHandler::addRef() {
  // The handler is owned by HostContext and remains alive until the plugin has
  // been disconnected. It is intentionally non-owning from the plugin side.
  return 1;
}

Steinberg::uint32 PLUGIN_API HostContext::ComponentHandler::release() {
  return 1;
}

HostContext::HostContext() = default;

void HostContext::SetEditCallback(EditCallback callback) {
  component_handler_.SetEditCallback(std::move(callback));
}

void HostContext::SetRestartCallback(RestartCallback callback) {
  component_handler_.SetRestartCallback(std::move(callback));
}

}  // namespace solo::plugin
