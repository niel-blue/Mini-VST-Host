#include <array>
#include <cmath>
#include <cstdint>
#include "audio/mode_processor.h"

class AddProcessor final : public solo::audio::AudioProcessor {
 public:
  AddProcessor(float gain, float offset) : gain_(gain), offset_(offset) {}
  auto Prepare(double, std::int32_t) -> bool override { return true; }
  auto StartProcessing() -> bool override { running_ = true; return true; }
  void StopProcessing() noexcept override { running_ = false; }
  auto Process(const solo::audio::AudioProcessBlock& block) noexcept -> bool override {
    if (!running_) return false;
    for (int i = 0; i < block.num_samples; ++i) {
      block.output_left[i] = block.input_left[i] * gain_ + offset_;
      block.output_right[i] = block.input_right[i] * gain_ + offset_;
    }
    return true;
  }
 private:
  float gain_ = 1;
  float offset_ = 0;
  bool running_ = false;
};

int main() {
  AddProcessor first(2.0f, 0.0f);
  AddProcessor second(1.0f, 3.0f);
  solo::audio::ModeProcessor chain;
  chain.UseMulti({{&first, false}, {&second, false}, {&first, true}});
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing()) return 1;
  std::array<float, 4> input_left{1, 2, 3, 4};
  std::array<float, 4> input_right{4, 3, 2, 1};
  std::array<float, 4> output_left{};
  std::array<float, 4> output_right{};
  auto block = solo::audio::AudioProcessBlock{input_left.data(), input_right.data(),
                                                output_left.data(), output_right.data(), 4, false};
  if (!chain.Process(block) || output_left[0] != 5.0f || output_right[3] != 5.0f) return 2;
  chain.StopProcessing();
  chain.UseMulti({{&first, true}, {&second, false}, {&first, true}});
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing()) return 3;
  if (!chain.Process(block) || output_left[0] != 4.0f || output_right[3] != 4.0f) return 4;
  chain.StopProcessing();
  chain.UseMulti({{&first, true}, {&second, true}, {&first, true}});
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing()) return 5;
  if (!chain.Process(block) || output_left != input_left || output_right != input_right) return 6;
  chain.StopProcessing();
  chain.UseMulti({{&first, false}});
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing()) return 9;
  if (!chain.Process(block)) return 10;
  chain.SetBypass(0, true);
  float previous = 2.0f;
  for (int i = 0; i < 80; ++i) {
    if (!chain.Process(block) || output_left[0] < 1.0f ||
        output_left[0] > previous || previous - output_left[0] > 0.02f) return 11;
    previous = output_left[0];
  }
  if (output_left != input_left || output_right != input_right) return 12;
  chain.SetBypass(0, false);
  previous = 1.0f;
  for (int i = 0; i < 80; ++i) {
    if (!chain.Process(block) || output_left[0] < previous ||
        output_left[0] > 2.0f || output_left[0] - previous > 0.02f) return 13;
    previous = output_left[0];
  }
  if (output_left[0] != 2.0f || output_right[3] != 2.0f) return 14;
  chain.StopProcessing();
  chain.UseMulti({{&first, false}});
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing()) return 15;
  chain.SetPower(false);
  float previous_power = 2.0f;
  for (int i = 0; i < 80; ++i) {
    if (!chain.Process(block) || output_left[0] > previous_power || output_left[0] < 0) return 16;
    previous_power = output_left[0];
  }
  if (output_left != std::array<float, 4>{} || chain.PowerEnabled()) return 17;
  chain.SetPower(true);
  for (int cycle = 0; cycle < 5; ++cycle) {
    for (int i = 0; i < 80; ++i) if (!chain.Process(block)) return 18;
    if (output_left[0] != 2.0f || output_right[3] != 2.0f) return 19;
    chain.SetPower(false);
    for (int i = 0; i < 80; ++i) if (!chain.Process(block)) return 20;
    if (output_left != std::array<float, 4>{}) return 21;
    chain.SetPower(true);
  }
  chain.StopProcessing();
  chain.UseSolo(&first);
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing()) return 7;
  if (!chain.Process(block) || output_left[0] != 2.0f || output_right[3] != 2.0f) return 8;
  chain.StopProcessing();
  // A source replaces its input in ON, adds to it in MIX, and passes it in BYPASS.
  AddProcessor source(0.0f, 3.0f);
  AddProcessor downstream(2.0f, 0.0f);
  chain.UseMulti({{&source, false, true, 0.0f}, {&downstream, false}});
  if (!chain.Prepare(48000.0, 4) || !chain.StartProcessing() || !chain.Process(block)) return 30;
  if (output_left[0] != 8.0f || output_right[0] != 14.0f) return 31;
  chain.SetGain(0, -10.0f);
  for (int i = 0; i < 80; ++i) if (!chain.Process(block)) return 32;
  if (std::abs(output_left[0] - 2.0f * (1.0f + 3.0f * std::pow(10.0f, -0.5f))) > 0.0001f) return 33;
  chain.SetMode(0, true, false);
  for (int i = 0; i < 80; ++i) if (!chain.Process(block)) return 34;
  if (output_left[0] != 2.0f) return 35;
  chain.SetMode(0, false, false);
  chain.SetGain(0, 10.0f);
  for (int i = 0; i < 80; ++i) if (!chain.Process(block)) return 36;
  if (std::abs(output_left[0] - 6.0f * std::pow(10.0f, 0.5f)) > 0.0001f) return 37;
  chain.StopProcessing();
  return 0;
}
