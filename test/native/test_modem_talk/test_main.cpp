// What the modem says (include/ModemTalk.h). The lines are from a SIM7600G-H.
#include <unity.h>

#include <initializer_list>

#include "ModemTalk.h"

using namespace hyphen::modem;

void setUp() {}
void tearDown() {}

void test_registration() {
  TEST_ASSERT_EQUAL_INT(5, registration("\r\n+CEREG: 0,5\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(2, registration("\r\n+CGREG: 0,2\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(1, registration("\r\n+CGREG: 2,1,\"4341\",\"7BB9\"\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(4, registration("\r\n+CEREG: 4\r\n"));
  TEST_ASSERT_EQUAL_INT(-1, registration("\r\nERROR\r\n"));
  TEST_ASSERT_EQUAL_INT(-1, registration(""));
  TEST_ASSERT_EQUAL_INT(-1, registration(nullptr));
  TEST_ASSERT_TRUE(registered(1));
  TEST_ASSERT_TRUE(registered(5));
  for (int no : {-1, 0, 2, 3, 4}) {
    TEST_ASSERT_FALSE(registered(no));
  }
}

// Registered again after a break, and still closed: this is what looked like a modem
// that hangs.
void test_internet_service() {
  TEST_ASSERT_TRUE(dataOpen("\r\n+NETOPEN: 1\r\n\r\nOK\r\n"));
  TEST_ASSERT_FALSE(dataOpen("\r\n+NETOPEN: 0\r\n\r\nOK\r\n"));
  TEST_ASSERT_FALSE(dataOpen("\r\nERROR\r\n"));
}

// A modem that restarted by itself repeats every question before it answers.
void test_answers_with_the_question_in_front() {
  char name[32];
  TEST_ASSERT_TRUE(dataOpen("AT+NETOPEN?\r\r\n+NETOPEN: 1\r\n\r\nOK\r\n"));
  TEST_ASSERT_FALSE(dataOpen("AT+NETOPEN?\r\r\n+NETOPEN: 0\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(5, registration("AT+CEREG?\r\r\n+CEREG: 0,5\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(3, pinTriesLeft("AT+SPIC\r\r\n+SPIC: 3,10,3,10\r\n\r\nOK\r\n"));
  TEST_ASSERT_TRUE(apn("AT+CGDCONT?\r\r\n+CGDCONT: 1,\"IP\",\"internet\",\"0.0.0.0\",0,0\r\n", 1, name, sizeof(name)));
  TEST_ASSERT_EQUAL_STRING("internet", name);
}

void test_received() {
  int coming = -5, left = -5;
  TEST_ASSERT_EQUAL_INT(1, received(" 2,0,384,1200\r", coming, left));
  TEST_ASSERT_EQUAL_INT(384, coming);
  TEST_ASSERT_EQUAL_INT(1200, left);
  TEST_ASSERT_EQUAL_INT(0, received(" 1,0\r", coming, left));  // news, in between
  for (const char *odd : {"", " 2,0\r", " 2,0,384\r", " 2,0,-4,0\r", " 4,0,384\r", "OK"}) {
    TEST_ASSERT_EQUAL_INT(-1, received(odd, coming, left));
  }
}

// The library must not see it, everything else has to arrive as it is.
void test_hides_the_closed_network_from_the_library() {
  Ear ear;
  char out[80];
  const char *in = "\r\n+CIPRXGET: 1,0\r\n+CIP+CIPEVENT: NETWORK CLOSED UNEXPECTEDLY\r\n";
  size_t i = 0;
  for (; in[i] != '\0'; i++) {
    out[i] = ear.hear(in[i]);
  }
  out[i] = '\0';
  TEST_ASSERT_EQUAL_STRING("\r\n+CIPRXGET: 1,0\r\n+CIP+CIPEVENt: NETWORK CLOSED UNEXPECTEDLY\r\n", out);
  TEST_ASSERT_EQUAL_UINT32(1, ear.closed());
  for (const char *c = "+CIPEVENT+CIPEVEN"; *c != '\0'; c++) {
    ear.hear(*c);
  }
  TEST_ASSERT_EQUAL_UINT32(2, ear.closed());
}

// Asked once and kept, so nothing else may end up in their place.
void test_numbers_and_names() {
  TEST_ASSERT_TRUE(isNumber("860000000000001"));
  TEST_ASSERT_TRUE(isNumber("8944000000000000001F"));
  for (const char *no : {"", "+CIPRXGET: 1,0", "OK", "ERROR", "86000", "860000000000001 OK", "FFFFFFFFFFFFFFF"}) {
    TEST_ASSERT_FALSE(isNumber(no));
  }
  TEST_ASSERT_TRUE(isName("SIMCOM_SIM7600G-H"));
  TEST_ASSERT_FALSE(isName("+CIPRXGET: 1,0"));
  TEST_ASSERT_FALSE(isName(""));
}

void test_receipt() {
  TEST_ASSERT_EQUAL_INT(1400, sent(" 0,1400,1400\r"));
  TEST_ASSERT_EQUAL_INT(0, sent(" 0,1400,0\r"));
  TEST_ASSERT_EQUAL_INT(-1, sent(" 0,1400,-1\r"));
  TEST_ASSERT_EQUAL_INT(-1, sent(""));
}

void test_pin_tries() {
  TEST_ASSERT_EQUAL_INT(3, pinTriesLeft("\r\n+SPIC: 3,10,3,10\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(1, pinTriesLeft("\r\n+SPIC: 1,10,3,10\r\n\r\nOK\r\n"));
  TEST_ASSERT_EQUAL_INT(-1, pinTriesLeft("\r\nERROR\r\n"));
}

static const char *CONTEXTS =
    "\r\n+CGDCONT: 1,\"IP\",\"internet\",\"0.0.0.0\",0,0,0,0\r\n"
    "+CGDCONT: 2,\"IPV4V6\",\"ims\",\"0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0\",0,0,0,0\r\n"
    "+CGDCONT: 3,\"IPV4V6\",\"\",\"0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0\",0,0,0,1\r\n\r\nOK\r\n";

void test_apn() {
  char name[32];
  TEST_ASSERT_TRUE(apn(CONTEXTS, 1, name, sizeof(name)));
  TEST_ASSERT_EQUAL_STRING("internet", name);
  TEST_ASSERT_TRUE(apn(CONTEXTS, 2, name, sizeof(name)));
  TEST_ASSERT_EQUAL_STRING("ims", name);
  TEST_ASSERT_TRUE(apn(CONTEXTS, 3, name, sizeof(name)));
  TEST_ASSERT_EQUAL_STRING("", name);
  TEST_ASSERT_FALSE(apn(CONTEXTS, 4, name, sizeof(name)));
  TEST_ASSERT_FALSE(apn("\r\nOK\r\n", 1, name, sizeof(name)));
  char small[4];
  TEST_ASSERT_FALSE(apn(CONTEXTS, 1, small, sizeof(small)));
}

// Equal to about a centimetre.
#define AT(expected, got) TEST_ASSERT_INT32_WITHIN(1, lround((expected) * 1e7), lround((got) * 1e7))

void test_position() {
  Position p;
  // from the modem's manual
  TEST_ASSERT_TRUE(position("2,09,05,00,3113.330650,N,12121.262554,E,131117,091918.0,32.9,0.0,255.0,1.1,0.8,0.7", p));
  AT(31.2221775, p.lat);
  AT(121.3543759, p.lon);
  TEST_ASSERT_EQUAL_INT(14, p.satellites);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 32.9, p.altitude);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 0.8, p.hdop);
  TEST_ASSERT_EQUAL_UINT32(1510564758, p.time);
}

void test_position_south_and_west() {
  Position p;
  TEST_ASSERT_TRUE(position("3,07,,01,0030.000000,S,00015.000000,W,010127,000000.0,5,0,,2,1.2,1", p));
  AT(-0.5, p.lat);
  AT(-0.25, p.lon);
  TEST_ASSERT_EQUAL_INT(8, p.satellites);
  TEST_ASSERT_EQUAL_UINT32(1798761600, p.time);
}

// One more satellite system in the list must not move everything by one.
void test_position_with_another_system() {
  Position p;
  TEST_ASSERT_TRUE(position("3,04,03,02,01,3113.330650,N,12121.262554,E,131117,091918.0,32.9,0.0,255.0,1.1,0.8,0.7", p));
  AT(31.2221775, p.lat);
  TEST_ASSERT_EQUAL_INT(10, p.satellites);
}

void test_no_position() {
  Position p;
  p.lat = 7;
  TEST_ASSERT_FALSE(position(",,,,,,,,,,,,,,,", p));
  TEST_ASSERT_FALSE(position("", p));
  TEST_ASSERT_FALSE(position(nullptr, p));
  TEST_ASSERT_FALSE(position("2,09,05,00,3113.33", p));
  TEST_ASSERT_FALSE(position("2,09,05,00,,N,,E,131117,091918.0,32.9,0.0,,1,1,1", p));
  TEST_ASSERT_FALSE(position("2,09,05,00,9913.33,N,12121.26,E,131117,091918.0,32.9,0.0,,1,1,1", p));
  AT(7, p.lat);  // untouched
}

// ---- the steps ----

static const State FINE = {true, true, true}, CLOSED = {true, true, false},
                   LOST = {true, false, false}, SILENT = {false, false, false};
#define STEP(expected, state, now) TEST_ASSERT_EQUAL_INT((int)Step::expected, (int)ladder.next(state, now))

void test_gentle_first() {
  Ladder ladder;
  STEP(REOPEN, CLOSED, 1000);
  STEP(RADIO, CLOSED, 2000);
  STEP(POWER, CLOSED, 3000);
}

void test_a_lost_network_gets_time() {
  Ladder ladder;
  STEP(WAIT, LOST, 1000);
  STEP(RADIO, LOST, 61000);
  STEP(POWER, LOST, 250000);
  STEP(WAIT, LOST, 300000);  // and again, for as long as it takes
}

void test_silence() {
  Ladder ladder;
  STEP(ROUSE, SILENT, 1000);
  STEP(POWER, SILENT, 5000);
  STEP(ROUSE, SILENT, 60000);
  STEP(REOPEN, CLOSED, 61000);  // it helped
  STEP(ROUSE, SILENT, 62000);   // so it is tried again the next time
}

// The server is down, for hours. The modem is not to blame and is left alone.
void test_the_servers_fault() {
  Ladder ladder;
  STEP(REOPEN, FINE, 1000);
  STEP(RADIO, FINE, 60000);
  STEP(POWER, FINE, 120000);
  for (uint32_t at = 180000; at < 120000 + Ladder::REST_MS; at += 60000) {
    STEP(NOTHING, FINE, at);
  }
  STEP(REOPEN, FINE, 120000 + Ladder::REST_MS);
  ladder.works();
  STEP(REOPEN, FINE, 120000 + Ladder::REST_MS + 5000);
}

// While it rests, a real fault is still taken care of.
void test_resting_is_not_sleeping() {
  Ladder ladder;
  STEP(REOPEN, FINE, 1000);
  STEP(RADIO, FINE, 60000);
  STEP(POWER, FINE, 120000);
  STEP(NOTHING, FINE, 180000);
  STEP(REOPEN, CLOSED, 240000);
}

void test_quiet_starts_again() {
  Ladder ladder;
  STEP(REOPEN, CLOSED, 1000);
  STEP(REOPEN, CLOSED, 1000 + Ladder::QUIET_MS + 1);
}

// The network goes away every ten minutes: reopening helped the last time, so again.
void test_a_new_fault_starts_gently() {
  Ladder ladder;
  for (uint32_t at = 1000; at < 7200000; at += 600000) {
    STEP(REOPEN, CLOSED, at);
    ladder.helped(at + 300);
  }
}

// It helps, but only for seconds: that is the same fault.
void test_helping_for_seconds_is_not_helping() {
  Ladder ladder;
  STEP(REOPEN, CLOSED, 1000);
  ladder.helped(1300);
  STEP(RADIO, CLOSED, 30000);
  ladder.helped(40000);
  STEP(POWER, CLOSED, 70000);
}

// All looks well and the server still can't be reached.
void test_looking_well_is_not_helping() {
  Ladder ladder;
  STEP(REOPEN, FINE, 1000);
  ladder.helped(1300);
  STEP(RADIO, FINE, 400000);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_registration);
  RUN_TEST(test_internet_service);
  RUN_TEST(test_answers_with_the_question_in_front);
  RUN_TEST(test_received);
  RUN_TEST(test_hides_the_closed_network_from_the_library);
  RUN_TEST(test_numbers_and_names);
  RUN_TEST(test_receipt);
  RUN_TEST(test_pin_tries);
  RUN_TEST(test_apn);
  RUN_TEST(test_position);
  RUN_TEST(test_position_south_and_west);
  RUN_TEST(test_position_with_another_system);
  RUN_TEST(test_no_position);
  RUN_TEST(test_gentle_first);
  RUN_TEST(test_a_lost_network_gets_time);
  RUN_TEST(test_silence);
  RUN_TEST(test_the_servers_fault);
  RUN_TEST(test_resting_is_not_sleeping);
  RUN_TEST(test_quiet_starts_again);
  RUN_TEST(test_a_new_fault_starts_gently);
  RUN_TEST(test_helping_for_seconds_is_not_helping);
  RUN_TEST(test_looking_well_is_not_helping);
  return UNITY_END();
}
