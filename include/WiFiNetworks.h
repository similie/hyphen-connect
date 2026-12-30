// WiFiNetworks.h — the WiFi networks that a device knows, and how it saves them.
//
// The newest one comes first, because that is the one somebody wants to use now.
#pragma once

#include <Arduino.h>
#include <string.h>

namespace hyphen {
namespace wifi {

struct Network {
  char ssid[33];
  char password[65];
};

// Store is Preferences on a device.
template <typename Store>
class Networks {
 public:
  static const int MAX = 10;

  int count() const { return count_; }
  const Network &at(int i) const { return list_[i]; }

  // Once, at the start. The network that is built into the firmware is added only
  // when it is another one than at the last start. Otherwise every restart would
  // undo what was changed on the device since.
  void begin(Store &store, const char *ssid, const char *password) {
    store_ = &store;
    load();
    if (ssid == nullptr || password == nullptr || ssid[0] == '\0') {
      return;
    }
    if (store_->getString("fwSsid", "") == ssid && store_->getString("fwPass", "") == password) {
      return;
    }
    add(ssid, password);
    store_->putString("fwSsid", ssid);
    store_->putString("fwPass", password);
  }

  // Also changes the password of one that is known. The oldest makes room.
  bool add(const char *ssid, const char *password) {
    if (store_ == nullptr || ssid == nullptr || password == nullptr || ssid[0] == '\0' ||
        strlen(ssid) >= sizeof(Network::ssid) || strlen(password) >= sizeof(Network::password)) {
      return false;
    }
    Network added = {};
    strcpy(added.ssid, ssid);
    strcpy(added.password, password);
    int from = 0;
    while (from < count_ && strcmp(list_[from].ssid, ssid) != 0) {
      from++;
    }
    if (from == count_) {
      count_ = count_ < MAX ? count_ + 1 : MAX;
      from = count_ - 1;
    }
    for (int i = from; i > 0; i--) {
      list_[i] = list_[i - 1];
    }
    list_[0] = added;
    save();
    return true;
  }

 private:
  void load() {
    count_ = 0;
    const int saved = store_->getInt("networkCount", 0);
    for (int i = 0; i < saved && i < MAX; i++) {
      const String ssid = store_->getString(key("ssid", i).c_str(), "");
      const String password = store_->getString(key("pass", i).c_str(), "");
      if (ssid.length() == 0 || ssid.length() >= sizeof(Network::ssid) ||
          password.length() >= sizeof(Network::password)) {
        continue;
      }
      Network &network = list_[count_++];
      network = {};
      strcpy(network.ssid, ssid.c_str());
      strcpy(network.password, password.c_str());
    }
  }

  void save() {
    store_->putInt("networkCount", count_);
    for (int i = 0; i < count_; i++) {
      store_->putString(key("ssid", i).c_str(), list_[i].ssid);
      store_->putString(key("pass", i).c_str(), list_[i].password);
    }
  }

  static String key(const char *name, int i) { return String(name) + String(i); }

  Store *store_ = nullptr;
  Network list_[MAX] = {};
  int count_ = 0;
};

}  // namespace wifi
}  // namespace hyphen
