/* HyphenRunner.h */
#ifndef HYPHEN_RUNNER_H
#define HYPHEN_RUNNER_H
#include "Ticker.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "Keeper.h"

class HyphenConnect;

// Brings the connection up and repairs it in a task of its own on core 0, so that
// the main loop never waits for the network. While the connection works, the main
// loop has it and no task is there. Who has it when is decided in Keeper.h.
class HyphenRunner
{
public:
  static HyphenRunner &get();
  // The connection should be there. Returns at once, the task does the work.
  void begin(HyphenConnect *hc);
  // The connection should be gone. True: the task still has it and switches it
  // off when its current attempt is over. False: the caller switches it off.
  bool end();
  void loop();
  bool ready();
  // Waits until the task is done. False when it still works after `timeoutMs`.
  bool settle(unsigned long timeoutMs);
  bool sendRegistration = true;
  void noRegistration() { sendRegistration = false; };
  void withRegistration() { sendRegistration = true; };

private:
  HyphenRunner();
  static void taskEntry(void *pv);
  void startTask();
  void work();
  bool repair();
  bool bringUp();
  void tearDown();
  void waitBeforeRetry(const char *what);
  void isUp(unsigned long since);
  hyphen::keeper::Keeper keeper;
  HyphenConnect *hyphen = nullptr;
  const int allocatedStack = 8192;
};

#endif
