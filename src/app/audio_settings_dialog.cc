#include "app/audio_settings_dialog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace solo::app {
namespace {

constexpr int kBackendId = 2001;
constexpr int kInputDeviceId = 2002;
constexpr int kOutputDeviceId = 2003;
constexpr int kAsioDriverId = 2004;
constexpr int kInputLeftId = 2005;
constexpr int kInputRightId = 2006;
constexpr int kOutputLeftId = 2007;
constexpr int kOutputRightId = 2008;
constexpr int kSampleRateId = 2009;
constexpr int kBufferSizeId = 2010;
constexpr int kExternalOutputId = 2011;
namespace audio_settings_layout {
constexpr int kTemplateWidth = 160;
constexpr int kTemplateHeight = 140;
constexpr int kContentWidth = 412;
constexpr int kContentHeight = 334;
constexpr int kLeftMargin = 12;
constexpr int kLabelWidth = 108;
constexpr int kWideLabelWidth = 116;
constexpr int kLabelHeight = 22;
constexpr int kFirstComboTop = 8;
constexpr int kLabelTopOffset = 2;
constexpr int kRowSpacing = 28;
constexpr int kComboLeft = 130;
constexpr int kSecondComboLeft = 272;
constexpr int kWideComboWidth = 270;
constexpr int kColumnComboWidth = 128;
constexpr int kDropDownHeight = 180;
constexpr int kHintWidth = 388;
constexpr int kHintHeight = 30;
constexpr int kActionTop = 296;
constexpr int kActionLeft = 245;
constexpr int kActionWidth = 70;
constexpr int kCancelLeft = 322;
constexpr int kCancelWidth = 78;
constexpr int kButtonHeight = 26;
constexpr int ComboTop(int row) { return kFirstComboTop + row * kRowSpacing; }
constexpr int LabelTop(int row) { return ComboTop(row) + kLabelTopOffset; }
}  // namespace audio_settings_layout


auto Utf8ToWide(const std::string& value) -> std::wstring {
  if (value.empty()) {
    return {};
  }
  const auto length = MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
      static_cast<int>(value.size()), nullptr, 0);
  if (length <= 0) {
    return L"?";
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                          static_cast<int>(value.size()), result.data(),
                          length) != length) {
    return L"?";
  }
  return result;
}

auto ComboData(HWND combo) -> LPARAM {
  const auto index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
  if (index == CB_ERR) {
    return static_cast<LPARAM>(-1);
  }
  return SendMessageW(combo, CB_GETITEMDATA, index, 0);
}

auto ComboText(HWND combo) -> std::wstring {
  const auto length = GetWindowTextLengthW(combo);
  if (length <= 0) {
    return {};
  }
  std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
  GetWindowTextW(combo, value.data(), length + 1);
  value.resize(static_cast<std::size_t>(length));
  return value;
}

auto ParseDouble(HWND combo, double& value) -> bool {
  const auto text = ComboText(combo);
  if (text.empty()) {
    return false;
  }
  wchar_t* end = nullptr;
  const auto parsed = std::wcstod(text.c_str(), &end);
  if (end != text.c_str() + text.size() || !std::isfinite(parsed)) {
    return false;
  }
  value = parsed;
  return true;
}

auto ParseInt(HWND combo, std::int32_t& value) -> bool {
  const auto text = ComboText(combo);
  if (text.empty()) {
    return false;
  }
  wchar_t* end = nullptr;
  const auto parsed = std::wcstol(text.c_str(), &end, 10);
  if (end != text.c_str() + text.size() ||
      parsed < std::numeric_limits<std::int32_t>::min() ||
      parsed > std::numeric_limits<std::int32_t>::max()) {
    return false;
  }
  value = static_cast<std::int32_t>(parsed);
  return true;
}

auto IsSupportedAsioBuffer(const std::int32_t value,
                           const solo::audio::AsioDriverCapabilities& caps)
    -> bool {
  if (!caps.success || value < caps.minimum_buffer_size ||
      value > caps.maximum_buffer_size) {
    return false;
  }
  if (caps.buffer_granularity > 0 &&
      (value - caps.minimum_buffer_size) % caps.buffer_granularity != 0) {
    return false;
  }
  if (caps.buffer_granularity == -1 &&
      (value <= 0 || (value & (value - 1)) != 0)) {
    return false;
  }
  return true;
}

void ShowDialogError(HWND dialog, const wchar_t* message) {
  MessageBoxW(dialog, message, L"Audio Settings", MB_OK | MB_ICONERROR);
}

}  // namespace

AudioSettingsDialog::AudioSettingsDialog(
    HWND owner, HINSTANCE instance, solo::settings::AppSettings& settings)
    : owner_(owner), instance_(instance), settings_(settings) {}

auto AudioSettingsDialog::Show() -> bool {
  std::string device_error;
  const auto devices = device_registry_.Enumerate(device_error);
  device_enumeration_error_ = device_error;
  for (const auto& device : devices) {
    if (device.is_input) {
      input_devices_.push_back(device);
    }
    if (device.is_output) {
      output_devices_.push_back(device);
    }
  }
  std::string asio_error;
  asio_drivers_ = asio_registry_.Enumerate(asio_error);
  asio_enumeration_error_ = asio_error;

  std::vector<std::uint8_t> template_storage(512, 0);
  auto* dialog_template = reinterpret_cast<DLGTEMPLATE*>(template_storage.data());
  dialog_template->style = WS_POPUP | WS_BORDER | WS_CAPTION | WS_SYSMENU |
                           DS_MODALFRAME | DS_SETFONT | DS_CENTER;
  dialog_template->dwExtendedStyle = 0;
  dialog_template->cdit = 0;
  dialog_template->x = 0;
  dialog_template->y = 0;
  // The controls below are pixel-positioned, so the template must be sized
  // to their compact content area instead of leaving the old large empty
  // right/bottom margins visible at high DPI.
  // The child controls below use client-pixel coordinates.  Start with a
  // small template and resize to the measured content in Initialize(),
  // avoiding the dialog-unit/pixel mismatch that previously left a large
  // unused area on the right and bottom.
  dialog_template->cx = audio_settings_layout::kTemplateWidth;
  dialog_template->cy = audio_settings_layout::kTemplateHeight;
  auto* cursor = reinterpret_cast<WORD*>(template_storage.data() +
                                         sizeof(DLGTEMPLATE));
  *cursor++ = 0;  // no menu
  *cursor++ = 0;  // default dialog class
  *cursor++ = 0;  // title supplied by the dialog procedure
  *cursor++ = 9;  // point size
  const wchar_t face[] = L"MS Shell Dlg";
  std::memcpy(cursor, face, sizeof(face));

  const auto result = DialogBoxIndirectParamW(
      instance_, dialog_template, owner_, &AudioSettingsDialog::DialogProc,
      reinterpret_cast<LPARAM>(this));
  return result == TRUE && accepted_;
}

INT_PTR CALLBACK AudioSettingsDialog::DialogProc(HWND dialog, UINT message,
                                                  WPARAM wparam,
                                                  LPARAM lparam) {
  auto* self = reinterpret_cast<AudioSettingsDialog*>(
      GetWindowLongPtrW(dialog, DWLP_USER));
  if (message == WM_INITDIALOG) {
    self = reinterpret_cast<AudioSettingsDialog*>(lparam);
    SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
    if (self == nullptr || !self->Initialize(dialog)) {
      EndDialog(dialog, IDCANCEL);
      return FALSE;
    }
    return TRUE;
  }
  if (self == nullptr) {
    return FALSE;
  }
  switch (message) {
    case WM_COMMAND:
      if (LOWORD(wparam) == kBackendId &&
          HIWORD(wparam) == CBN_SELCHANGE) {
        if (SendMessageW(self->backend_combo_, CB_GETCURSEL, 0, 0) == 1) {
          self->RefreshAsioCapabilities(dialog);
        } else {
          self->PopulateWasapiFormats();
        }
        self->UpdateEnabledState();
        return TRUE;
      }
      if (LOWORD(wparam) == kAsioDriverId &&
          HIWORD(wparam) == CBN_SELCHANGE) {
        self->RefreshAsioCapabilities(dialog);
        self->UpdateEnabledState();
        return TRUE;
      }
      if (LOWORD(wparam) == IDOK) {
        if (self->Accept()) {
          self->accepted_ = true;
          EndDialog(dialog, TRUE);
        }
        return TRUE;
      }
      if (LOWORD(wparam) == IDCANCEL) {
        EndDialog(dialog, FALSE);
        return TRUE;
      }
      break;
    case WM_CLOSE:
      EndDialog(dialog, FALSE);
      return TRUE;
    default:
      break;
  }
  return FALSE;
}

auto AudioSettingsDialog::Initialize(HWND dialog) -> bool {
  using namespace audio_settings_layout;
  SetWindowTextW(dialog, L"Audio Settings");
  AddLabel(dialog, L"Audio System", kLeftMargin, LabelTop(0),
           kLabelWidth, kLabelHeight);
  backend_combo_ = AddCombo(dialog, kBackendId, kComboLeft, ComboTop(0),
                               kWideComboWidth, kDropDownHeight);
  AddLabel(dialog, L"WASAPI Input", kLeftMargin, LabelTop(1),
           kLabelWidth, kLabelHeight);
  input_combo_ = AddCombo(dialog, kInputDeviceId, kComboLeft, ComboTop(1),
                             kWideComboWidth, kDropDownHeight);
  AddLabel(dialog, L"WASAPI Output", kLeftMargin, LabelTop(2),
           kLabelWidth, kLabelHeight);
  output_combo_ = AddCombo(dialog, kOutputDeviceId, kComboLeft, ComboTop(2),
                              kWideComboWidth, kDropDownHeight);
  AddLabel(dialog, L"ASIO Driver", kLeftMargin, LabelTop(3),
           kLabelWidth, kLabelHeight);
  asio_driver_combo_ = AddCombo(dialog, kAsioDriverId, kComboLeft, ComboTop(3),
                                  kWideComboWidth, kDropDownHeight);

  AddLabel(dialog, L"ASIO Mic L / R", kLeftMargin, LabelTop(4), kLabelWidth, kLabelHeight);
  input_left_combo_ = AddCombo(dialog, kInputLeftId, kComboLeft, ComboTop(4),
                                 kColumnComboWidth, kDropDownHeight);
  input_right_combo_ = AddCombo(dialog, kInputRightId, kSecondComboLeft, ComboTop(4),
                                  kColumnComboWidth, kDropDownHeight);
  AddLabel(dialog, L"ASIO Monitor L / R", kLeftMargin, LabelTop(5), kWideLabelWidth, kLabelHeight);
  output_left_combo_ = AddCombo(dialog, kOutputLeftId, kComboLeft, ComboTop(5),
                                  kColumnComboWidth, kDropDownHeight);
  output_right_combo_ = AddCombo(dialog, kOutputRightId, kSecondComboLeft, ComboTop(5),
                                   kColumnComboWidth, kDropDownHeight);
  AddLabel(dialog, L"Sample Rate", kLeftMargin, LabelTop(6), kLabelWidth, kLabelHeight);
  sample_rate_combo_ = AddCombo(dialog, kSampleRateId, kComboLeft, ComboTop(6),
                                  kColumnComboWidth, kDropDownHeight);
  AddLabel(dialog, L"Buffer Size", kLeftMargin, LabelTop(7), kLabelWidth, kLabelHeight);
  buffer_size_combo_ = AddCombo(dialog, kBufferSizeId, kComboLeft, ComboTop(7),
                                  kColumnComboWidth, kDropDownHeight);
  AddLabel(dialog, L"External Output", kLeftMargin, LabelTop(8), kLabelWidth, kLabelHeight);
  external_output_combo_ = AddCombo(dialog, kExternalOutputId, kComboLeft, ComboTop(8),
                                      kWideComboWidth, kDropDownHeight);
  asio_hint_ = AddLabel(dialog, L"", kLeftMargin, ComboTop(9),
                           kHintWidth, kHintHeight);
  auto* ok = CreateWindowExW(0, L"BUTTON", L"Apply", WS_CHILD | WS_VISIBLE |
                                                   WS_TABSTOP | BS_DEFPUSHBUTTON,
                             kActionLeft, kActionTop, kActionWidth,
                             kButtonHeight, dialog,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
                             instance_, nullptr);
  auto* cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP, kCancelLeft,
                                 kActionTop, kCancelWidth, kButtonHeight, dialog,
                                 reinterpret_cast<HMENU>(
                                     static_cast<INT_PTR>(IDCANCEL)),
                                 instance_, nullptr);
  SetControlFont(ok);
  SetControlFont(cancel);

  if (backend_combo_ == nullptr || input_combo_ == nullptr ||
      output_combo_ == nullptr || external_output_combo_ == nullptr || asio_driver_combo_ == nullptr ||
      input_left_combo_ == nullptr || input_right_combo_ == nullptr ||
      output_left_combo_ == nullptr || output_right_combo_ == nullptr ||
      sample_rate_combo_ == nullptr || buffer_size_combo_ == nullptr) {
    return false;
  }
  RECT window_rect{};
  RECT client_rect{};
  if (GetWindowRect(dialog, &window_rect) != 0 &&
      GetClientRect(dialog, &client_rect) != 0) {
    const auto frame_width = (window_rect.right - window_rect.left) -
                             (client_rect.right - client_rect.left);
    const auto frame_height = (window_rect.bottom - window_rect.top) -
                              (client_rect.bottom - client_rect.top);
    const auto width = audio_settings_layout::kContentWidth + frame_width;
    const auto height = audio_settings_layout::kContentHeight + frame_height;
    const auto x = window_rect.left -
                   ((width - (window_rect.right - window_rect.left)) / 2);
    const auto y = window_rect.top -
                   ((height - (window_rect.bottom - window_rect.top)) / 2);
    SetWindowPos(dialog, nullptr, x, y, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
  }
  PopulateDevices();
  PopulateDrivers();
  PopulateFormats();
  RefreshAsioCapabilities(dialog);
  UpdateEnabledState();
  SetFocus(backend_combo_);
  return true;
}

void AudioSettingsDialog::PopulateDevices() {
  auto populate = [](HWND combo,
                     const std::vector<solo::audio::AudioDeviceInfo>& devices,
                     const std::string& selected_id) {
    const auto default_text = L"(Default Device)";
    auto row = SendMessageW(combo, CB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(default_text));
    SendMessageW(combo, CB_SETITEMDATA, row, static_cast<LPARAM>(-1));
    auto selected = selected_id.empty() ? 0 : -1;
    for (std::size_t index = 0; index < devices.size(); ++index) {
      const auto text = Utf8ToWide(devices[index].name);
      row = SendMessageW(combo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(text.c_str()));
      SendMessageW(combo, CB_SETITEMDATA, row,
                   static_cast<LPARAM>(index));
      if (!selected_id.empty() && devices[index].id == selected_id) {
        selected = static_cast<int>(row);
      }
    }
    if (selected < 0) {
      selected = 0;
    }
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
  };
  populate(input_combo_, input_devices_, settings_.wasapi_input_device_id);
  populate(output_combo_, output_devices_, settings_.wasapi_output_device_id);
  auto row = SendMessageW(external_output_combo_, CB_ADDSTRING, 0,
      reinterpret_cast<LPARAM>(L"Off"));
  SendMessageW(external_output_combo_, CB_SETITEMDATA, row, -2);
  row = SendMessageW(external_output_combo_, CB_ADDSTRING, 0,
      reinterpret_cast<LPARAM>(L"[WASAPI] Default Device"));
  SendMessageW(external_output_combo_, CB_SETITEMDATA, row, -1);
  int selected = settings_.external_output_enabled ? 1 : 0;
  bool found = settings_.external_output_device_id.empty();
  for (std::size_t i = 0; i < output_devices_.size(); ++i) {
    const auto label = L"[WASAPI] " + Utf8ToWide(output_devices_[i].name);
    row = SendMessageW(external_output_combo_, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(label.c_str()));
    SendMessageW(external_output_combo_, CB_SETITEMDATA, row, i);
    if (settings_.external_output_device_id == output_devices_[i].id) {
      found = true;
      if (settings_.external_output_enabled) selected = static_cast<int>(row);
    }
  }
  if (settings_.external_output_enabled && !found) {
    row = SendMessageW(external_output_combo_, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(L"[WASAPI] Saved device unavailable"));
    SendMessageW(external_output_combo_, CB_SETITEMDATA, row, -3);
    selected = static_cast<int>(row);
  }
  SendMessageW(external_output_combo_, CB_SETCURSEL, selected, 0);
}

void AudioSettingsDialog::PopulateDrivers() {
  auto selected = -1;
  for (std::size_t index = 0; index < asio_drivers_.size(); ++index) {
    const auto& driver = asio_drivers_[index];
    auto text = Utf8ToWide(driver.name);
    if (!driver.available) {
      text += L" (Unavailable)";
    }
    const auto row = SendMessageW(asio_driver_combo_, CB_ADDSTRING, 0,
                                  reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(asio_driver_combo_, CB_SETITEMDATA, row,
                 static_cast<LPARAM>(index));
    if ((!settings_.asio_driver_id.empty() &&
         driver.id == settings_.asio_driver_id) ||
        (settings_.asio_driver_id.empty() &&
         driver.name == settings_.asio_driver_name)) {
      selected = static_cast<int>(row);
    }
  }
  if (selected < 0 && !asio_drivers_.empty()) {
    selected = 0;
  }
  SendMessageW(asio_driver_combo_, CB_SETCURSEL, selected, 0);
}

void AudioSettingsDialog::PopulateFormats() {
  SendMessageW(backend_combo_, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(L"WASAPI Shared"));
  SendMessageW(backend_combo_, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(L"ASIO"));
  SendMessageW(backend_combo_, CB_SETCURSEL,
               settings_.backend == solo::settings::AudioBackend::kAsio ? 1
                                                                         : 0,
               0);
  PopulateWasapiFormats();
}

void AudioSettingsDialog::PopulateWasapiFormats() {
  SendMessageW(sample_rate_combo_, CB_RESETCONTENT, 0, 0);
  SendMessageW(buffer_size_combo_, CB_RESETCONTENT, 0, 0);
  const std::array<double, 5> rates = {44100.0, 48000.0, 88200.0, 96000.0,
                                       192000.0};
  auto selected_rate = -1;
  for (const auto rate : rates) {
    const auto text = std::to_wstring(static_cast<std::int64_t>(rate));
    const auto row = SendMessageW(sample_rate_combo_, CB_ADDSTRING, 0,
                                  reinterpret_cast<LPARAM>(text.c_str()));
    if (std::abs(rate - settings_.sample_rate) < 0.5) {
      selected_rate = static_cast<int>(row);
    }
  }
  if (selected_rate < 0) {
    const auto text = std::to_wstring(settings_.sample_rate);
    selected_rate = static_cast<int>(SendMessageW(
        sample_rate_combo_, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(text.c_str())));
  }
  SendMessageW(sample_rate_combo_, CB_SETCURSEL, selected_rate, 0);

  const std::array<std::int32_t, 7> buffer_sizes = {64, 128, 256, 512,
                                                     1024, 2048, 4096};
  auto selected_buffer = -1;
  for (const auto size : buffer_sizes) {
    const auto text = std::to_wstring(size);
    const auto row = SendMessageW(buffer_size_combo_, CB_ADDSTRING, 0,
                                  reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(buffer_size_combo_, CB_SETITEMDATA, row,
                 static_cast<LPARAM>(size));
    if (size == settings_.buffer_size) {
      selected_buffer = static_cast<int>(row);
    }
  }
  if (selected_buffer < 0) {
    const auto text = std::to_wstring(settings_.buffer_size);
    selected_buffer = static_cast<int>(SendMessageW(
        buffer_size_combo_, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(text.c_str())));
  }
  SendMessageW(buffer_size_combo_, CB_SETCURSEL, selected_buffer, 0);
}

void AudioSettingsDialog::RefreshAsioCapabilities(HWND dialog) {
  asio_capabilities_ = {};
  if (SendMessageW(backend_combo_, CB_GETCURSEL, 0, 0) != 1) {
    PopulateAsioChannels();
    return;
  }
  const auto driver_data = ComboData(asio_driver_combo_);
  if (driver_data < 0 ||
      static_cast<std::size_t>(driver_data) >= asio_drivers_.size()) {
    asio_capabilities_.error = asio_drivers_.empty() &&
                                       !asio_enumeration_error_.empty()
                                   ? asio_enumeration_error_
                                   : "Select an ASIO driver.";
    PopulateAsioChannels();
    PopulateAsioFormats();
    return;
  }
  const auto& driver = asio_drivers_[static_cast<std::size_t>(driver_data)];
  if (!driver.available) {
    asio_capabilities_.error = driver.error.empty()
                                   ? "The selected ASIO driver is unavailable."
                                   : driver.error;
    PopulateAsioChannels();
    PopulateAsioFormats();
    return;
  }
  asio_capabilities_ =
      solo::audio::ProbeAsioDriver(driver.id, driver.name, dialog);
  PopulateAsioChannels();
  PopulateAsioFormats();
}

void AudioSettingsDialog::PopulateAsioChannels() {
  const auto populate = [](HWND combo,
                           const std::vector<solo::audio::AsioChannelCapability>& channels,
                           const std::int32_t selected) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    auto selected_row = -1;
    for (const auto& channel : channels) {
      const auto text = std::to_wstring(channel.index) + L": " +
                        Utf8ToWide(channel.name);
      const auto row = SendMessageW(combo, CB_ADDSTRING, 0,
                                    reinterpret_cast<LPARAM>(text.c_str()));
      SendMessageW(combo, CB_SETITEMDATA, row,
                   static_cast<LPARAM>(channel.index));
      if (channel.index == selected) {
        selected_row = static_cast<int>(row);
      }
    }
    if (channels.empty()) {
      const auto row = SendMessageW(combo, CB_ADDSTRING, 0,
                                    reinterpret_cast<LPARAM>(L"(No Available Channels)"));
      SendMessageW(combo, CB_SETITEMDATA, row, static_cast<LPARAM>(-1));
      selected_row = static_cast<int>(row);
    } else if (selected_row < 0) {
      selected_row = 0;
    }
    SendMessageW(combo, CB_SETCURSEL, selected_row, 0);
  };
  populate(input_left_combo_, asio_capabilities_.input_channels,
           settings_.asio_input_left);
  populate(input_right_combo_, asio_capabilities_.input_channels,
           settings_.asio_input_right);
  populate(output_left_combo_, asio_capabilities_.output_channels,
           settings_.asio_output_left);
  populate(output_right_combo_, asio_capabilities_.output_channels,
           settings_.asio_output_right);
}

void AudioSettingsDialog::PopulateAsioFormats() {
  SendMessageW(sample_rate_combo_, CB_RESETCONTENT, 0, 0);
  SendMessageW(buffer_size_combo_, CB_RESETCONTENT, 0, 0);
  if (!asio_capabilities_.success) {
    return;
  }
  auto selected_rate = -1;
  for (const auto rate : asio_capabilities_.sample_rates) {
    const auto text = std::to_wstring(static_cast<std::int64_t>(rate));
    const auto row = SendMessageW(sample_rate_combo_, CB_ADDSTRING, 0,
                                  reinterpret_cast<LPARAM>(text.c_str()));
    if (std::abs(rate - settings_.sample_rate) < 0.5) {
      selected_rate = static_cast<int>(row);
    }
  }
  if (selected_rate < 0 && !asio_capabilities_.sample_rates.empty()) {
    selected_rate = 0;
  }
  if (selected_rate >= 0) {
    SendMessageW(sample_rate_combo_, CB_SETCURSEL, selected_rate, 0);
  }

  std::vector<std::int32_t> buffer_sizes;
  const auto add_buffer = [&](std::int32_t size) {
    if (size >= 1 && size <= 4096 &&
        IsSupportedAsioBuffer(size, asio_capabilities_) &&
        std::find(buffer_sizes.begin(), buffer_sizes.end(), size) ==
            buffer_sizes.end()) {
      buffer_sizes.push_back(size);
    }
  };
  for (const auto size : {64, 128, 256, 512, 1024, 2048, 4096}) {
    add_buffer(size);
  }
  add_buffer(asio_capabilities_.minimum_buffer_size);
  add_buffer(asio_capabilities_.preferred_buffer_size);
  add_buffer(asio_capabilities_.maximum_buffer_size);
  std::sort(buffer_sizes.begin(), buffer_sizes.end());
  auto selected_buffer = -1;
  for (const auto size : buffer_sizes) {
    const auto text = std::to_wstring(size);
    const auto row = SendMessageW(buffer_size_combo_, CB_ADDSTRING, 0,
                                  reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(buffer_size_combo_, CB_SETITEMDATA, row,
                 static_cast<LPARAM>(size));
    if (size == settings_.buffer_size) {
      selected_buffer = static_cast<int>(row);
    }
  }
  if (selected_buffer < 0 && !buffer_sizes.empty()) {
    selected_buffer = 0;
  }
  if (selected_buffer >= 0) {
    SendMessageW(buffer_size_combo_, CB_SETCURSEL, selected_buffer, 0);
  }
}

void AudioSettingsDialog::UpdateEnabledState() {
  const auto backend = SendMessageW(backend_combo_, CB_GETCURSEL, 0, 0);
  const auto wasapi = backend == 0;
  const auto asio = backend == 1;
  EnableWindow(input_combo_, wasapi);
  EnableWindow(output_combo_, wasapi);
  EnableWindow(external_output_combo_, asio);
  EnableWindow(asio_driver_combo_, asio);
  const auto asio_ready = asio && asio_capabilities_.success;
  EnableWindow(input_left_combo_, asio_ready);
  EnableWindow(input_right_combo_, asio_ready);
  EnableWindow(output_left_combo_, asio_ready);
  EnableWindow(output_right_combo_, asio_ready);
  if (asio_hint_ != nullptr) {
    std::wstring hint;
    if (!asio) {
      if (input_devices_.empty() && output_devices_.empty() &&
          !device_enumeration_error_.empty()) {
        hint = L"Unable to enumerate WASAPI devices: " +
               Utf8ToWide(device_enumeration_error_);
      } else {
        hint = L"Selecting Default Device uses the system default endpoint.";
      }
    } else if (!asio_capabilities_.success) {
      hint = L"Unable to read ASIO capabilities: " +
             Utf8ToWide(asio_capabilities_.error);
    } else {
      hint = L"Input " +
             std::to_wstring(asio_capabilities_.input_channels.size()) +
             L"ch / Output " +
             std::to_wstring(asio_capabilities_.output_channels.size()) +
             L"ch. Physical channels and formats have been verified.";
    }
    SetWindowTextW(asio_hint_, hint.c_str());
  }
}

auto AudioSettingsDialog::Accept() -> bool {
  const auto backend = SendMessageW(backend_combo_, CB_GETCURSEL, 0, 0);
  if (backend != 0 && backend != 1) {
    ShowDialogError(GetParent(backend_combo_), L"Select an audio system.");
    return false;
  }
#if !defined(_WIN32) || !defined(MINI_ENABLE_ASIO)
  if (backend == 1) {
    ShowDialogError(GetParent(backend_combo_),
                    L"ASIO is disabled in this build. Configure the ASIO SDK and rebuild.");
    return false;
  }
#endif
  double sample_rate = 0.0;
  std::int32_t buffer_size = 0;
  if (!ParseDouble(sample_rate_combo_, sample_rate) || sample_rate < 8000.0 ||
      sample_rate > 384000.0 || !ParseInt(buffer_size_combo_, buffer_size) ||
      buffer_size < 1 || buffer_size > 4096) {
    ShowDialogError(GetParent(backend_combo_),
                    L"The sample rate or buffer size is invalid.");
    return false;
  }

  auto next = settings_;
  next.backend = backend == 1 ? solo::settings::AudioBackend::kAsio
                              : solo::settings::AudioBackend::kWasapi;
  next.sample_rate = sample_rate;
  next.buffer_size = buffer_size;
  if (backend == 0) {
    const auto input_data = ComboData(input_combo_);
    const auto output_data = ComboData(output_combo_);
    next.wasapi_input_device_id =
        input_data < 0 || static_cast<std::size_t>(input_data) >= input_devices_.size()
            ? std::string{}
            : input_devices_[static_cast<std::size_t>(input_data)].id;
    next.wasapi_output_device_id =
        output_data < 0 || static_cast<std::size_t>(output_data) >= output_devices_.size()
            ? std::string{}
            : output_devices_[static_cast<std::size_t>(output_data)].id;
  } else {
    const auto external = ComboData(external_output_combo_);
    if (external == -3 || (external >= 0 &&
        static_cast<std::size_t>(external) >= output_devices_.size())) {
      ShowDialogError(GetParent(backend_combo_), L"Select an available external output or Off.");
      return false;
    }
    next.external_output_enabled = external != -2;
    next.external_output_device_id = external >= 0
        ? output_devices_[static_cast<std::size_t>(external)].id : std::string{};
    if (!asio_capabilities_.success ||
        asio_capabilities_.input_channels.size() < 2 ||
        asio_capabilities_.output_channels.size() < 2) {
      ShowDialogError(
          GetParent(backend_combo_),
          L"Unable to read the selected ASIO driver's input/output channels. "
          L"Select a driver that supports stereo input and output.");
      return false;
    }
    const auto driver_data = ComboData(asio_driver_combo_);
    if (driver_data < 0 ||
        static_cast<std::size_t>(driver_data) >= asio_drivers_.size()) {
      ShowDialogError(GetParent(backend_combo_),
                      L"Select an ASIO driver.");
      return false;
    }
    const auto& driver = asio_drivers_[static_cast<std::size_t>(driver_data)];
    if (!driver.available) {
      ShowDialogError(GetParent(backend_combo_),
                      L"The selected ASIO driver is unavailable.");
      return false;
    }
    if (std::none_of(asio_capabilities_.sample_rates.begin(),
                     asio_capabilities_.sample_rates.end(),
                     [sample_rate](const double supported) {
                       return std::abs(supported - sample_rate) < 0.5;
                     })) {
      ShowDialogError(GetParent(backend_combo_),
                      L"The selected ASIO driver does not support this sample rate.");
      return false;
    }
    if (!IsSupportedAsioBuffer(buffer_size, asio_capabilities_)) {
      ShowDialogError(GetParent(backend_combo_),
                      L"The selected ASIO driver does not support this buffer size.");
      return false;
    }
    next.asio_driver_id = driver.id;
    next.asio_driver_name = driver.name;
    const auto input_left = ComboData(input_left_combo_);
    const auto input_right = ComboData(input_right_combo_);
    const auto output_left = ComboData(output_left_combo_);
    const auto output_right = ComboData(output_right_combo_);
    if (input_left < 0 || input_right < 0 || output_left < 0 ||
        output_right < 0 || input_left == input_right ||
        output_left == output_right) {
      ShowDialogError(GetParent(backend_combo_),
                      L"Select different channel numbers for ASIO left and right.");
      return false;
    }
    next.asio_input_left = static_cast<std::int32_t>(input_left);
    next.asio_input_right = static_cast<std::int32_t>(input_right);
    next.asio_output_left = static_cast<std::int32_t>(output_left);
    next.asio_output_right = static_cast<std::int32_t>(output_right);
  }
  settings_ = std::move(next);
  return true;
}

void AudioSettingsDialog::SetControlFont(HWND control) const {
  if (control != nullptr) {
    SendMessageW(control, WM_SETFONT,
                 reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),
                 TRUE);
  }
}

auto AudioSettingsDialog::AddLabel(HWND dialog, const wchar_t* text, int x,
                                   int y, int width, int height) -> HWND {
  auto* label = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                                x, y, width, height, dialog, nullptr, instance_,
                                nullptr);
  SetControlFont(label);
  return label;
}

auto AudioSettingsDialog::AddCombo(HWND dialog, int id, int x, int y, int width,
                                   int height) -> HWND {
  auto* combo = CreateWindowExW(
      WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, x,
      y, width, height, dialog,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
  SetControlFont(combo);
  return combo;
}

}  // namespace solo::app
