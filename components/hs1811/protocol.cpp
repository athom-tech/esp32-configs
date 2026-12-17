#include "protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace esphome::hs1811 {
namespace {
constexpr uint32_t BOOT_MS = 5000;
constexpr uint32_t READ_RETRY_MS = 30000;
constexpr size_t FAR = index(Setting::MAX_DISTANCE);
constexpr size_t INSET = index(Setting::RANGE_REDUCTION);
constexpr size_t HOLD = index(Setting::MAINTAIN_SENSITIVITY);
constexpr size_t TRIGGER = index(Setting::TRIGGER_SENSITIVITY);
constexpr size_t CONFIRM = index(Setting::DETECTION_DELAY);
constexpr size_t FADE = index(Setting::FADING_TIME);
constexpr size_t BLOCK = index(Setting::INHIBIT_TIME);
constexpr const char *QUERIES[] = {
    "getRange", "getRangeReduced", "getSensitivity", "getLatency", "getInhibit",
    "getUartOutput 1", "getUartOutput 2", "getHWV", "getSWV",
};

const char *skip_spaces(const char *s) {
  while (*s == ' ' || *s == '\t')
    ++s;
  return s;
}

bool parse_value(const char *&s, float &v) {
  s = skip_spaces(s);
  char *end;
  v = std::strtof(s, &end);
  if (s == end || !std::isfinite(v))
    return false;
  s = end;
  return true;
}

bool between(float value, float low, float high) { return value >= low && value <= high; }
bool sensitivity(float value) { return between(value, 0, 9) && std::floor(value) == value; }
bool different(float a, float b) { return std::fabs(a - b) > 0.0001f; }
}  // namespace

void Protocol::begin(uint32_t now, bool need_presence, bool need_points) {
  need_presence_ = need_presence || need_points;
  need_points_ = need_points;
  boot_(now);
}

void Protocol::boot_(uint32_t now) {
  phase_ = Phase::BOOT;
  phase_at_ = now;
  waiting_ = pending_ = verifying_ = false;
  deferred_keys_.fill(false);
  valid_read_.fill(false);
  length_ = 0;
  dropping_ = false;
  presence_ = -1;
  timed_out_ = false;
  on_presence(-1);
  clear_point_();
  status_("Initializing");
}

void Protocol::status_(const char *s) {
  if (std::strcmp(status_text_, s) != 0) {
    status_text_ = s;
    on_status(s);
  }
}

void Protocol::idle_status_() {
  if (timed_out_)
    status_("Communication timeout");
  else if (failed_)
    status_("Configuration error");
  else if (pending_)
    status_("Pending changes");
  else if ((need_presence_ && valid_read_[PRESENCE_OUT] && !outputs_[0].active()) ||
           (need_points_ && valid_read_[POINT_OUT] && !outputs_[1].active()))
    status_("Output disabled or passive");
  else if (std::find(valid_read_.begin(), valid_read_.end(), false) != valid_read_.end())
    status_("Incomplete readback");
  else if (need_presence_ && presence_ < 0)
    status_("Waiting for data");
  else
    status_("Online");
}

void Protocol::clear_point_() {
  if (point_) {
    point_ = false;
    on_point(NAN, NAN);
  }
}

void Protocol::request_factory_reset() {
  if (factory_reset_ != FactoryReset::NONE)
    return;
  // Finish the current transaction, but never replay older edits over the defaults.
  factory_reset_ = FactoryReset::QUEUED;
  restart_ = pending_ = false;
  deferred_keys_.fill(false);
}

void Protocol::tick(uint32_t now) {
  if (phase_ == Phase::BOOT) {
    if (now - phase_at_ >= BOOT_MS) {
      last_presence_ = now;
      start_read_(now);
    }
    return;
  }
  if (phase_ != Phase::WRITE) {
    if (point_ && now - last_point_ > timeout_ms_)
      clear_point_();
    if (need_presence_ && !timed_out_ && now - last_presence_ > timeout_ms_) {
      presence_ = -1;
      timed_out_ = true;
      on_presence(-1);
      clear_point_();
      if (phase_ == Phase::IDLE)
        idle_status_();
    }
  }
  if (phase_ == Phase::IDLE) {
    if (factory_reset_ == FactoryReset::QUEUED) {
      factory_reset_ = FactoryReset::ACTIVE;
      failed_ = tried_output_ = false;
      pos_ = count_ = 0;
      enqueue_(STOP);
      enqueue_(RESET_CFG);
      enqueue_(SAVE);
      enqueue_(REBOOT);
      phase_ = Phase::WRITE;
      phase_at_ = now;
      status_("Restoring factory settings");
    } else if (pending_) {
      if (now - changed_at_ >= debounce_ms_)
        start_write_(now, false);
    } else if (restart_) {
      restart_ = false;
      failed_ = tried_output_ = false;
      send_command("resetSystem 0");
      boot_(now);
    } else if (refresh_ || ((timed_out_ || !valid_read_[RANGE] || !valid_read_[PRESENCE_OUT] ||
                            (need_points_ && !valid_read_[POINT_OUT])) && now - last_read_ >= READ_RETRY_MS)) {
      failed_ = false;
      start_read_(now);
    }
    return;
  }
  if (waiting_) {
    const uint32_t timeout = commands_[pos_] == SAVE ? 4000 : 1500;
    if (now - sent_at_ >= timeout)
      complete_(false, now);
  } else if (now - phase_at_ >= 50) {
    issue_(now);
  }
}

void Protocol::start_read_(uint32_t now) {
  phase_ = Phase::READ;
  phase_at_ = last_read_ = now;
  pos_ = count_ = 0;
  refresh_ = waiting_ = false;
  valid_read_.fill(false);
  for (uint8_t i = 0; i < READ_COUNT; ++i)
    enqueue_(static_cast<Command>(i));
  status_(verifying_ ? "Verifying" : "Reading configuration");
}

bool Protocol::valid_(Setting key) const {
  switch (key) {
    case Setting::MAX_DISTANCE:
    case Setting::RANGE_REDUCTION: return valid_read_[RANGE] && valid_read_[REDUCTION];
    case Setting::MAINTAIN_SENSITIVITY:
    case Setting::TRIGGER_SENSITIVITY: return valid_read_[SENSITIVITY];
    case Setting::DETECTION_DELAY:
    case Setting::FADING_TIME: return valid_read_[LATENCY];
    case Setting::INHIBIT_TIME: return valid_read_[INHIBIT];
    default: return false;
  }
}

void Protocol::publish_settings_() {
  for (size_t i = 0; i < NUM_SETTINGS; ++i) {
    auto key = static_cast<Setting>(i);
    if (valid_(key))
      on_setting(key, actual_[i]);
  }
}

void Protocol::finish_read_(uint32_t now) {
  if (verifying_) {
    for (size_t i = 0; i < NUM_SETTINGS; ++i)
      if (verify_[i] && (!valid_(static_cast<Setting>(i)) || different(actual_[i], requested_[i])))
        failed_ = true;
  }
  verifying_ = false;
  requested_ = actual_;
  publish_settings_();
  timeout_ms_ = 5000;
  if (valid_read_[PRESENCE_OUT] && outputs_[0].active())
    timeout_ms_ = std::max<uint32_t>(5000, static_cast<uint32_t>(outputs_[0].seconds * 3000));
  const bool known = valid_read_[PRESENCE_OUT] && (!need_points_ || valid_read_[POINT_OUT]);
  const bool missing = need_presence_ && (!outputs_[0].active() || (need_points_ && !outputs_[1].active()));
  // A failed verification must never cause an endless Flash write loop.
  if (factory_reset_ == FactoryReset::QUEUED) {
    phase_ = Phase::IDLE;
    return;
  }
  if (auto_configure_ && known && missing && !tried_output_ && !failed_) {
    tried_output_ = true;
    start_write_(now, true);
    return;
  }
  if (tried_output_ && known && missing)
    failed_ = true;
  factory_reset_ = FactoryReset::NONE;
  phase_ = Phase::IDLE;
  // Never change a transaction that's already in flight. Merge newer HA edits
  // with the values actually read back, including the other half of each pair.
  for (size_t i = 0; i < NUM_SETTINGS; ++i) {
    if (deferred_keys_[i] && valid_(static_cast<Setting>(i)) && !failed_) {
      requested_[i] = deferred_[i];
      pending_ = true;
    }
  }
  deferred_keys_.fill(false);
  idle_status_();
}

void Protocol::change(Setting key, float value, uint32_t now) {
  if (index(key) >= NUM_SETTINGS || !std::isfinite(value) || phase_ == Phase::BOOT ||
      factory_reset_ != FactoryReset::NONE)
    return;
  if (phase_ != Phase::IDLE) {
    deferred_[index(key)] = value;
    deferred_keys_[index(key)] = true;
    changed_at_ = now;
    return;
  }
  if (!valid_(key)) {
    status_("Read configuration first");
    return;
  }
  requested_[index(key)] = value;
  pending_ = true;
  changed_at_ = now;
  status_("Pending changes");
}

void Protocol::start_write_(uint32_t now, bool configure_outputs) {
  pending_ = false;
  pos_ = count_ = 0;
  failed_ = false;
  enqueue_(STOP);
  for (size_t i = 0; i < NUM_SETTINGS; ++i)
    verify_[i] = different(actual_[i], requested_[i]);
  if (configure_outputs) {
    if (!outputs_[0].active())
      enqueue_(PRESENCE_OUT);
    if (need_points_ && !outputs_[1].active())
      enqueue_(POINT_OUT);
  } else {
    const auto &v = requested_;
    if (((verify_[FAR] || verify_[INSET]) &&
         ((verify_[FAR] && !between(v[FAR], 2.4f, 10)) || v[FAR] <= near_ ||
          !between(v[INSET], 0, 12) || v[INSET] > v[FAR] - near_ + 0.0001f)) ||
        ((verify_[HOLD] || verify_[TRIGGER]) && (!sensitivity(v[HOLD]) || !sensitivity(v[TRIGGER]))) ||
        ((verify_[CONFIRM] || verify_[FADE]) && (!between(v[CONFIRM], 0, 100) || !between(v[FADE], 0.5f, 1500))) ||
        (verify_[BLOCK] && !between(v[BLOCK], 0.1f, 255))) {
      requested_ = actual_;
      publish_settings_();
      status_("Invalid settings");
      return;
    }
    // When reducing both values, shrink the inset before shrinking the range.
    const bool reduce_first = verify_[INSET] && v[INSET] < actual_[INSET];
    if (reduce_first)
      enqueue_(REDUCTION);
    if (verify_[FAR])
      enqueue_(RANGE);
    if (verify_[INSET] && !reduce_first)
      enqueue_(REDUCTION);
    if (verify_[HOLD] || verify_[TRIGGER])
      enqueue_(SENSITIVITY);
    if (verify_[CONFIRM] || verify_[FADE])
      enqueue_(LATENCY);
    if (verify_[BLOCK])
      enqueue_(INHIBIT);
  }
  if (count_ == 1) {
    idle_status_();
    return;
  }
  enqueue_(SAVE);
  enqueue_(START);
  phase_ = Phase::WRITE;
  phase_at_ = now;
  status_("Saving configuration");
}

void Protocol::issue_(uint32_t now) {
  const auto cmd = commands_[pos_];
  const auto &v = requested_;
  char buf[96];
  if (phase_ == Phase::READ) {
    static_assert(sizeof(QUERIES) / sizeof(*QUERIES) == READ_COUNT);
    send_command(QUERIES[cmd]);
  } else {
    switch (cmd) {
      case STOP: send_command("sensorStop"); break;
      case RESET_CFG: send_command("resetCfg"); break;
      case REBOOT:
        // Normal reboot has no Done reply. Read back the module's own defaults after boot.
        send_command("resetSystem 0");
        boot_(now);
        return;
      case SAVE: send_command("saveConfig"); break;
      case START: send_command("sensorStart 1"); break;
      case RANGE:
        std::snprintf(buf, sizeof(buf), "setRange %.7g %.7g", near_, v[FAR]);
        send_command(buf);
        break;
      case REDUCTION:
        std::snprintf(buf, sizeof(buf), "setRangeReduced %.7g", v[INSET]);
        send_command(buf);
        break;
      case SENSITIVITY:
        std::snprintf(buf, sizeof(buf), "setSensitivity %.0f %.0f", v[HOLD], v[TRIGGER]);
        send_command(buf);
        break;
      case LATENCY:
        std::snprintf(buf, sizeof(buf), "setLatency %.7g %.7g", v[CONFIRM], v[FADE]);
        send_command(buf);
        break;
      case INHIBIT:
        std::snprintf(buf, sizeof(buf), "setInhibit %.7g", v[BLOCK]);
        send_command(buf);
        break;
      case PRESENCE_OUT:
      case POINT_OUT: {
        // The cadence is shared. Leave a working periodic cadence untouched.
        const bool passive = outputs_[0].seconds > 1500;
        std::snprintf(buf, sizeof(buf), "setUartOutput %d 1%s", cmd == PRESENCE_OUT ? 1 : 2,
                      passive ? " 1 1" : "");
        send_command(buf);
        break;
      }
      default: return;
    }
  }
  have_response_ = false;
  waiting_ = true;
  sent_at_ = now;
}

void Protocol::complete_(bool ok, uint32_t now) {
  const auto cmd = commands_[pos_];
  waiting_ = false;
  phase_at_ = now;
  if (phase_ == Phase::READ) {
    if (ok && have_response_) {
      valid_read_[cmd] = true;
      const auto &r = reply_;
      switch (cmd) {
        case RANGE: near_ = r[0]; actual_[FAR] = r[1]; break;
        case REDUCTION: actual_[INSET] = r[0]; break;
        case SENSITIVITY: actual_[HOLD] = r[0]; actual_[TRIGGER] = r[1]; break;
        case LATENCY: actual_[CONFIRM] = r[0]; actual_[FADE] = r[1]; break;
        case INHIBIT: actual_[BLOCK] = r[0]; break;
        case PRESENCE_OUT:
        case POINT_OUT: outputs_[cmd - PRESENCE_OUT] = {r[1] == 1, r[3]}; break;
        case HW:
        case SW: on_version(cmd == HW, version_); break;
        default: break;
      }
    }
    if (!valid_read_[cmd])
      on_read_error(QUERIES[cmd]);
    if (++pos_ == count_)
      finish_read_(now);
    return;
  }
  if (!ok) {
    // A partially accepted batch must never leak into a later saveConfig.
    // Normal reset discards unsaved settings and requires no Done reply.
    failed_ = true;
    send_command("resetSystem 0");
    boot_(now);
    status_("Write failed, restarting");
    return;
  }
  if (++pos_ == count_) {
    verifying_ = true;
    last_presence_ = now;
    start_read_(now);
  }
}

bool Protocol::response_(const char *line) {
  const Command cmd = commands_[pos_];
  if (cmd == HW || cmd == SW) {
    const char *prefix = cmd == HW ? "HardwareVersion:" : "SoftwareVersion:";
    if (std::strncmp(line, prefix, std::strlen(prefix)) != 0)
      return false;
    const char *v = skip_spaces(line + std::strlen(prefix));
    if (*v == '\0' || std::strlen(v) >= sizeof(version_))
      return false;
    std::strcpy(version_, v);
    return true;
  }
  if (std::strncmp(line, "Response", 8) != 0)
    return false;
  const char *s = line + 8;
  const size_t fields = (cmd == PRESENCE_OUT || cmd == POINT_OUT) ? 4 :
                        (cmd == REDUCTION || cmd == INHIBIT) ? 1 : 2;
  auto &r = reply_;
  for (size_t i = 0; i < fields; ++i) {
    if ((*s != ' ' && *s != '\t') || !parse_value(s, r[i]))
      return false;
  }
  if (*skip_spaces(s) != '\0')
    return false;
  switch (cmd) {
    // Accept existing ranges up to the protocol limit so they can be lowered to 10 m.
    case RANGE: return r[0] >= 0 && r[0] < r[1] && r[1] <= 12;
    case REDUCTION: return between(r[0], 0, 12);
    case SENSITIVITY: return sensitivity(r[0]) && sensitivity(r[1]);
    case LATENCY: return between(r[0], 0, 100) && between(r[1], 0.5f, 1500);
    case INHIBIT: return between(r[0], 0.1f, 255);
    case PRESENCE_OUT:
    case POINT_OUT:
      return r[0] == (cmd == PRESENCE_OUT ? 1 : 2) && (r[1] == 0 || r[1] == 1) &&
             (r[2] == 0 || r[2] == 1) && r[3] >= 0.025f;
    default: return false;
  }
}

void Protocol::line_(const char *line, uint32_t now) {
  if (!waiting_)
    return;
  line = skip_spaces(line);
  if (std::strncmp(line, "leapMMW:/>", 10) == 0)
    line = skip_spaces(line + 10);
  if (std::strcmp(line, "Done") == 0)
    complete_(true, now);
  else if (std::strcmp(line, "Error") == 0 || std::strncmp(line, "Error ", 6) == 0)
    complete_(false, now);
  else if (phase_ == Phase::READ && !have_response_)
    have_response_ = response_(line);
}

void Protocol::report_(char *frame, uint32_t now) {
  if (phase_ == Phase::BOOT || phase_ == Phase::WRITE)
    return;
  // Keep empty CSV fields. strtok() would shift SNR into the reserved fourth field.
  const char *fields[8];
  size_t n = 0;
  char *s = frame;
  while (true) {
    if (n == 8)
      return;
    fields[n++] = skip_spaces(s);
    char *end = std::strchr(s, ',');
    char *tail = end ? end : s + std::strlen(s);
    while (tail > s && (tail[-1] == ' ' || tail[-1] == '\t'))
      *--tail = '\0';
    if (!end)
      break;
    *end = '\0';
    s = end + 1;
  }
  if (n == 5 && std::strcmp(fields[0], "$JYBSS") == 0 &&
      (std::strcmp(fields[1], "0") == 0 || std::strcmp(fields[1], "1") == 0)) {
    const int state = fields[1][0] - '0';
    last_presence_ = now;
    const bool restored = timed_out_ || presence_ == -1;
    timed_out_ = false;
    const bool changed = state != presence_;
    if (changed) {
      presence_ = state;
      on_presence(state);
    }
    if (!state)
      clear_point_();
    else if (point_ && changed && now - last_point_ <= timeout_ms_)
      on_point(distance_, snr_);
    if (restored && phase_ == Phase::IDLE)
      idle_status_();
  } else if (need_points_ && n == 8 && std::strcmp(fields[0], "$JYRPO") == 0 &&
             std::strcmp(fields[1], "1") == 0 && std::strcmp(fields[2], "1") == 0) {
    float distance, snr;
    if (!parse_value(fields[3], distance) || *fields[3] || distance < 0 ||
        !parse_value(fields[5], snr) || *fields[5] || snr < 0)
      return;
    distance_ = distance;
    snr_ = snr;
    last_point_ = now;
    point_ = true;
    if (presence_ == 1)
      on_point(distance, snr);
  }
}

void Protocol::feed(uint8_t byte, uint32_t now) {
  if (byte == '$') {
    // A new frame always resynchronizes the stream, even after a truncated line.
    length_ = 0;
    dropping_ = false;
  }
  if (byte == '\r' || byte == '\n' || (byte == '*' && length_ && frame_[0] == '$')) {
    if (!dropping_ && length_) {
      while (length_ && (frame_[length_ - 1] == ' ' || frame_[length_ - 1] == '\t'))
        --length_;
      frame_[length_] = '\0';
      if (frame_[0] != '$')
        line_(frame_, now);
      else if (byte == '*')
        report_(frame_, now);
    }
    length_ = 0;
    dropping_ = false;
  } else if (length_ >= sizeof(frame_) - 1 || byte == 0) {
    dropping_ = true;
  } else if (!dropping_) {
    frame_[length_++] = static_cast<char>(byte);
  }
}

}  // namespace esphome::hs1811
