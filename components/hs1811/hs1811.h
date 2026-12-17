#pragma once

#include "protocol.h"
#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif

namespace esphome::hs1811 {

class HS1811 : public Component, public uart::UARTDevice, public Protocol {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

#ifdef USE_BINARY_SENSOR
  void set_presence(binary_sensor::BinarySensor *s) { presence_sensor_ = s; }
#endif
#ifdef USE_SENSOR
  void set_target_distance(sensor::Sensor *s) { distance_sensor_ = s; }
  void set_target_snr(sensor::Sensor *s) { snr_sensor_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_hardware_version(text_sensor::TextSensor *s) { hw_ = s; }
  void set_firmware_version(text_sensor::TextSensor *s) { sw_ = s; }
  void set_status(text_sensor::TextSensor *s) { status_sensor_ = s; }
#endif
#ifdef USE_NUMBER
  void set_number(Setting key, number::Number *n) { numbers_[index(key)] = n; }
#endif

 protected:
  void send_command(const char *command) override;
  void on_presence(int value) override;
  void on_point(float distance, float snr) override;
  void on_setting(Setting key, float value) override;
  void on_version(bool hardware, const char *version) override;
  void on_status(const char *status) override;
  void on_read_error(const char *query) override;

#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *presence_sensor_{nullptr};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *distance_sensor_{nullptr};
  sensor::Sensor *snr_sensor_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *hw_{nullptr};
  text_sensor::TextSensor *sw_{nullptr};
  text_sensor::TextSensor *status_sensor_{nullptr};
#endif
#ifdef USE_NUMBER
  std::array<number::Number *, NUM_SETTINGS> numbers_{};
#endif
};

#ifdef USE_NUMBER
class RadarNumber : public number::Number {
 public:
  RadarNumber(HS1811 *radar, Setting key) : radar_(radar), key_(key) {}

 protected:
  void control(float value) override { radar_->change(key_, value, millis()); }
  HS1811 *radar_;
  Setting key_;
};
#endif

#ifdef USE_BUTTON
enum class ButtonAction : uint8_t { RESTART, READ_CONFIGURATION, FACTORY_RESET };

class RadarButton : public button::Button {
 public:
  RadarButton(HS1811 *radar, ButtonAction action) : radar_(radar), action_(action) {}

 protected:
  void press_action() override {
    switch (action_) {
      case ButtonAction::RESTART: radar_->request_restart(); break;
      case ButtonAction::READ_CONFIGURATION: radar_->request_read(); break;
      case ButtonAction::FACTORY_RESET: radar_->request_factory_reset(); break;
    }
  }
  HS1811 *radar_;
  ButtonAction action_;
};
#endif

}  // namespace esphome::hs1811
