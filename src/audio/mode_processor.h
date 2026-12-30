#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "audio/audio_processor.h"


namespace solo::audio {

// Chain edits require a stopped callback; bypass targets may change while running.
class ModeProcessor final : public AudioProcessor {
 public:
  struct Slot {
    AudioProcessor* host = nullptr;
    bool bypass = false;
    bool mix = false;
    float output_gain_db = 0.0f;
  };
  void UseSolo(AudioProcessor* host) noexcept {
    solo_ = host;
    multi_ = false;
    std::vector<Slot>().swap(slots_);
    mode_targets_.clear(); gain_targets_.clear();
    wet_.clear(); dry_.clear(); gains_.clear();
    std::vector<float>().swap(scratch_[0]);
    std::vector<float>().swap(scratch_[1]);
  }
  void UseMulti(std::vector<Slot> slots) {
    slots_ = std::move(slots);
    multi_ = true;
    mode_targets_.clear(); gain_targets_.clear();
    wet_.clear(); dry_.clear(); gains_.clear();
    for (std::size_t index = 0; index < slots_.size(); ++index) {
      const auto& slot = slots_[index];
      mode_targets_.push_back(std::make_unique<std::atomic<int>>(slot.bypass ? 1 : slot.mix ? 2 : 0));
      const float gain = GainFromDb(slot.output_gain_db);
      gain_targets_.push_back(std::make_unique<std::atomic<float>>(gain));
      wet_.push_back(slot.bypass ? 0.0f : 1.0f);
      dry_.push_back(slot.bypass || slot.mix ? 1.0f : 0.0f);
      gains_.push_back(gain);
    }
  }
  void SetBypass(std::size_t index, bool bypass) noexcept {
    SetMode(index, bypass, false);
  }
  void SetMode(std::size_t index, bool bypass, bool mix) noexcept {
    if (index < mode_targets_.size())
      mode_targets_[index]->store(bypass ? 1 : mix ? 2 : 0, std::memory_order_relaxed);
  }
  void SetGain(std::size_t index, float db) noexcept {
    if (index < gain_targets_.size())
      gain_targets_[index]->store(GainFromDb(db), std::memory_order_relaxed);
  }
  void SetPower(bool enabled) noexcept { power_.store(enabled, std::memory_order_relaxed); }
  [[nodiscard]] auto PowerEnabled() const noexcept -> bool { return power_.load(std::memory_order_relaxed); }
  [[nodiscard]] auto IsMulti() const noexcept -> bool { return multi_; }
  [[nodiscard]] auto HasPlugin() const noexcept -> bool {
    return multi_ ? !slots_.empty() : solo_ != nullptr;
  }
  [[nodiscard]] auto LastError() const -> const std::string& override { return error_; }
  auto Prepare(double rate, std::int32_t frames) -> bool override {
    StopProcessing();
    error_.clear();
    if (!HasPlugin() || frames <= 0) { error_ = "No processor is loaded."; return false; }
    power_step_ = static_cast<float>(1.0 / std::max(1.0, rate * 0.005));
    power_gain_ = PowerEnabled() ? 1.0f : 0.0f;
    if (!multi_) return solo_->Prepare(rate, frames);
    fade_step_ = static_cast<float>(1.0 / std::max(1.0, rate * 0.005));
    for (std::size_t i = 0; i < wet_.size(); ++i) {
      const int mode = mode_targets_[i]->load(std::memory_order_relaxed);
      wet_[i] = mode == 1 ? 0.0f : 1.0f;
      dry_[i] = mode == 0 ? 0.0f : 1.0f;
      gains_[i] = gain_targets_[i]->load(std::memory_order_relaxed);
    }
    scratch_[0].resize(static_cast<std::size_t>(frames) * 2);
    scratch_[1].resize(static_cast<std::size_t>(frames) * 2);
    for (auto& slot : slots_) {
      if (slot.host == nullptr || !slot.host->Prepare(rate, frames)) {
        error_ = slot.host ? slot.host->LastError() : "Invalid chain slot.";
        StopProcessing();
        return false;
      }
    }
    return true;
  }
  auto StartProcessing() -> bool override {
    if (!multi_) return solo_ && solo_->StartProcessing();
    for (auto& slot : slots_) {
      if (!slot.host->StartProcessing()) {
        error_ = slot.host->LastError();
        StopProcessing();
        return false;
      }
    }
    return true;
  }
  void StopProcessing() noexcept override {
    if (!multi_) {
      if (solo_) solo_->StopProcessing();
      return;
    }
    for (auto& slot : slots_) if (slot.host) slot.host->StopProcessing();
  }
  auto Process(const AudioProcessBlock& block) noexcept -> bool override {
    if (block.num_samples <= 0 || !block.output_left || !block.output_right) return false;
    const float target = PowerEnabled() ? 1.0f : 0.0f;
    if (target == 0.0f && power_gain_ == 0.0f) {
      std::fill_n(block.output_left, block.num_samples, 0.0f);
      std::fill_n(block.output_right, block.num_samples, 0.0f);
      return true;
    }
    if (!ProcessEnabled(block)) return false;
    if (target == 1.0f && power_gain_ == 1.0f) return true;
    for (int i = 0; i < block.num_samples; ++i) {
      power_gain_ += std::clamp(target - power_gain_, -power_step_, power_step_);
      block.output_left[i] *= power_gain_;
      block.output_right[i] *= power_gain_;
    }
    return true;
  }
 private:
  auto ProcessEnabled(const AudioProcessBlock& block) noexcept -> bool {
    if (!multi_) return solo_ && solo_->Process(block);
    if (block.num_samples <= 0 || block.output_left == nullptr ||
        block.output_right == nullptr ||
        static_cast<std::size_t>(block.num_samples) * 2 > scratch_[0].size()) return false;
    const float* left = block.input_left;
    const float* right = block.input_right;
    int next = 0;
    bool silent = block.input_silent;
    for (std::size_t index = 0; index < slots_.size(); ++index) {
      const auto& slot = slots_[index];
      const int mode = mode_targets_[index]->load(std::memory_order_relaxed);
      const float target = mode == 1 ? 0.0f : 1.0f;
      const float dry_target = mode == 0 ? 0.0f : 1.0f;
      const float gain_target = gain_targets_[index]->load(std::memory_order_relaxed);
      if (!slot.host || (target == 0.0f && wet_[index] == 0.0f)) continue;
      float* out_left = scratch_[next].data();
      float* out_right = scratch_[next].data() + scratch_[next].size() / 2;
      if (!slot.host->Process({left, right, out_left, out_right, block.num_samples, silent})) return false;
      for (int sample = 0; sample < block.num_samples; ++sample) {
        auto& wet = wet_[index];
        wet += std::clamp(target - wet, -fade_step_, fade_step_);
        auto& dry = dry_[index];
        dry += std::clamp(dry_target - dry, -fade_step_, fade_step_);
        auto& gain = gains_[index];
        const float gain_step = 2.84605f * fade_step_;
        gain += std::clamp(gain_target - gain, -gain_step, gain_step);
        const float dry_left = left ? left[sample] : 0.0f;
        const float dry_right = right ? right[sample] : 0.0f;
        out_left[sample] = dry * dry_left + (wet == 0.0f ? 0.0f : wet * gain * out_left[sample]);
        out_right[sample] = dry * dry_right + (wet == 0.0f ? 0.0f : wet * gain * out_right[sample]);
      }
      left = out_left;
      right = out_right;
      next = 1 - next;
      silent = false;
    }
    if (left != block.output_left) {
      if (left) std::copy_n(left, block.num_samples, block.output_left);
      else std::fill_n(block.output_left, block.num_samples, 0.0F);
      if (right) std::copy_n(right, block.num_samples, block.output_right);
      else std::fill_n(block.output_right, block.num_samples, 0.0F);
    }
    return true;
  }
 private:
  static float GainFromDb(float db) noexcept {
    return std::pow(10.0f, (std::isfinite(db) ? std::clamp(db, -10.0f, 10.0f) : 0.0f) / 20.0f);
  }
  AudioProcessor* solo_ = nullptr;
  std::vector<Slot> slots_;
  std::vector<float> scratch_[2];
  std::string error_;

  bool multi_ = false;
  std::atomic<bool> power_{true};
  float power_gain_ = 1.0f;
  float power_step_ = 1.0f;
  std::vector<std::unique_ptr<std::atomic<int>>> mode_targets_;
  std::vector<std::unique_ptr<std::atomic<float>>> gain_targets_;
  std::vector<float> dry_, gains_;
  std::vector<float> wet_;
  float fade_step_ = 1.0f;
};

}  // namespace solo::audio
