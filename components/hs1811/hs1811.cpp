#include "hs1811.h"
#include "esphome/core/log.h"

namespace esphome::hs1811 {
static const char *const TAG = "hs1811";

void HS1811::setup() {
  bool presence = false, points = false;
#ifdef USE_BINARY_SENSOR
  presence = presence_sensor_ != nullptr;
#endif
#ifdef USE_SENSOR
  points = distance_sensor_ != nullptr || snr_sensor_ != nullptr;
#endif
  begin(millis(), presence, points);
}

void HS1811::loop() {
  const uint32_t now = millis();
  this->read_available([this, now](uint8_t b) { feed(b, now); });
  tick(now);
}

void HS1811::dump_config() {
  ESP_LOGCONFIG(TAG, "HS1811 UART presence radar");
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Presence", presence_sensor_);
#endif
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Distance", distance_sensor_);
  LOG_SENSOR("  ", "SNR", snr_sensor_);
#endif
}

void HS1811::send_command(const char *command) {
  ESP_LOGD(TAG, "TX: %s", command);
  this->write_str(command);
  this->write_str("\r\n");
}

void HS1811::on_presence(int value) {
#ifdef USE_BINARY_SENSOR
  if (presence_sensor_ != nullptr) {
    if (value < 0)
      presence_sensor_->invalidate_state();
    else
      presence_sensor_->publish_state(value != 0);
  }
#endif
}

void HS1811::on_point(float distance, float snr) {
#ifdef USE_SENSOR
  if (distance_sensor_ != nullptr)
    distance_sensor_->publish_state(distance);
  if (snr_sensor_ != nullptr)
    snr_sensor_->publish_state(snr);
#endif
}

void HS1811::on_setting(Setting key, float value) {
#ifdef USE_NUMBER
  if (auto *n = numbers_[index(key)])
    n->publish_state(value);
#endif
}

void HS1811::on_version(bool hardware, const char *version) {
#ifdef USE_TEXT_SENSOR
  if (auto *s = hardware ? hw_ : sw_)
    s->publish_state(version);
#endif
}

void HS1811::on_status(const char *status) {
  ESP_LOGI(TAG, "%s", status);
#ifdef USE_TEXT_SENSOR
  if (status_sensor_ != nullptr)
    status_sensor_->publish_state(status);
#endif
}

void HS1811::on_read_error(const char *query) {
  ESP_LOGW(TAG, "Missing or invalid reply to %s", query);
}

}  // namespace esphome::hs1811
