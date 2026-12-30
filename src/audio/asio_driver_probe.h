#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace solo::audio {

struct AsioChannelCapability {
  std::int32_t index = -1;
  std::string name;
};

struct AsioDriverCapabilities {
  bool success = false;
  std::string error;
  std::vector<AsioChannelCapability> input_channels;
  std::vector<AsioChannelCapability> output_channels;
  std::vector<double> sample_rates;
  std::int32_t minimum_buffer_size = 0;
  std::int32_t maximum_buffer_size = 0;
  std::int32_t preferred_buffer_size = 0;
  std::int32_t buffer_granularity = 0;
};

struct AsioControlPanelResult {
  bool success = false;
  std::string error;
};

// Opens only the selected driver, reads its static capabilities, and closes
// it before returning. It never creates ASIO buffers or starts callbacks.
auto ProbeAsioDriver(const std::string& driver_id,
                     const std::string& driver_name, void* system_window)
    -> AsioDriverCapabilities;

// Opens the selected driver only for its native control panel. No audio
// buffers or callbacks are created, and the driver is closed before return.
auto ShowAsioControlPanel(const std::string& driver_id,
                          const std::string& driver_name, void* system_window)
    -> AsioControlPanelResult;

}  // namespace solo::audio
