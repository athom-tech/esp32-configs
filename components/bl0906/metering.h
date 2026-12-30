#pragma once

#include <cmath>
#include <cstdint>

namespace esphome::bl0906 {

inline float power_factor(float voltage, float current, float power) {
  const float apparent_power = voltage * current;
  if (apparent_power <= 0.0f)
    return 0.0f;
  return std::fmin(1.0f, std::fabs(power) / apparent_power);
}

struct EnergyDelta {
  double import_kwh;
  double export_kwh;
};

class PowerIntegrator {
 public:
  void reset() { this->has_sample_ = false; }

  EnergyDelta sample(float power_w, uint32_t now_ms, uint32_t interval_ms) {
    if (!std::isfinite(power_w)) {
      this->reset();
      return {};
    }

    // Unsigned subtraction also covers a millis() rollover.
    const uint32_t elapsed_ms = now_ms - this->last_ms_;
    const double previous_w = this->last_power_w_;
    const bool integrate = this->has_sample_ && elapsed_ms <= 2ULL * interval_ms;
    this->last_ms_ = now_ms;
    this->last_power_w_ = power_w;
    this->has_sample_ = true;
    if (!integrate)
      return {};

    // Trapezoidal integration, converting W·ms to kWh.
    const double scale = elapsed_ms / (2.0 * 3.6e9);
    if (previous_w >= 0 && power_w >= 0)
      return {(previous_w + power_w) * scale, 0.0};
    if (previous_w <= 0 && power_w <= 0)
      return {0.0, -(previous_w + power_w) * scale};

    // At a sign change, each triangle's duration is proportional to its peak.
    const double import_w = previous_w > 0 ? previous_w : power_w;
    const double export_w = previous_w < 0 ? -previous_w : -power_w;
    const double split_scale = scale / (import_w + export_w);
    return {import_w * import_w * split_scale, export_w * export_w * split_scale};
  }

 private:
  uint32_t last_ms_{0};
  float last_power_w_{0.0f};
  bool has_sample_{false};
};

}  // namespace esphome::bl0906
