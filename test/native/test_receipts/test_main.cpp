// Native tests for include/Receipts.h: which bytes from the broker are a receipt.
#include <unity.h>

#include <deque>
#include <vector>

#include "FakeSecureClient.h"
#include "Receipts.h"

using hyphen::receipts::Reader;
using hyphen::receipts::WatchedClient;

void setUp() {}
void tearDown() {}

static int receiptsIn(const std::vector<uint8_t> &bytes) {
  Reader reader;
  int found = 0;
  for (uint8_t byte : bytes) found += reader.take(byte);
  return found;
}

void test_a_receipt_counts_once() {
  TEST_ASSERT_EQUAL_INT(1, receiptsIn({0x40, 0x02, 0x00, 0x07}));
  TEST_ASSERT_EQUAL_INT(2, receiptsIn({0x40, 2, 0, 7, 0x40, 2, 0, 8}));
}

void test_other_packets_are_no_receipt() {
  // Connected, subscribed, and the answer to a sign of life, which has no rest.
  TEST_ASSERT_EQUAL_INT(0, receiptsIn({0x20, 2, 0, 0, 0x90, 3, 0, 1, 0, 0xD0, 0}));
  TEST_ASSERT_EQUAL_INT(1, receiptsIn({0xD0, 0, 0x40, 2, 0, 9}));
}

void test_a_message_that_looks_like_a_receipt() {
  // A command for the device, with the bytes of a receipt in its text.
  std::vector<uint8_t> bytes = {0x30, 9, 0, 1, 'a', 0x40, 2, 0, 7, 0x40, 2};
  TEST_ASSERT_EQUAL_INT(0, receiptsIn(bytes));
}

void test_a_long_message_before_the_receipt() {
  std::vector<uint8_t> bytes = {0x30, 0xC8, 0x01};  // 200 bytes follow
  bytes.insert(bytes.end(), 200, 0x40);
  bytes.insert(bytes.end(), {0x40, 2, 0, 1});
  TEST_ASSERT_EQUAL_INT(1, receiptsIn(bytes));
}

class Scripted : public FakeSecureClient {
 public:
  std::deque<uint8_t> bytes;
  int error = 0;  // what available() says when nothing is left
  int available() override { return bytes.empty() ? error : (int)bytes.size(); }
  int read() override {
    if (bytes.empty()) return -1;
    const uint8_t byte = bytes.front();
    bytes.pop_front();
    return byte;
  }
  int read(uint8_t *buf, size_t size) override {
    size_t got = 0;
    while (got < size && !bytes.empty()) buf[got++] = (uint8_t)read();
    return got ? (int)got : -1;
  }
};

void test_the_client_passes_everything_on() {
  Scripted network;
  WatchedClient client;
  TEST_ASSERT_EQUAL_INT(-1, client.read());
  client.watch(network);
  network.bytes = {0x40, 2, 0, 7, 0x40, 2, 0, 8};
  TEST_ASSERT_EQUAL_INT(0x40, client.read());
  uint8_t rest[16];
  TEST_ASSERT_EQUAL_INT(7, client.read(rest, sizeof(rest)));
  TEST_ASSERT_EQUAL_UINT8(8, rest[6]);
  TEST_ASSERT_EQUAL_UINT32(2, client.count());
}

void test_a_new_connection_starts_clean() {
  Scripted network;
  WatchedClient client;
  client.watch(network);
  network.bytes = {0x30, 100, 1};  // the connection dies inside a message
  while (client.read() >= 0) {
  }
  client.stop();
  client.connect("broker", 8883);
  network.bytes = {0x40, 2, 0, 1};
  while (client.read() >= 0) {
  }
  TEST_ASSERT_EQUAL_UINT32(1, client.count());
}

// PubSubClient waited 20 seconds for data that an error code seemed to promise.
void test_a_connection_that_breaks_has_no_data() {
  Scripted network;
  WatchedClient client;
  client.watch(network);
  network.bytes = {0xD0, 0};
  TEST_ASSERT_EQUAL_INT(2, client.available());
  while (client.read() >= 0) {
  }
  network.error = -76;
  TEST_ASSERT_EQUAL_INT(0, client.available());
}

// Inside a message the error has to come through, so that reading stops at once.
void test_a_connection_that_breaks_inside_a_message() {
  Scripted network;
  WatchedClient client;
  client.watch(network);
  network.bytes = {0x30, 100, 1};
  while (client.read() >= 0) {
  }
  network.error = -76;
  TEST_ASSERT_EQUAL_INT(-76, client.available());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_receipt_counts_once);
  RUN_TEST(test_other_packets_are_no_receipt);
  RUN_TEST(test_a_message_that_looks_like_a_receipt);
  RUN_TEST(test_a_long_message_before_the_receipt);
  RUN_TEST(test_the_client_passes_everything_on);
  RUN_TEST(test_a_new_connection_starts_clean);
  RUN_TEST(test_a_connection_that_breaks_has_no_data);
  RUN_TEST(test_a_connection_that_breaks_inside_a_message);
  return UNITY_END();
}
