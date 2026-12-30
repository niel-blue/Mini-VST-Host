#include "audio/external_output_buffer.h"
#include <array>
#include <cmath>
#include <iostream>

int main() {
  // Simulate two hardware clocks for two minutes in each direction. ASIO
  // produces 192-frame blocks, while WASAPI consumes 480-frame blocks.
  for (const double drift : {-0.001, 0.0, 0.001}) {
    solo::audio::ExternalOutputBuffer queue;
    queue.Reset(32768, 1920);
    std::array<float, 192> left, right;
    std::array<float, 960> output;
    std::uint64_t position = 0;
    double next_input = 0;
    for (int block = 0; block < 12000; ++block) {
      const double time = block * 0.01;
      while (next_input <= time) {
        for (std::size_t i = 0; i < left.size(); ++i) {
          left[i] = static_cast<float>(0.2 * std::sin((position++) * 0.05));
          right[i] = -left[i];
        }
        queue.Push(left.data(), right.data(), left.size());
        next_input += 192.0 / (48000 * (1 + drift));
      }
      queue.Render(output.data(), 480);
      double energy = 0;
      for (std::size_t i = 0; i < output.size(); i += 2) {
        if (!std::isfinite(output[i]) || std::abs(output[i] + output[i+1]) > 1e-6) return 1;
        energy += output[i] * output[i];
      }
      if (block > 50 && energy < 1.0) {
        std::cerr << "Dropout at clock drift " << drift << ", block " << block << '\n';
        return 2;
      }
    }
    // Recovery from both a disconnected producer and a full queue.
    for (int i = 0; i < 30; ++i) queue.Render(output.data(), 480);
    for (int i = 0; i < 200; ++i) queue.Push(left.data(), right.data(), left.size());
    queue.Render(output.data(), 480);
    double energy = 0;
    for (auto value : output) energy += value * value;
    if (energy < 1.0) return 3;
  }
  std::cout << "PASS: independent clocks, stereo, underrun/overflow recovery\n";
}
