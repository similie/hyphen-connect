// Between the encryption and the modem (include/connections/PatientClient.h): every
// wait has an end, and "nothing yet" is not "gone".
#include <unity.h>

#include <deque>

#include "connections/PatientClient.h"
#include "test_clock.h"

// A modem that takes what the test says. Each question takes time.
class Modem : public Client {
 public:
  std::deque<size_t> takes;  // empty: everything
  bool there = true;
  int asked = 0;
  size_t last = 0;
  int waiting = 0;

  int connect(IPAddress, uint16_t) override { return 1; }
  int connect(const char *, uint16_t) override { return 1; }
  size_t write(uint8_t) override { return 1; }
  size_t write(const uint8_t *, size_t n) override {
    asked++;
    last = n;
    advanceMillis(250);
    if (takes.empty()) return n;
    const size_t t = takes.front();
    if (takes.size() > 1) takes.pop_front();
    return t;
  }
  int available() override { return waiting; }
  int read() override { return -1; }
  int read(uint8_t *, size_t n) override {
    if (waiting < 0) return -1;
    const int got = waiting < (int)n ? waiting : (int)n;
    waiting -= got;
    return got;
  }
  int peek() override { return -1; }
  void flush() override {}
  void stop() override { there = false; }
  uint8_t connected() override { return there; }
  operator bool() override { return true; }
};

static uint8_t data[4000];
void setUp() { setMillis(1000); }
void tearDown() {}

void test_long_messages_go_in_pieces() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  TEST_ASSERT_EQUAL_size_t(1400, client.write(data, 2048));
  TEST_ASSERT_EQUAL_size_t(648, client.write(data, 648));
  TEST_ASSERT_EQUAL_size_t(0, client.write(data, 0));
}

void test_a_busy_modem_is_waited_for() {
  Modem modem;
  modem.takes = {0, 0, 300};
  PatientClient client;
  client.use(&modem);
  TEST_ASSERT_EQUAL_size_t(300, client.write(data, 300));
  TEST_ASSERT_EQUAL_INT(3, modem.asked);
}

// Used to be a loop without an end.
void test_sending_ends_when_the_connection_is_gone() {
  Modem modem;
  modem.takes = {0};
  modem.there = false;
  PatientClient client;
  client.use(&modem);
  const unsigned long started = millis();
  TEST_ASSERT_EQUAL_INT(-1, (int)client.write(data, 300));
  TEST_ASSERT_LESS_THAN(3000, millis() - started);
}

void test_sending_ends_when_nothing_is_taken() {
  Modem modem;
  modem.takes = {0};
  PatientClient client;
  client.use(&modem);
  const unsigned long started = millis();
  TEST_ASSERT_EQUAL_INT(-1, (int)client.write(data, 300));
  const unsigned long took = millis() - started;
  TEST_ASSERT_GREATER_OR_EQUAL(PatientClient::SEND_LIMIT_MS, took);
  TEST_ASSERT_LESS_THAN(PatientClient::SEND_LIMIT_MS + 1000, took);
}

void test_broken_is_passed_on() {
  Modem modem;
  modem.takes = {PatientClient::BROKEN};
  PatientClient client;
  client.use(&modem);
  TEST_ASSERT_EQUAL_INT(-1, (int)client.write(data, 300));
  TEST_ASSERT_EQUAL_INT(1, modem.asked);
}

void test_nothing_yet_is_zero() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  for (int i = 0; i < 100; i++) {
    TEST_ASSERT_EQUAL_INT(0, client.read(data, 5));
    advanceMillis(500);
  }
  modem.waiting = 3;
  TEST_ASSERT_EQUAL_INT(3, client.read(data, 5));
}

// Used to be waited for until the limit of the handshake, which was almost three hours.
void test_closed_is_an_error_but_only_when_sure() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  modem.there = false;
  TEST_ASSERT_EQUAL_INT(0, client.read(data, 5));
  modem.there = true;  // one wrong answer
  TEST_ASSERT_EQUAL_INT(0, client.read(data, 5));
  advanceMillis(5000);
  modem.there = false;
  TEST_ASSERT_EQUAL_INT(0, client.read(data, 5));
  advanceMillis(PatientClient::GONE_MS);
  TEST_ASSERT_EQUAL_INT(-1, client.read(data, 5));
}

void test_what_came_before_the_end_is_still_read() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  modem.waiting = 8;
  modem.there = false;
  TEST_ASSERT_EQUAL_INT(5, client.read(data, 5));
  advanceMillis(5000);
  TEST_ASSERT_EQUAL_INT(3, client.read(data, 5));
}

void test_an_error_below_is_passed_on() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  modem.waiting = -1;
  TEST_ASSERT_EQUAL_INT(-1, client.read(data, 5));
}

// The modem closed everything and is open again: no waiting, until the next connect.
void test_over_is_over() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  modem.waiting = 5;
  client.over();
  TEST_ASSERT_EQUAL_INT(0, client.available());
  TEST_ASSERT_EQUAL_INT(0, client.connected());
  TEST_ASSERT_EQUAL_INT(-1, client.read(data, 5));
  TEST_ASSERT_EQUAL_INT(-1, (int)client.write(data, 5));
  TEST_ASSERT_EQUAL_INT(0, modem.asked);
  client.connect("server", 1);
  TEST_ASSERT_EQUAL_INT(5, client.read(data, 5));
  TEST_ASSERT_EQUAL_INT(5, (int)client.write(data, 5));
}

// The encryption asks with an empty buffer whether there is something.
void test_asking_for_nothing_is_no_error() {
  Modem modem;
  PatientClient client;
  client.use(&modem);
  modem.there = false;
  client.read(data, 5);
  advanceMillis(5000);
  TEST_ASSERT_EQUAL_INT(0, client.read(data, 0));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_long_messages_go_in_pieces);
  RUN_TEST(test_a_busy_modem_is_waited_for);
  RUN_TEST(test_sending_ends_when_the_connection_is_gone);
  RUN_TEST(test_sending_ends_when_nothing_is_taken);
  RUN_TEST(test_broken_is_passed_on);
  RUN_TEST(test_nothing_yet_is_zero);
  RUN_TEST(test_closed_is_an_error_but_only_when_sure);
  RUN_TEST(test_what_came_before_the_end_is_still_read);
  RUN_TEST(test_an_error_below_is_passed_on);
  RUN_TEST(test_over_is_over);
  RUN_TEST(test_asking_for_nothing_is_no_error);
  return UNITY_END();
}
