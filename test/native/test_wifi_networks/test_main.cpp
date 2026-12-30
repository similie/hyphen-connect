// Native tests for include/WiFiNetworks.h: what a device still knows after a restart.
#include <unity.h>

#include <map>
#include <string>

#include "WiFiNetworks.h"

// Preferences, as far as it is used here. It stays when the device restarts.
struct Flash {
  std::map<std::string, std::string> texts;
  std::map<std::string, int> numbers;
  int getInt(const char *key, int other) { return numbers.count(key) ? numbers[key] : other; }
  String getString(const char *key, const char *other) {
    return String(texts.count(key) ? texts[key].c_str() : other);
  }
  void putInt(const char *key, int value) { numbers[key] = value; }
  void putString(const char *key, const char *value) { texts[key] = value; }
};
using Networks = hyphen::wifi::Networks<Flash>;

void setUp() {}
void tearDown() {}

static void check(const Networks &known, int at, const char *ssid, const char *password) {
  TEST_ASSERT_GREATER_THAN_INT(at, known.count());
  TEST_ASSERT_EQUAL_STRING(ssid, known.at(at).ssid);
  TEST_ASSERT_EQUAL_STRING(password, known.at(at).password);
}

void test_a_network_set_on_the_device_survives_a_restart() {
  Flash flash;
  Networks first;
  first.begin(flash, "wrong", "built in");
  TEST_ASSERT_TRUE(first.add("right", "set over bluetooth"));
  for (int restart = 0; restart < 3; restart++) {
    Networks later;
    later.begin(flash, "wrong", "built in");
    TEST_ASSERT_EQUAL_INT(2, later.count());
    check(later, 0, "right", "set over bluetooth");
    check(later, 1, "wrong", "built in");
  }
}

void test_a_password_changed_on_the_device_survives_a_restart() {
  Flash flash;
  Networks first;
  first.begin(flash, "office", "old");
  first.add("office", "new");
  Networks later;
  later.begin(flash, "office", "old");
  TEST_ASSERT_EQUAL_INT(1, later.count());
  check(later, 0, "office", "new");
}

void test_new_firmware_with_another_network_comes_first() {
  Flash flash;
  Networks first;
  first.begin(flash, "office", "a");
  Networks later;
  later.begin(flash, "field", "b");
  check(later, 0, "field", "b");
  check(later, 1, "office", "a");
  Networks same_name;
  same_name.begin(flash, "field", "c");
  TEST_ASSERT_EQUAL_INT(2, same_name.count());
  check(same_name, 0, "field", "c");
}

void test_a_device_from_before_keeps_what_it_has() {
  Flash flash;  // as version 1.2.1 left it
  flash.numbers["networkCount"] = 1;
  flash.texts["ssid0"] = "office";
  flash.texts["pass0"] = "a";
  Networks known;
  known.begin(flash, "office", "a");
  TEST_ASSERT_EQUAL_INT(1, known.count());
  check(known, 0, "office", "a");
}

void test_firmware_without_a_network() {
  Flash flash;
  Networks known;
  known.begin(flash, nullptr, nullptr);
  TEST_ASSERT_EQUAL_INT(0, known.count());
  TEST_ASSERT_TRUE(known.add("open", ""));
  Networks later;
  later.begin(flash, nullptr, nullptr);
  check(later, 0, "open", "");
}

void test_the_oldest_makes_room() {
  Flash flash;
  Networks known;
  known.begin(flash, nullptr, nullptr);
  for (int i = 0; i < Networks::MAX + 2; i++) {
    TEST_ASSERT_TRUE(known.add(("n" + std::to_string(i)).c_str(), "p"));
  }
  TEST_ASSERT_EQUAL_INT(Networks::MAX, known.count());
  check(known, 0, "n11", "p");
  check(known, 9, "n2", "p");
}

void test_the_longest_names_fit_and_longer_ones_are_refused() {
  Flash flash;
  Networks known;
  known.begin(flash, nullptr, nullptr);
  const std::string name(32, 'n'), key(64, 'k');
  TEST_ASSERT_TRUE(known.add(name.c_str(), key.c_str()));
  check(known, 0, name.c_str(), key.c_str());
  TEST_ASSERT_FALSE(known.add((name + "n").c_str(), "p"));
  TEST_ASSERT_FALSE(known.add("n", (key + "k").c_str()));
  TEST_ASSERT_FALSE(known.add("", "p"));
  TEST_ASSERT_EQUAL_INT(1, known.count());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_network_set_on_the_device_survives_a_restart);
  RUN_TEST(test_a_password_changed_on_the_device_survives_a_restart);
  RUN_TEST(test_new_firmware_with_another_network_comes_first);
  RUN_TEST(test_a_device_from_before_keeps_what_it_has);
  RUN_TEST(test_firmware_without_a_network);
  RUN_TEST(test_the_oldest_makes_room);
  RUN_TEST(test_the_longest_names_fit_and_longer_ones_are_refused);
  return UNITY_END();
}
