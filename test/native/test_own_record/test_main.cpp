// Native tests for include/OwnRecord.h: whatever happens, a board still knows who it is.
#include <unity.h>

#include <random>
#include <string>

#include "OwnSettings.h"

using namespace hyphen::own;

// The file area. The power can go at any byte that is written, and after every 32 that
// are erased: what happened until then stays, and nothing after it.
struct Flash {
  Bytes bytes = Bytes(AREA_SIZE, 0xFF);
  long power = -1;  // steps that are left, -1 is no limit
  bool broken = false;

  bool step() {
    if (power == 0) {
      return false;
    }
    if (power > 0) {
      power--;
    }
    return true;
  }
  bool read(size_t at, void *to, size_t size) {
    if (broken || power == 0 || at + size > bytes.size()) {
      return false;
    }
    memcpy(to, bytes.data() + at, size);
    return true;
  }
  bool erase(size_t at, size_t size) {
    if (broken || at % 4096 != 0 || size % 4096 != 0 || at + size > bytes.size()) {
      return false;
    }
    for (size_t i = 0; i < size; i++) {
      if (i % 32 == 0 && !step()) {
        return false;
      }
      bytes[at + i] = 0xFF;
    }
    return true;
  }
  bool write(size_t at, const void *from, size_t size) {
    if (broken || at + size > bytes.size()) {
      return false;
    }
    for (size_t i = 0; i < size; i++) {
      if (!step()) {
        return false;
      }
      bytes[at + i] &= ((const uint8_t *)from)[i];  // like the real one, only from 1 to 0
    }
    return true;
  }
};

static Writer board(const std::string &id) {
  Writer entries;
  entries.add("id", id.c_str());
  entries.add("key", std::string(1700, id.back()).c_str());
  return entries;
}

static void is(const char *id, Record &record) {
  TEST_ASSERT_TRUE(record.there());
  TEST_ASSERT_EQUAL_STRING(id, record.get("id"));
  TEST_ASSERT_EQUAL_STRING(std::string(1700, id[strlen(id) - 1]).c_str(), record.get("key"));
}

static void saved(Flash &flash, const char *id) {
  Store<Flash> store(flash);
  Record record;
  store.load(record);
  TEST_ASSERT_TRUE(store.save(board(id)));
  TEST_ASSERT_TRUE(store.whole());
}

void setUp() {}
void tearDown() {}

// Hyphen Command Center writes the same bytes. They must not change by accident.
void test_the_bytes_of_a_record() {
  Writer entries;
  entries.add("id", "a1");
  entries.add("sim_pin", "");
  const Bytes bytes = entries.done(1);
  const uint8_t expected[] = {'H', 'y', 'p', 'h', 'e', 'n', 'O', 'w', 1,   0,   0,   0,   23,  0,  0, 0,
                              0,   0,   0,   0,   'i', 'd', 0,   2,   0,   0,   0,   'a', '1', 0,
                              's', 'i', 'm', '_', 'p', 'i', 'n', 0,   0,   0,   0,   0,   0};
  TEST_ASSERT_EQUAL_size_t(sizeof(expected), bytes.size());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes.data(), 16);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(expected + 20, bytes.data() + 20, sizeof(expected) - 20);
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, crc32("123456789", 9));  // the CRC-32 everybody has
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, crc32("6789", 4, crc32("12345", 5)));
}

void test_a_value_can_hold_anything() {
  Writer entries;
  entries.add("wifi_ssid", "Café \"5G\"\n");
  entries.add("binary", "a\0b", 3);
  entries.add("sim_pin", "");
  Record record;
  TEST_ASSERT_TRUE(record.read(entries.done(7)));
  TEST_ASSERT_EQUAL_UINT32(7, record.number());
  TEST_ASSERT_EQUAL_STRING("Café \"5G\"\n", record.get("wifi_ssid"));
  size_t length = 0;
  TEST_ASSERT_EQUAL_INT(0, memcmp("a\0b", record.get("binary", &length), 4));
  TEST_ASSERT_EQUAL_size_t(3, length);
  TEST_ASSERT_EQUAL_STRING("", record.get("sim_pin"));
  TEST_ASSERT_NULL(record.get("wifi"));
  TEST_ASSERT_NULL(record.get("apn"));
}

void test_an_empty_area_has_no_record() {
  for (int fill : {0xFF, 0x00, 0x48}) {
    Flash flash;
    flash.bytes.assign(AREA_SIZE, (uint8_t)fill);
    Store<Flash> store(flash);
    Record record;
    TEST_ASSERT_FALSE(store.load(record));
    TEST_ASSERT_FALSE(store.whole());
    TEST_ASSERT_FALSE(store.repair(record));
    TEST_ASSERT_NULL(record.get("id"));
    TEST_ASSERT_TRUE(store.save(board("one")));
    TEST_ASSERT_TRUE(store.load(record));
    is("one", record);
  }
}

void test_a_record_survives_a_restart_and_a_change() {
  Flash flash;
  for (const char *id : {"one", "two", "three", "four"}) {
    saved(flash, id);
    Store<Flash> later(flash);
    Record record;
    TEST_ASSERT_TRUE(later.load(record));
    TEST_ASSERT_TRUE(later.whole());
    is(id, record);
  }
}

// The power goes after every single step of a change, in turn.
void test_the_power_can_go_at_any_moment_of_a_change() {
  Flash before;
  saved(before, "old");
  long cuts = 0;
  bool finished = false;
  int olds = 0, news = 0;
  while (!finished) {
    Flash flash = before;
    flash.power = ++cuts;
    {
      Store<Flash> store(flash);
      Record record;
      store.load(record);
      store.save(board("new"));
      finished = flash.power > 0;
    }
    flash.power = -1;
    Store<Flash> later(flash);
    Record record;
    TEST_ASSERT_TRUE(later.load(record));
    const std::string id = record.get("id");
    id == "new" ? news++ : olds++;
    is(id == "new" ? "new" : "old", record);
    TEST_ASSERT_TRUE(later.whole() || later.repair(record));
    Store<Flash> repaired(flash);
    Record again;
    TEST_ASSERT_TRUE(repaired.load(again));
    TEST_ASSERT_TRUE(repaired.whole());
    TEST_ASSERT_EQUAL_STRING(id.c_str(), again.get("id"));
  }
  TEST_ASSERT_GREATER_THAN_INT((long)AREA_SIZE / 32 + 2 * 1700, cuts);
  TEST_ASSERT_GREATER_THAN_INT(1000, olds);
  TEST_ASSERT_GREATER_THAN_INT(1000, news);
}

void test_the_power_can_go_at_any_moment_of_a_repair() {
  Flash before;
  saved(before, "old");
  before.bytes[COPY_SIZE + 100] ^= 1;
  bool finished = false;
  for (long cuts = 1; !finished; cuts += 7) {
    Flash flash = before;
    flash.power = cuts;
    {
      Store<Flash> store(flash);
      Record record;
      store.load(record);
      store.repair(record);
      finished = flash.power > 0;
    }
    flash.power = -1;
    Store<Flash> later(flash);
    Record record;
    TEST_ASSERT_TRUE(later.load(record));
    is("old", record);
  }
}

// One wrong bit anywhere in a copy, and the other one is used and written over it.
void test_a_damaged_copy_is_repaired() {
  Flash before;
  saved(before, "one");
  Record whole;
  Store<Flash>(before).load(whole);
  const size_t size = whole.bytes().size();
  for (int copy = 0; copy < 2; copy++) {
    for (size_t at = 0; at < size; at++) {
      Flash flash = before;
      flash.bytes[copy * COPY_SIZE + at] ^= (uint8_t)(1 << (at % 8));
      Store<Flash> store(flash);
      Record record;
      TEST_ASSERT_TRUE(store.load(record));
      is("one", record);
      TEST_ASSERT_FALSE(store.whole());
      TEST_ASSERT_TRUE(store.repair(record));
      TEST_ASSERT_TRUE(flash.bytes == before.bytes);
    }
  }
}

void test_two_damaged_copies_are_no_record() {
  Flash flash;
  saved(flash, "one");
  flash.bytes[50] ^= 1;
  flash.bytes[COPY_SIZE + 60] ^= 1;
  Store<Flash> store(flash);
  Record record;
  TEST_ASSERT_FALSE(store.load(record));
  TEST_ASSERT_NULL(record.get("id"));
}

void test_rubbish_is_never_read_as_a_record() {
  std::mt19937 dice(1);
  for (int round = 0; round < 3000; round++) {
    Bytes bytes(HEAD_SIZE + dice() % 200);
    for (uint8_t &byte : bytes) {
      byte = (uint8_t)dice();
    }
    memcpy(bytes.data(), MAGIC, 8);
    if (round % 2) {  // even when the sums are right, the entries may be wrong
      bytes[8] = 1;
      Bytes size;
      put32(size, (uint32_t)(bytes.size() - HEAD_SIZE));
      memcpy(bytes.data() + 12, size.data(), 4);
      Bytes sum;
      put32(sum, crc32(bytes.data() + HEAD_SIZE, bytes.size() - HEAD_SIZE, crc32(bytes.data() + 8, 8)));
      memcpy(bytes.data() + 16, sum.data(), 4);
    }
    Record record;
    TEST_ASSERT_EQUAL_INT(round % 2, record.read(bytes));
    TEST_ASSERT_NULL(record.get("id"));
  }
}

void test_what_does_not_fit_changes_nothing() {
  Flash flash;
  saved(flash, "one");
  const Bytes before = flash.bytes;
  Store<Flash> store(flash);
  Record record;
  store.load(record);
  Writer large;
  large.add("key", std::string(COPY_SIZE, 'x').c_str());
  TEST_ASSERT_FALSE(store.save(large));
  TEST_ASSERT_TRUE(flash.bytes == before);
  flash.broken = true;
  TEST_ASSERT_FALSE(store.save(board("two")));
  TEST_ASSERT_FALSE(store.whole());
}

static Record recordBuiltFrom(const char *mark) {
  Writer entries;
  entries.add("id", "one");
  if (mark != nullptr) {
    entries.add("built", mark);
  }
  Record record;
  record.read(entries.done(1));
  return record;
}

static void chooses(bool record, bool save, const Choice &choice) {
  TEST_ASSERT_EQUAL_INT(record, choice.record);
  TEST_ASSERT_EQUAL_INT(save, choice.save);
}

void test_which_values_count() {
  const Record none;
  // built for all boards: only the record can tell
  chooses(true, false, choose(false, "5", recordBuiltFrom("5")));
  chooses(true, false, choose(false, "5", recordBuiltFrom(nullptr)));
  chooses(false, false, choose(false, "5", none));
  // built for one board: what is inside counts once, then the record
  chooses(false, true, choose(true, "5", none));
  chooses(true, false, choose(true, "5", recordBuiltFrom("5")));
  chooses(false, true, choose(true, "6", recordBuiltFrom("5")));
  chooses(false, true, choose(true, "5", recordBuiltFrom(nullptr)));
}

// As software that uses this library would.
void ownSettingsToo(BuiltIn &values) {
  values.add("camera", "192.168.4.216");
  values.add("camera_port", 554L);
}

void test_what_is_built_in() {
  TEST_ASSERT_EQUAL_STRING("testdevice0001", text("id"));
  TEST_ASSERT_EQUAL_STRING("Hy/", text("topics"));
  TEST_ASSERT_EQUAL_INT(8883, number("port"));
  TEST_ASSERT_EQUAL_INT(0, number("ap"));
  TEST_ASSERT_EQUAL_STRING("192.168.4.216", text("camera"));
  TEST_ASSERT_EQUAL_INT(554, number("camera_port"));
  size_t length = 9;
  TEST_ASSERT_EQUAL_STRING("", Settings::get().text("nothing like it", &length));
  TEST_ASSERT_EQUAL_size_t(0, length);
  TEST_ASSERT_EQUAL_STRING("nothing", Settings::get().source());
  TEST_ASSERT_FALSE(Settings::get().keep());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_bytes_of_a_record);
  RUN_TEST(test_a_value_can_hold_anything);
  RUN_TEST(test_an_empty_area_has_no_record);
  RUN_TEST(test_a_record_survives_a_restart_and_a_change);
  RUN_TEST(test_the_power_can_go_at_any_moment_of_a_change);
  RUN_TEST(test_the_power_can_go_at_any_moment_of_a_repair);
  RUN_TEST(test_a_damaged_copy_is_repaired);
  RUN_TEST(test_two_damaged_copies_are_no_record);
  RUN_TEST(test_rubbish_is_never_read_as_a_record);
  RUN_TEST(test_what_does_not_fit_changes_nothing);
  RUN_TEST(test_which_values_count);
  RUN_TEST(test_what_is_built_in);
  return UNITY_END();
}
