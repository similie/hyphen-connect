// Keeper.h — who holds the connection: the main loop or the background task.
//
// Bringing a connection up, and repairing one, can block for minutes: a name
// lookup, a connect and a TLS handshake each have a timeout of their own, and
// several attempts follow one another. All of that belongs in the background task
// (HyphenRunner), so that the main loop goes on measuring.
//
// The MQTT client must never be used by two tasks at once. So exactly one side has
// it at any time:
//
//   ready()  the main loop has it. It sends, receives, and looks after it.
//   else     the background task has it, or there is no connection. The main loop
//            keeps its hands off until ready() is true again.
//
// This class only decides. It does no I/O and is tested on a computer
// (test/native/test_keeper).
#pragma once

#include <mutex>

namespace hyphen {
namespace keeper {

enum class Step {
  REPAIR,     // the network is there, only the session is gone: open it again
  CONNECT,    // bring everything up, and go on until it works
  TEAR_DOWN,  // close the session and switch the radio off
  END,        // nothing left to do, the task ends
};

class Keeper {
 public:
  // ---- for the main loop ----

  bool ready() const { return ready_; }
  bool wanted() const { return wanted_; }
  // The background task has the connection.
  bool working() const { return working_; }

  // The connection should be there. True: start the task. False: nothing to
  // start, it is there already or the running task sees to it.
  bool want() {
    std::lock_guard<std::mutex> hold(lock_);
    wanted_ = true;
    if (working_ || ready_) {
      return false;
    }
    working_ = true;
    return true;
  }

  // The connection should be gone. True: the running task switches it off as soon
  // as its current attempt is over. False: the caller has it and does that.
  bool drop() {
    std::lock_guard<std::mutex> hold(lock_);
    wanted_ = false;
    ready_ = false;
    if (working_) {
      return true;
    }
    up_ = false;
    open_ = false;
    repair_ = false;
    return false;
  }

  // The main loop found the connection broken and hands it over. repairable:
  // the network itself still works. True: start the task.
  bool broken(bool repairable) {
    std::lock_guard<std::mutex> hold(lock_);
    if (!wanted_ || working_) {
      return false;
    }
    ready_ = false;
    up_ = false;
    open_ = true;
    repair_ = repairable;
    working_ = true;
    return true;
  }

  // ---- for the background task ----

  // What to do next. After END the task must not touch the connection any more.
  Step next() {
    std::lock_guard<std::mutex> hold(lock_);
    if (!wanted_) {
      if (open_) {
        return Step::TEAR_DOWN;
      }
      working_ = false;
      return Step::END;
    }
    if (up_) {
      working_ = false;
      ready_ = true;
      return Step::END;
    }
    if (repair_) {
      return Step::REPAIR;
    }
    return open_ ? Step::TEAR_DOWN : Step::CONNECT;
  }

  void done(Step step, bool worked) {
    std::lock_guard<std::mutex> hold(lock_);
    repair_ = false;
    open_ = step != Step::TEAR_DOWN;
    up_ = open_ && worked;
  }

 private:
  std::mutex lock_;
  volatile bool wanted_ = false;
  volatile bool ready_ = false;
  volatile bool working_ = false;
  bool up_ = false;      // the last step brought it up
  bool open_ = false;    // something is there that has to be closed
  bool repair_ = false;  // try the quick way first
};

}  // namespace keeper
}  // namespace hyphen
