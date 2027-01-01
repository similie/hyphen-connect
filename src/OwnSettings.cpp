#include "OwnSettings.h"

#include <stdlib.h>

#ifndef HYPHEN_NATIVE_TEST
#include <ArduinoLog.h>
#include <esp_partition.h>

// Weak: a firmware for all boards is built without these files.
#define HYPHEN_OWN_FILE(name)                                                                        \
  extern const char name##_start[] __asm__("_binary_src_certs_" #name "_start") __attribute__((weak)); \
  extern const char name##_end[] __asm__("_binary_src_certs_" #name "_end") __attribute__((weak));
HYPHEN_OWN_FILE(root_ca_pem)
HYPHEN_OWN_FILE(device_cert_pem)
HYPHEN_OWN_FILE(private_key_pem)
#endif

// Used when your own software has none.
__attribute__((weak)) void ownSettingsToo(hyphen::own::BuiltIn &) {}

namespace hyphen {
namespace own {

void BuiltIn::add(const char *name, const char *text, size_t length) {
  values_.push_back({name, text, length, ""});
}

void BuiltIn::add(const char *name, const char *text) { add(name, text, strlen(text)); }

void BuiltIn::add(const char *name, long number) { values_.push_back({name, nullptr, 0, std::to_string(number)}); }

const char *BuiltIn::get(const char *name, size_t *length) const {
  for (const Value &value : values_) {
    if (strcmp(value.name, name) == 0) {
      *length = value.text ? value.length : value.number.size();
      return value.text ? value.text : value.number.c_str();
    }
  }
  return nullptr;
}

void BuiltIn::write(Writer &record) const {
  for (const Value &value : values_) {
    value.text ? record.add(value.name, value.text, value.length)
               : record.add(value.name, value.number.data(), value.number.size());
  }
}

#ifndef HYPHEN_NATIVE_TEST
namespace {

// The end of the file area, in whichever partition table this board has.
class Area {
 public:
  Area() : partition_(esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr)) {
    if (partition_ != nullptr && partition_->size < AREA_SIZE) {
      partition_ = nullptr;
    }
  }
  bool there() const { return partition_ != nullptr; }
  bool read(size_t at, void *to, size_t size) {
    return there() && esp_partition_read(partition_, start() + at, to, size) == ESP_OK;
  }
  bool erase(size_t at, size_t size) {
    return there() && esp_partition_erase_range(partition_, start() + at, size) == ESP_OK;
  }
  bool write(size_t at, const void *from, size_t size) {
    return there() && esp_partition_write(partition_, start() + at, from, size) == ESP_OK;
  }

 private:
  size_t start() const { return partition_->size - AREA_SIZE; }
  const esp_partition_t *partition_;
};

// A text file in the firmware ends with a 0, which is not part of the text.
void addFile(BuiltIn &values, const char *name, const char *start, const char *end) {
  const size_t size = start != nullptr && end > start ? end - start : 0;
  values.add(name, size > 1 ? start : "", size > 1 ? size - 1 : 0);
}

}  // namespace
#endif

Settings &Settings::get() {
  static Settings settings;
  return settings;
}

static std::string markOf(const BuiltIn &values) {
  Writer all;
  values.write(all);
  return std::to_string(all.mark());
}

Settings::Settings() {
  builtIn_.add("id", DEVICE_PUBLIC_ID);
  builtIn_.add("broker", MQTT_IOT_ENDPOINT);
  builtIn_.add("port", (long)MQTT_IOT_PORT);
  builtIn_.add("topics", MQTT_TOPIC_BASE);
  builtIn_.add("apn", CELLULAR_APN);
  builtIn_.add("sim_pin", GSM_SIM_PIN);
  builtIn_.add("wifi_ssid", DEFAULT_WIFI_SSID);
  builtIn_.add("wifi_pass", DEFAULT_WIFI_PASS);
  builtIn_.add("ap", (long)HYPHEN_WIFI_AP_ENABLE);
  builtIn_.add("ap_pass", HYPHEN_WIFI_AP_PASS);
  ownSettingsToo(builtIn_);
#ifndef HYPHEN_NATIVE_TEST
  addFile(builtIn_, "ca", root_ca_pem_start, root_ca_pem_end);
  addFile(builtIn_, "cert", device_cert_pem_start, device_cert_pem_end);
  addFile(builtIn_, "key", private_key_pem_start, private_key_pem_end);

  bool complete = true;
  for (const char *name : {"id", "ca", "cert", "key"}) {
    size_t length = 0;
    builtIn_.get(name, &length);
    complete = complete && length > 0;
  }
  Area area;
  Store<Area> store(area);
  store.load(record_);
  choice_ = choose(complete, markOf(builtIn_), record_);
  kept_ = choice_.record && store.whole();
  if (choice_.record) {
    trial_ = atStart(record_);
    const char *last = record_.get("last");
    last_ = trial_ == Trial::FIRST ? std::string(record_.get("trial")) + " trial" : last != nullptr ? last : "";
  }
#endif
}

const char *Settings::text(const char *name, size_t *length) const {
  size_t size = 0;
  const char *found = choice_.record ? record_.get(name, &size) : nullptr;
  if (found == nullptr) {
    found = builtIn_.get(name, &size);
  }
  if (length != nullptr) {
    *length = found != nullptr ? size : 0;
  }
  return found != nullptr ? found : "";
}

long Settings::number(const char *name) const { return atol(text(name)); }

const char *Settings::source() const {
  size_t length = 0;
  text("key", &length);
  return length == 0 ? "nothing" : choice_.record ? "record" : "firmware";
}

bool Settings::tries(const char *name) const {
  size_t size = 0;
  const char *before = trial_ == Trial::RUNNING ? record_.get("before", &size) : nullptr;
  if (before == nullptr) {
    return false;
  }
  Writer entries;
  entries.append(before, size);
  Record old;
  old.read(entries.done(1));
  const char *was = old.get(name);
  return strcmp(was != nullptr ? was : "", text(name)) != 0;
}

#ifndef HYPHEN_NATIVE_TEST
// The values in use stay as they are until the next start, so this works on a copy.
template <typename Change>
static bool rewrite(bool *whole, Change change) {
  Area area;
  Store<Area> store(area);
  Record now;
  const bool saved = store.load(now) && store.save(change(now));
  *whole = store.whole();
  return saved;
}
#endif

void Settings::begin() {
#ifndef HYPHEN_NATIVE_TEST
  if (trial_ == Trial::FIRST) {
    // Without this note the board would only go back in time, not after a restart.
    rewrite(&kept_, startedWith);
    trial_ = Trial::RUNNING;
    Log.noticeln("New settings are on trial.");
  } else if (trial_ == Trial::OVER) {
    rewrite(&kept_, [](const Record &now) { return afterTrial(now, false, "restart"); });
    trial_ = Trial::NONE;
    Log.noticeln("It restarted before the new settings were known to work. The old ones are back.");
  }
#endif
}

bool Settings::tryOut(const Changes &changes, const char *order) {
#ifndef HYPHEN_NATIVE_TEST
  if (!kept_ || trial_ != Trial::NONE || changes.empty()) {
    return false;
  }
  if (rewrite(&kept_, [&](const Record &now) { return toTry(now, changes, order); })) {
    trial_ = Trial::ORDERED;
    last_ = std::string(order) + " trial";
    return true;
  }
#endif
  return false;
}

void Settings::decide(bool good, const char *why) {
#ifndef HYPHEN_NATIVE_TEST
  if (trial_ != Trial::RUNNING) {
    return;
  }
  rewrite(&kept_, [&](const Record &now) {
    const Writer after = afterTrial(now, good, why);
    Record record;
    record.read(after.done(1));
    last_ = record.get("last");
    return after;
  });
  trial_ = good ? Trial::NONE : Trial::OVER;
  Log.noticeln(good ? "The new settings work and stay." : "The new settings don't work. The old ones are back at the next start.");
#endif
}

bool Settings::keep() {
#ifndef HYPHEN_NATIVE_TEST
  if (kept_ || (!choice_.record && !choice_.save)) {
    return kept_;
  }
  Area area;
  Store<Area> store(area);
  Record now;
  store.load(now);
  if (choice_.save) {
    Writer record;
    builtIn_.write(record);
    record.add("built", markOf(builtIn_).c_str());
    kept_ = store.save(record) && store.whole();
  } else {
    kept_ = store.repair(now);
  }
  Log.noticeln(kept_ ? "The settings of this board are safe." : "The settings of this board can't be saved.");
#endif
  return kept_;
}

}  // namespace own
}  // namespace hyphen
