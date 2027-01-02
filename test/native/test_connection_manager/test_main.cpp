// Native unit tests for ConnectionManager failover/recovery, driven by injected
// FakeConnections. These exercise the exact logic that decides whether a device
// stays on its current link, fails over to another, or reports the whole stack
// as down (which upstream turns into a rebuild) — the heart of the field issue.
#include <unity.h>

#include <memory>
#include <vector>

#include "connections/ConnectionManager.h"
#include "mocks/FakeConnection.h"

void setUp() {}
void tearDown() {}

static std::vector<std::unique_ptr<Connection>> makeList(
    std::unique_ptr<FakeConnection> a, std::unique_ptr<FakeConnection> b) {
  std::vector<std::unique_ptr<Connection>> v;
  v.push_back(std::move(a));
  if (b) v.push_back(std::move(b));
  return v;
}

void test_failover_skips_dead_connection_and_selects_next() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  auto wifi = std::make_unique<FakeConnection>(ConnectionClass::WIFI);
  FakeConnection* pCell = cell.get();
  FakeConnection* pWifi = wifi.get();

  cell->defaultInit = false;      // cellular never comes up
  wifi->defaultInit = true;       // wifi succeeds
  wifi->defaultConnected = true;

  ConnectionManager mgr(makeList(std::move(cell), std::move(wifi)),
                        ConnectionType::CELLULAR_PREFERRED);

  TEST_ASSERT_TRUE(mgr.init());
  TEST_ASSERT_TRUE(mgr.isConnected());
  TEST_ASSERT_EQUAL_INT((int)ConnectionClass::WIFI, (int)mgr.getClass());
  // failed cellular was powered off while iterating; selected wifi was not
  TEST_ASSERT_TRUE(pCell->offCalls >= 1);
  TEST_ASSERT_EQUAL_INT(0, pWifi->offCalls);
}

void test_all_connections_down_reports_disconnected() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  auto wifi = std::make_unique<FakeConnection>(ConnectionClass::WIFI);
  FakeConnection* pCell = cell.get();
  FakeConnection* pWifi = wifi.get();
  cell->defaultInit = false;
  wifi->defaultInit = false;

  ConnectionManager mgr(makeList(std::move(cell), std::move(wifi)),
                        ConnectionType::CELLULAR_PREFERRED);

  TEST_ASSERT_FALSE(mgr.init());
  TEST_ASSERT_FALSE(mgr.isConnected());
  // every candidate was attempted and powered off
  TEST_ASSERT_TRUE(pCell->offCalls >= 1);
  TEST_ASSERT_TRUE(pWifi->offCalls >= 1);
}

void test_maintain_false_when_no_current_connection() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  ConnectionManager mgr(makeList(std::move(cell), nullptr),
                        ConnectionType::CELLULAR_ONLY);
  // never init()'d -> no current connection
  TEST_ASSERT_FALSE(mgr.maintain());
}

void test_maintain_reflects_current_connection_health() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  FakeConnection* p = cell.get();
  cell->defaultInit = true;
  cell->defaultConnected = true;
  cell->maintainScript = {true, false};  // healthy, then the data path drops

  ConnectionManager mgr(makeList(std::move(cell), nullptr),
                        ConnectionType::CELLULAR_ONLY);
  TEST_ASSERT_TRUE(mgr.init());

  TEST_ASSERT_TRUE(mgr.maintain());   // first probe: alive
  TEST_ASSERT_FALSE(mgr.maintain());  // second probe: dead -> upstream rebuild
  TEST_ASSERT_EQUAL_INT(2, p->maintainCalls);
}

void test_client_accessors_safe_without_current_connection() {
  // A manager that was never init()'d (or was just disconnect()'d) has a null
  // currentConnection. The client accessors must not dereference it.
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  ConnectionManager mgr(makeList(std::move(cell), nullptr),
                        ConnectionType::CELLULAR_ONLY);

  Client& c = mgr.getClient();
  Client& nc = mgr.getNewClient();
  SecureClient& sc = mgr.secureClient();
  SecureClient& nsc = mgr.getNewSecureClient();

  // All return inert null-objects that report "not connected".
  TEST_ASSERT_FALSE((bool)c);
  TEST_ASSERT_FALSE((bool)nc);
  TEST_ASSERT_FALSE((bool)sc);
  TEST_ASSERT_FALSE((bool)nsc);
}

void test_single_connection_sets_class() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  cell->defaultInit = true;
  cell->defaultConnected = true;
  ConnectionManager mgr(makeList(std::move(cell), nullptr),
                        ConnectionType::CELLULAR_ONLY);
  TEST_ASSERT_TRUE(mgr.init());
  TEST_ASSERT_EQUAL_INT((int)ConnectionClass::CELLULAR, (int)mgr.getClass());
}

// A modem finds its network again by itself. Switching it off and on comes last.
void test_recovering_comes_before_switching_off() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  FakeConnection* p = cell.get();
  cell->defaultConnected = true;
  ConnectionManager mgr(makeList(std::move(cell), nullptr), ConnectionType::CELLULAR_ONLY);
  TEST_ASSERT_TRUE(mgr.init());

  p->defaultConnected = false;
  p->defaultRecover = true;
  TEST_ASSERT_TRUE(mgr.connect());
  TEST_ASSERT_EQUAL_INT(0, p->offCalls);
  TEST_ASSERT_FALSE(p->lastOthers);  // it is the only one, so it may take its time

  p->defaultRecover = false;
  mgr.connect();
  TEST_ASSERT_TRUE(p->offCalls >= 1);
}

void test_with_another_connection_recovering_is_short() {
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  auto wifi = std::make_unique<FakeConnection>(ConnectionClass::WIFI);
  FakeConnection* p = cell.get();
  cell->defaultConnected = true;
  ConnectionManager mgr(makeList(std::move(cell), std::move(wifi)), ConnectionType::CELLULAR_PREFERRED);
  TEST_ASSERT_TRUE(mgr.init());
  p->defaultRecover = true;
  TEST_ASSERT_TRUE(mgr.recover());
  TEST_ASSERT_TRUE(p->lastOthers);
}

void test_recovering_without_a_connection() {
  ConnectionManager mgr(makeList(std::make_unique<FakeConnection>(ConnectionClass::CELLULAR), nullptr),
                        ConnectionType::CELLULAR_ONLY);
  TEST_ASSERT_FALSE(mgr.recover());
  TEST_ASSERT_FALSE(mgr.reachable());
  TEST_ASSERT_FALSE(mgr.looksAfterItself());
  mgr.serverReached();
  mgr.keepTrying(false);
}

// After a restart a modem can still run from before, while the board is on WiFi.
void test_the_others_hear_that_nobody_needs_them() {
  auto wifi = std::make_unique<FakeConnection>(ConnectionClass::WIFI);
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  FakeConnection* pWifi = wifi.get();
  FakeConnection* pCell = cell.get();

  ConnectionManager mgr(makeList(std::move(wifi), std::move(cell)),
                        ConnectionType::WIFI_PREFERRED);

  TEST_ASSERT_TRUE(mgr.init());
  TEST_ASSERT_EQUAL_INT(1, (int)pCell->events.size());
  TEST_ASSERT_EQUAL_STRING("not needed", pCell->events[0].c_str());
  TEST_ASSERT_EQUAL_INT(1, (int)pWifi->events.size());
  TEST_ASSERT_EQUAL_STRING("init:true", pWifi->events[0].c_str());
}

void test_nobody_hears_it_while_nothing_is_online() {
  auto wifi = std::make_unique<FakeConnection>(ConnectionClass::WIFI);
  auto cell = std::make_unique<FakeConnection>(ConnectionClass::CELLULAR);
  FakeConnection* pCell = cell.get();
  wifi->defaultInit = false;

  ConnectionManager mgr(makeList(std::move(wifi), std::move(cell)),
                        ConnectionType::WIFI_PREFERRED);

  TEST_ASSERT_TRUE(mgr.init());
  TEST_ASSERT_EQUAL_INT((int)ConnectionClass::CELLULAR, (int)mgr.getClass());
  for (const auto& event : pCell->events) {
    TEST_ASSERT_TRUE(event != "not needed");
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_failover_skips_dead_connection_and_selects_next);
  RUN_TEST(test_all_connections_down_reports_disconnected);
  RUN_TEST(test_maintain_false_when_no_current_connection);
  RUN_TEST(test_maintain_reflects_current_connection_health);
  RUN_TEST(test_client_accessors_safe_without_current_connection);
  RUN_TEST(test_single_connection_sets_class);
  RUN_TEST(test_recovering_comes_before_switching_off);
  RUN_TEST(test_with_another_connection_recovering_is_short);
  RUN_TEST(test_recovering_without_a_connection);
  RUN_TEST(test_the_others_hear_that_nobody_needs_them);
  RUN_TEST(test_nobody_hears_it_while_nothing_is_online);
  return UNITY_END();
}
