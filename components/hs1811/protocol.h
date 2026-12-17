#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome::hs1811 {

enum class Setting : uint8_t {
  MAX_DISTANCE, RANGE_REDUCTION, MAINTAIN_SENSITIVITY, TRIGGER_SENSITIVITY,
  DETECTION_DELAY, FADING_TIME, INHIBIT_TIME, COUNT
};
constexpr size_t index(Setting s) { return static_cast<size_t>(s); }
constexpr size_t NUM_SETTINGS = index(Setting::COUNT);

// No ESPHome dependencies here: the same state machine runs in the UART replay tests.
class Protocol {
 public:
  void set_auto_configure(bool value) { this->auto_configure_ = value; }
  void set_config_debounce(uint32_t ms) { this->debounce_ms_ = ms; }
  void begin(uint32_t now, bool need_presence, bool need_points);
  void feed(uint8_t byte, uint32_t now);
  void tick(uint32_t now);
  void change(Setting key, float value, uint32_t now);
  void request_read() { this->refresh_ = true; }
  void request_restart() {
    if (factory_reset_ == FactoryReset::NONE)
      restart_ = true;
  }
  void request_factory_reset();

 protected:
  virtual void send_command(const char *command) = 0;
  virtual void on_presence(int value) = 0;  // -1 = unknown
  virtual void on_point(float distance, float snr) = 0;
  virtual void on_setting(Setting key, float value) = 0;
  virtual void on_version(bool hardware, const char *version) = 0;
  virtual void on_status(const char *status) = 0;
  virtual void on_read_error(const char *) {}

 private:
  enum class Phase { BOOT, READ, IDLE, WRITE };
  enum class FactoryReset { NONE, QUEUED, ACTIVE };
  enum Command : uint8_t {
    RANGE, REDUCTION, SENSITIVITY, LATENCY, INHIBIT, PRESENCE_OUT, POINT_OUT, HW, SW,
    READ_COUNT, STOP, SAVE, START, RESET_CFG, REBOOT
  };
  struct Output {
    bool enabled{false};
    float seconds{0};
    bool active() const { return enabled && seconds >= 0.025f && seconds <= 1500; }
  };
  using Values = std::array<float, NUM_SETTINGS>;
  void boot_(uint32_t now);
  void start_read_(uint32_t now);
  void finish_read_(uint32_t now);
  void start_write_(uint32_t now, bool configure_outputs);
  void issue_(uint32_t now);
  void complete_(bool ok, uint32_t now);
  bool response_(const char *line);
  void line_(const char *line, uint32_t now);
  void report_(char *frame, uint32_t now);
  void clear_point_();
  void publish_settings_();
  void status_(const char *s);
  void idle_status_();
  bool valid_(Setting key) const;
  void enqueue_(Command cmd) { commands_[count_++] = cmd; }

  Phase phase_{Phase::BOOT};
  FactoryReset factory_reset_{FactoryReset::NONE};
  std::array<Command, READ_COUNT> commands_{};
  size_t pos_{0}, count_{0};
  bool waiting_{false}, have_response_{false}, verifying_{false}, failed_{false};
  bool auto_configure_{true}, need_presence_{false}, need_points_{false}, tried_output_{false};
  bool refresh_{false}, restart_{false}, pending_{false};
  uint32_t debounce_ms_{2000}, changed_at_{0}, phase_at_{0}, sent_at_{0}, last_read_{0};
  Values actual_{}, requested_{}, deferred_{};
  std::array<bool, NUM_SETTINGS> deferred_keys_{};
  std::array<bool, NUM_SETTINGS> verify_{};
  float near_{0};
  std::array<bool, READ_COUNT> valid_read_{};
  std::array<Output, 2> outputs_{};
  std::array<float, 4> reply_{};
  char version_[96]{};
  char frame_[160]{};
  size_t length_{0};
  bool dropping_{false};
  const char *status_text_{""};
  uint32_t last_presence_{0}, last_point_{0}, timeout_ms_{5000};
  int presence_{-1};
  bool point_{false}, timed_out_{false};
  float distance_{0}, snr_{0};
};

}  // namespace esphome::hs1811
