#pragma once

#include "metering.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#include <vector>

// https://www.belling.com.cn/media/file_object/bel_product/BL0906/datasheet/BL0906_V1.02_cn.pdf
// https://www.belling.com.cn/media/file_object/bel_product/BL0906/guide/BL0906%20APP%20Note_V1.02.pdf

namespace esphome::bl0906 {

// Stage values for the read state machine. After STAGE_CHANNEL_6 the state machine
// jumps to the two sentinel stages below, then to STAGE_IDLE which marks the cycle
// as complete and disables the loop.
enum BL0906Stage : uint8_t {
  STAGE_TEMP = 0,       // chip temperature and shared voltage for power factor
  STAGE_CHANNEL_1 = 1,  // per-phase current + power + energy
  STAGE_CHANNEL_2 = 2,
  STAGE_CHANNEL_3 = 3,
  STAGE_CHANNEL_4 = 4,
  STAGE_CHANNEL_5 = 5,
  STAGE_CHANNEL_6 = 6,
  STAGE_FREQ = UINT8_MAX - 2,   // frequency + voltage if not already sampled
  STAGE_POWER = UINT8_MAX - 1,  // total power + total energy
  STAGE_IDLE = UINT8_MAX,       // cycle complete
};

struct DataPacket {  // NOLINT(altera-struct-pack-align)
  uint8_t l{0};
  uint8_t m{0};
  uint8_t h{0};
  uint8_t checksum;  // checksum
  uint8_t address;
} __attribute__((packed));

class BL0906;

using ActionCallbackFuncPtr = void (BL0906::*)();

class BL0906 final : public PollingComponent, public uart::UARTDevice {
  SUB_SENSOR(voltage)
  SUB_SENSOR(total_power)
  SUB_SENSOR(total_energy)
  SUB_SENSOR(frequency)
  SUB_SENSOR(temperature)

 public:
  void set_current_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].current = s; }
  void set_power_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].power = s; }
  void set_energy_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].energy = s; }
  void set_power_factor_sensor(uint8_t i, sensor::Sensor *s) {
    this->channels_[i].power_factor = s;
    this->has_power_factor_ = true;
  }
  void set_import_power_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].import_power = s; }
  void set_export_power_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].export_power = s; }
  void set_import_energy_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].import_energy.sensor = s; }
  void set_export_energy_sensor(uint8_t i, sensor::Sensor *s) { this->channels_[i].export_energy.sensor = s; }

  void loop() override;
  void update() override;
  void setup() override;
  void dump_config() override;

  /// Queue an energy counter reset for the next poll
  void reset_energy() { this->enqueue_action_(&BL0906::reset_energy_); }

 protected:
  void reset_energy_();

  float read_data_(uint8_t address, float reference, sensor::Sensor *sensor, bool required = false);
  void read_channel_(uint8_t index);

  void bias_correction_(uint8_t address, float measurements, float correction);

  BL0906Stage current_stage_{STAGE_IDLE};
  void advance_stage_();
  size_t enqueue_action_(ActionCallbackFuncPtr function);
  void handle_actions_();

 private:
  struct EnergyCounter {
    sensor::Sensor *sensor{nullptr};
    ESPPreferenceObject preference;
    double kwh{0.0};

    void restore();
    void add(double delta);
    void reset();
  };

  struct Channel {
    sensor::Sensor *current{nullptr};
    sensor::Sensor *power{nullptr};
    sensor::Sensor *energy{nullptr};
    sensor::Sensor *power_factor{nullptr};
    sensor::Sensor *import_power{nullptr};
    sensor::Sensor *export_power{nullptr};
    EnergyCounter import_energy;
    EnergyCounter export_energy;
    PowerIntegrator integrator;

    bool has_directional_energy() const { return this->import_energy.sensor || this->export_energy.sensor; }
  };

  Channel channels_[6]{};
  bool has_power_factor_{false};
  float voltage_{0.0f};
  std::vector<ActionCallbackFuncPtr> action_queue_{};
};

}  // namespace esphome::bl0906
