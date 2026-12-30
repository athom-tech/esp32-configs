#include "bl0906.h"
#include "constants.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::bl0906 {

ESPHOME_LOG_TAG(TAG, "bl0906");

// Channels 5 and 6 skip reserved register addresses.
struct ChannelRegisters {
  uint8_t current;
  uint8_t power;
  uint8_t energy;
};

static constexpr ChannelRegisters CHANNEL_REGISTERS[] = {
    {BL0906_I_1_RMS, BL0906_WATT_1, BL0906_CF_1_CNT}, {BL0906_I_2_RMS, BL0906_WATT_2, BL0906_CF_2_CNT},
    {BL0906_I_3_RMS, BL0906_WATT_3, BL0906_CF_3_CNT}, {BL0906_I_4_RMS, BL0906_WATT_4, BL0906_CF_4_CNT},
    {BL0906_I_5_RMS, BL0906_WATT_5, BL0906_CF_5_CNT}, {BL0906_I_6_RMS, BL0906_WATT_6, BL0906_CF_6_CNT},
};

// The SUM byte is (Addr+Data_L+Data_M+Data_H)&0xFF negated;
constexpr uint8_t bl0906_checksum(const uint8_t address, const DataPacket *data) {
  return (address + data->l + data->m + data->h) ^ 0xFF;
}

void BL0906::loop() {
  this->discard_available();

  if (this->current_stage_ == STAGE_IDLE) {
    // Woken up between cycles to drain the action queue. Go back to sleep.
    this->handle_actions_();
    this->disable_loop();
    return;
  }

  if (this->current_stage_ == STAGE_TEMP) {
    this->read_data_(BL0906_TEMPERATURE, BL0906_TREF, this->temperature_sensor_);
    if (this->has_power_factor_)
      this->voltage_ = this->read_data_(BL0906_V_RMS, BL0906_UREF, this->voltage_sensor_, true);
  } else if (this->current_stage_ >= STAGE_CHANNEL_1 && this->current_stage_ <= STAGE_CHANNEL_6) {
    this->read_channel_(this->current_stage_ - STAGE_CHANNEL_1);
  } else if (this->current_stage_ == STAGE_FREQ) {
    this->read_data_(BL0906_FREQUENCY, BL0906_FREF, this->frequency_sensor_);
    if (!this->has_power_factor_)
      this->read_data_(BL0906_V_RMS, BL0906_UREF, this->voltage_sensor_);
  } else if (this->current_stage_ == STAGE_POWER) {
    // Total power
    this->read_data_(BL0906_WATT_SUM, BL0906_WATT, this->total_power_sensor_);
    // Total Energy
    this->read_data_(BL0906_CF_SUM_CNT, BL0906_CF, this->total_energy_sensor_);
  }
  this->advance_stage_();
  this->handle_actions_();
}

void BL0906::advance_stage_() {
  switch (this->current_stage_) {
    case STAGE_CHANNEL_6:
      this->current_stage_ = STAGE_FREQ;
      break;
    case STAGE_FREQ:
      this->current_stage_ = STAGE_POWER;
      break;
    case STAGE_POWER:
      // Cycle complete; sleep until the next update().
      this->current_stage_ = STAGE_IDLE;
      this->disable_loop();
      break;
    default:
      this->current_stage_ = static_cast<BL0906Stage>(this->current_stage_ + 1);
      break;
  }
}

void BL0906::setup() {
  this->discard_available();
  this->write_array(USR_WRPROT_WRITABLE, sizeof(USR_WRPROT_WRITABLE));
  // Calibration (1: register address; 2: value before calibration; 3: value after calibration)
  this->bias_correction_(BL0906_RMSOS_1, 0.01600, 0);  // Calibration current_1
  this->bias_correction_(BL0906_RMSOS_2, 0.01500, 0);
  this->bias_correction_(BL0906_RMSOS_3, 0.01400, 0);
  this->bias_correction_(BL0906_RMSOS_4, 0.01300, 0);
  this->bias_correction_(BL0906_RMSOS_5, 0.01200, 0);
  this->bias_correction_(BL0906_RMSOS_6, 0.01200, 0);  // Calibration current_6

  this->write_array(USR_WRPROT_ONLYREAD, sizeof(USR_WRPROT_ONLYREAD));

  for (auto &channel : this->channels_) {
    channel.import_energy.restore();
    channel.export_energy.restore();
  }

  // Loop stays idle until the first update() or enqueued action.
  this->disable_loop();
}

void BL0906::update() {
  this->current_stage_ = STAGE_TEMP;
  this->enable_loop();
}

size_t BL0906::enqueue_action_(ActionCallbackFuncPtr function) {
  this->action_queue_.push_back(function);
  // Ensure the queue is serviced even if the read cycle has already completed.
  this->enable_loop();
  return this->action_queue_.size();
}

void BL0906::handle_actions_() {
  if (this->action_queue_.empty()) {
    return;
  }
  ActionCallbackFuncPtr ptr_func = nullptr;
  for (size_t i = 0; i < this->action_queue_.size(); i++) {
    ptr_func = this->action_queue_[i];
    if (ptr_func) {
      ESP_LOGI(TAG, "HandleActionCallback[%zu]", i);
      (this->*ptr_func)();
    }
  }

  this->discard_available();

  this->action_queue_.clear();
}

// Reset energy
void BL0906::reset_energy_() {
  this->write_array(BL0906_INIT[0], 6);
  delay(1);
  this->flush();

  bool reset_counters = false;
  for (auto &channel : this->channels_) {
    if (!channel.has_directional_energy())
      continue;
    channel.integrator.reset();
    channel.import_energy.reset();
    channel.export_energy.reset();
    reset_counters = true;
  }
  // A manual reset should survive an immediate reboot, even with deferred flash writes.
  if (reset_counters && !global_preferences->sync())
    ESP_LOGW(TAG, "Failed to persist energy reset");
}

void BL0906::EnergyCounter::restore() {
  if (this->sensor == nullptr)
    return;
  this->preference = this->sensor->make_entity_preference<double>();
  if (!this->preference.load(&this->kwh) || !std::isfinite(this->kwh) || this->kwh < 0)
    this->kwh = 0.0;
  this->sensor->publish_state(this->kwh);
}

void BL0906::EnergyCounter::add(double delta) {
  if (this->sensor == nullptr)
    return;
  if (delta > 0) {
    this->kwh += delta;
    if (!this->preference.save(&this->kwh))
      ESP_LOGW(TAG, "Failed to save directional energy");
  }
  this->sensor->publish_state(this->kwh);
}

void BL0906::EnergyCounter::reset() {
  if (this->sensor == nullptr)
    return;
  this->kwh = 0.0;
  if (!this->preference.save(&this->kwh))
    ESP_LOGW(TAG, "Failed to save energy reset");
  this->sensor->publish_state(0.0f);
}

void BL0906::read_channel_(uint8_t index) {
  auto &channel = this->channels_[index];
  const auto &reg = CHANNEL_REGISTERS[index];
  // Read dependencies even if the corresponding base entities are not configured.
  const bool need_power = channel.power_factor || channel.import_power || channel.export_power ||
                          channel.has_directional_energy();
  const float current = this->read_data_(reg.current, BL0906_IREF, channel.current, channel.power_factor != nullptr);
  const float power = this->read_data_(reg.power, BL0906_PREF, channel.power, need_power);
  if (std::isfinite(power)) {
    if (channel.has_directional_energy()) {
      const auto delta = channel.integrator.sample(power, millis(), this->get_update_interval());
      channel.import_energy.add(delta.import_kwh);
      channel.export_energy.add(delta.export_kwh);
    }
    if (channel.import_power != nullptr)
      channel.import_power->publish_state(power > 0.0f ? power : 0.0f);
    if (channel.export_power != nullptr)
      channel.export_power->publish_state(power < 0.0f ? -power : 0.0f);
    if (channel.power_factor != nullptr && std::isfinite(this->voltage_) && std::isfinite(current))
      channel.power_factor->publish_state(power_factor(this->voltage_, current, power));
  } else {
    // Never integrate across an invalid power frame.
    channel.integrator.reset();
  }
  this->read_data_(reg.energy, BL0906_EREF, channel.energy);
}

// Return the unfiltered reading for calculations within this poll. Never reuse a stale sensor state.
float BL0906::read_data_(uint8_t address, float reference, sensor::Sensor *sensor, bool required) {
  if (sensor == nullptr && !required)
    return NAN;

  DataPacket buffer;
  this->write_byte(BL0906_READ_COMMAND);
  this->write_byte(address);
  if (!this->read_array(reinterpret_cast<uint8_t *>(&buffer), sizeof(buffer) - 1)) {
    ESP_LOGW(TAG, "Read failed at 0x%02X", address);
    return NAN;
  }
  if (bl0906_checksum(address, &buffer) != buffer.checksum) {
    ESP_LOGW(TAG, "Invalid checksum at 0x%02X", address);
    this->discard_available();
    return NAN;
  }

  const uint32_t raw = encode_uint24(buffer.h, buffer.m, buffer.l);
  float value;
  if (address == BL0906_TEMPERATURE) {
    value = (static_cast<float>(raw) - 64) * 12.5f / 59 - 40;
  } else if (address == BL0906_FREQUENCY) {
    if (raw == 0)
      return NAN;
    value = reference / raw;
  } else if (address == BL0906_WATT_SUM || (address >= BL0906_WATT_1 && address <= BL0906_WATT_6)) {
    // Signed 24-bit active power, including reverse flow.
    value = (static_cast<int32_t>(raw << 8) >> 8) * reference;
  } else {
    value = raw * reference;
  }
  if (sensor != nullptr)
    sensor->publish_state(value);
  return value;
}

// RMS offset correction
void BL0906::bias_correction_(uint8_t address, float measurements, float correction) {
  DataPacket data;
  float ki = 12875 * 1 * (5.1 + 5.1) * 1000 / 2000 / 1.097;  // Current coefficient
  float i_rms0 = measurements * ki;
  float i_rms = correction * ki;
  int32_t value = (i_rms * i_rms - i_rms0 * i_rms0) / 256;
  data.l = value & 0xFF;
  data.m = (value >> 8) & 0xFF;
  data.h = (value >> 16) & 0xFF;
  data.address = bl0906_checksum(address, &data);
  ESP_LOGV(TAG, "RMSOS:%02X%02X%02X%02X%02X%02X", BL0906_WRITE_COMMAND, address, data.l, data.m, data.h, data.address);
  this->write_byte(BL0906_WRITE_COMMAND);
  this->write_byte(address);
  this->write_byte(data.l);
  this->write_byte(data.m);
  this->write_byte(data.h);
  this->write_byte(data.address);
}

void BL0906::dump_config() {
  ESP_LOGCONFIG(TAG, "BL0906:");
  LOG_SENSOR("  ", "Voltage", this->voltage_sensor_);

  for (uint8_t i = 0; i < 6; i++) {
    const auto &channel = this->channels_[i];
    if (!channel.current && !channel.power && !channel.energy && !channel.power_factor && !channel.import_power &&
        !channel.export_power && !channel.has_directional_energy())
      continue;
    ESP_LOGCONFIG(TAG, "  Channel %u:", i + 1);
    LOG_SENSOR("    ", "Current", channel.current);
    LOG_SENSOR("    ", "Power", channel.power);
    LOG_SENSOR("    ", "Energy", channel.energy);
    LOG_SENSOR("    ", "Power Factor", channel.power_factor);
    LOG_SENSOR("    ", "Import Power", channel.import_power);
    LOG_SENSOR("    ", "Export Power", channel.export_power);
    LOG_SENSOR("    ", "Import Energy", channel.import_energy.sensor);
    LOG_SENSOR("    ", "Export Energy", channel.export_energy.sensor);
  }

  LOG_SENSOR("  ", "Total Power", this->total_power_sensor_);
  LOG_SENSOR("  ", "Total Energy", this->total_energy_sensor_);
  LOG_SENSOR("  ", "Frequency", this->frequency_sensor_);
  LOG_SENSOR("  ", "Temperature", this->temperature_sensor_);
}

}  // namespace esphome::bl0906
