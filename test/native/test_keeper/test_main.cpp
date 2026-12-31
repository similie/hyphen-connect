// Native tests for include/Keeper.h: who holds the connection, the main loop or
// the background task.
//
// Repairing used to run in the main loop. With the server unreachable one round of
// attempts takes minutes, and a device measured nothing in all that time.
#include <unity.h>

#include <atomic>
#include <thread>
#include <vector>

#include "Keeper.h"

using hyphen::keeper::Keeper;
using hyphen::keeper::Step;

void setUp() {}
void tearDown() {}

// What the task does, with an answer for every step.
static std::vector<Step> run(Keeper &k, bool repairWorks, bool connectWorks) {
  std::vector<Step> seen;
  for (int i = 0; i < 20; i++) {
    const Step step = k.next();
    seen.push_back(step);
    if (step == Step::END) {
      return seen;
    }
    k.done(step, step == Step::REPAIR ? repairWorks : connectWorks);
  }
  return seen;
}

static void connected(Keeper &k) {
  TEST_ASSERT_TRUE(k.want());
  run(k, true, true);
  TEST_ASSERT_TRUE(k.ready());
}

static void same(std::vector<Step> expected, std::vector<Step> seen) {
  TEST_ASSERT_EQUAL_INT((int)expected.size(), (int)seen.size());
  for (size_t i = 0; i < expected.size(); i++) {
    TEST_ASSERT_EQUAL_INT((int)expected[i], (int)seen[i]);
  }
}

void test_first_start() {
  Keeper k;
  TEST_ASSERT_FALSE(k.ready());
  TEST_ASSERT_TRUE(k.want());
  TEST_ASSERT_FALSE(k.ready());  // not before the task is done
  TEST_ASSERT_TRUE(k.working());
  same({Step::CONNECT, Step::END}, run(k, true, true));
  TEST_ASSERT_TRUE(k.ready());
  TEST_ASSERT_FALSE(k.working());
}

void test_only_one_task() {
  Keeper k;
  TEST_ASSERT_TRUE(k.want());
  TEST_ASSERT_FALSE(k.want());
  TEST_ASSERT_FALSE(k.broken(true));
  run(k, true, true);
  TEST_ASSERT_FALSE(k.want());  // it is there already
}

void test_a_broken_session_is_opened_again() {
  Keeper k;
  connected(k);
  TEST_ASSERT_TRUE(k.broken(true));
  TEST_ASSERT_FALSE(k.ready());  // hands off from this moment
  same({Step::REPAIR, Step::END}, run(k, true, true));
  TEST_ASSERT_TRUE(k.ready());
}

void test_a_repair_that_fails_starts_from_the_beginning() {
  Keeper k;
  connected(k);
  TEST_ASSERT_TRUE(k.broken(true));
  same({Step::REPAIR, Step::TEAR_DOWN, Step::CONNECT, Step::END}, run(k, false, true));
  TEST_ASSERT_TRUE(k.ready());
}

void test_without_a_network_no_repair_is_tried() {
  Keeper k;
  connected(k);
  TEST_ASSERT_TRUE(k.broken(false));
  same({Step::TEAR_DOWN, Step::CONNECT, Step::END}, run(k, true, true));
  TEST_ASSERT_TRUE(k.ready());
}

void test_switching_off_when_connected_is_up_to_the_caller() {
  Keeper k;
  connected(k);
  TEST_ASSERT_FALSE(k.drop());
  TEST_ASSERT_FALSE(k.ready());
  TEST_ASSERT_FALSE(k.broken(true));  // nobody wants it back
  TEST_ASSERT_TRUE(k.want());
  same({Step::CONNECT, Step::END}, run(k, true, true));
}

void test_switching_off_in_the_middle_is_up_to_the_task() {
  Keeper k;
  TEST_ASSERT_TRUE(k.want());
  TEST_ASSERT_EQUAL_INT((int)Step::CONNECT, (int)k.next());
  TEST_ASSERT_TRUE(k.drop());
  // The attempt works after all. It must not count.
  k.done(Step::CONNECT, true);
  TEST_ASSERT_FALSE(k.ready());
  same({Step::TEAR_DOWN, Step::END}, run(k, true, true));
  TEST_ASSERT_FALSE(k.ready());
  TEST_ASSERT_FALSE(k.working());
}

void test_off_and_on_again_in_the_middle() {
  Keeper k;
  TEST_ASSERT_TRUE(k.want());
  k.next();
  TEST_ASSERT_TRUE(k.drop());
  TEST_ASSERT_FALSE(k.want());  // the running task sees to it
  k.done(Step::CONNECT, false);
  same({Step::TEAR_DOWN, Step::CONNECT, Step::END}, run(k, true, true));
  TEST_ASSERT_TRUE(k.ready());
}

void test_on_again_while_it_is_being_switched_off() {
  Keeper k;
  TEST_ASSERT_TRUE(k.want());
  k.next();
  k.drop();
  k.done(Step::CONNECT, false);
  TEST_ASSERT_EQUAL_INT((int)Step::TEAR_DOWN, (int)k.next());
  TEST_ASSERT_FALSE(k.want());
  k.done(Step::TEAR_DOWN, true);
  same({Step::CONNECT, Step::END}, run(k, true, true));
  TEST_ASSERT_TRUE(k.ready());
}

// Two real threads. The main loop switches it off and on and reports it broken as
// it likes; the client must never be used by both.
void test_never_both_at_once() {
  Keeper k;
  std::atomic<int> users{0};
  std::atomic<int> clashes{0};
  auto use = [&]() {
    if (users.fetch_add(1) != 0) clashes++;
    std::this_thread::yield();
    users.fetch_sub(1);
  };
  std::vector<std::thread> threads;
  auto start = [&]() {
    threads.emplace_back([&]() {
      unsigned n = 0;
      for (;;) {
        const Step step = k.next();
        if (step == Step::END) break;
        use();
        k.done(step, ++n % 3 != 0);
      }
    });
  };
  for (int i = 0; i < 3000; i++) {
    if (!k.working()) {
      for (auto &t : threads) t.join();
      threads.clear();
    }
    switch (i % 7) {
      case 0:
      case 3:
        if (k.want()) start();
        break;
      case 5:
        if (!k.drop()) use();
        break;
      default:
        if (k.ready()) {
          use();
          if (k.broken(i % 2 == 0)) start();
        }
    }
  }
  k.want() ? start() : (void)0;
  for (auto &t : threads) t.join();
  TEST_ASSERT_EQUAL_INT(0, clashes.load());
  TEST_ASSERT_TRUE(k.ready());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_first_start);
  RUN_TEST(test_only_one_task);
  RUN_TEST(test_a_broken_session_is_opened_again);
  RUN_TEST(test_a_repair_that_fails_starts_from_the_beginning);
  RUN_TEST(test_without_a_network_no_repair_is_tried);
  RUN_TEST(test_switching_off_when_connected_is_up_to_the_caller);
  RUN_TEST(test_switching_off_in_the_middle_is_up_to_the_task);
  RUN_TEST(test_off_and_on_again_in_the_middle);
  RUN_TEST(test_on_again_while_it_is_being_switched_off);
  RUN_TEST(test_never_both_at_once);
  return UNITY_END();
}
