// OwnSettings.h — the values of this board, wherever they come from.
//
//   hyphen::own::text("id")
//
// A firmware that was built for one board has them inside, from the macros below and
// the files in src/certs. A firmware that was built for all boards leaves them out and
// finds them in the record of the board (OwnRecord.h).
//
//   id         DEVICE_PUBLIC_ID        broker     MQTT_IOT_ENDPOINT
//   port       MQTT_IOT_PORT           topics     MQTT_TOPIC_BASE
//   ca         src/certs/root-ca.pem   cert       src/certs/device-cert.pem
//   key        src/certs/private-key.pem
//   apn        CELLULAR_APN            sim_pin    GSM_SIM_PIN
//   wifi_ssid  DEFAULT_WIFI_SSID       wifi_pass  DEFAULT_WIFI_PASS
//   ap         HYPHEN_WIFI_AP_ENABLE   ap_pass    HYPHEN_WIFI_AP_PASS
//
// Your own software can add more, see ownSettingsToo().
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "OwnRecord.h"

// For code that also has to build with a version before 1.5.0.
#define HYPHEN_CONNECT_OWN_SETTINGS 1

#ifndef DEVICE_PUBLIC_ID
#define DEVICE_PUBLIC_ID "" // this is a unique id for the device
#endif

#ifndef MQTT_IOT_ENDPOINT
#define MQTT_IOT_ENDPOINT "" // your endpoint
#endif

#ifndef MQTT_IOT_PORT
#define MQTT_IOT_PORT 8883
#endif

#ifndef MQTT_TOPIC_BASE
#define MQTT_TOPIC_BASE "HY/" // the base topic for the mqtt messages. This is used to filter messages
#endif

#ifndef CELLULAR_APN
#define CELLULAR_APN "similie" // Your APN
#endif

#ifndef GSM_SIM_PIN
#define GSM_SIM_PIN "" // if you use a sim pin
#endif

#ifndef DEFAULT_WIFI_SSID
#define DEFAULT_WIFI_SSID "" // your wifi ssid
#endif

#ifndef DEFAULT_WIFI_PASS
#define DEFAULT_WIFI_PASS "" // your wifi password. Keep safe
#endif

#ifndef HYPHEN_WIFI_AP_ENABLE
#define HYPHEN_WIFI_AP_ENABLE 0
#endif

#ifndef HYPHEN_WIFI_AP_PASS
#define HYPHEN_WIFI_AP_PASS "hyphen1234"
#endif

namespace hyphen {
namespace own {

// The values that are inside this firmware.
class BuiltIn {
 public:
  // The text is not copied, so it has to stay: a literal, or a file in the firmware.
  void add(const char *name, const char *text);
  void add(const char *name, const char *text, size_t length);
  void add(const char *name, long number);

  const char *get(const char *name, size_t *length) const;
  void write(Writer &record) const;

 private:
  struct Value {
    const char *name;
    const char *text;  // nullptr for a number
    size_t length;
    std::string number;
  };
  std::vector<Value> values_;
};

class Settings {
 public:
  // Ready at the first call, which may come from a constructor before setup().
  static Settings &get();

  // Never nullptr. The text stays until the board restarts.
  const char *text(const char *name, size_t *length = nullptr) const;
  long number(const char *name) const;

  // Writes what is built in into the record of this board, or repairs the record. Does
  // nothing when all is well. It may take a second. It uses the last 32 KB of the file
  // area, so call it only when your software keeps no files there.
  //
  // A new firmware that may still be rolled back has to wait with this: the one before
  // might depend on the record. True when the board has its record, in two good copies.
  bool keep();
  bool kept() const { return kept_; }

  // For a log: "record", "firmware" or "nothing" is where the values come from.
  const char *source() const;

 private:
  Settings();
  BuiltIn builtIn_;
  Record record_;
  Choice choice_ = {false, false};
  bool kept_ = false;
};

inline const char *text(const char *name) { return Settings::get().text(name); }
inline long number(const char *name) { return Settings::get().number(name); }

}  // namespace own
}  // namespace hyphen

// Write this function in your own software to add values of your own:
//
//   void ownSettingsToo(hyphen::own::BuiltIn &values) {
//     values.add("camera", CAMERA_ADDRESS);
//   }
//
// It runs before setup(), so it must not use anything but literals and numbers.
void ownSettingsToo(hyphen::own::BuiltIn &values);
