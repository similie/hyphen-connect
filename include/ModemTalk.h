// ModemTalk.h — what a SIM7600 says, and what to do when it stops.
//
// Pure functions of plain text, so they are tested on a computer with lines a real
// modem wrote (test/native/test_modem_talk). Cellular.cpp does the talking.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace hyphen {
namespace modem {

// ---- answers ----

// What follows "+NAME:" in an answer, without leading blanks. nullptr: not there.
// With the colon in the name, because a modem that restarted repeats the question first.
inline const char *after(const char *answer, const char *name) {
  const char *at = answer ? strstr(answer, name) : nullptr;
  if (at == nullptr) {
    return nullptr;
  }
  at += strlen(name);
  while (*at == ':' || *at == ' ') {
    at++;
  }
  return at;
}

// "+CEREG: 0,5" and the unasked "+CEREG: 5" are both 5. -1: no answer.
// 0 not searching, 1 home, 2 searching, 3 refused, 4 unknown, 5 roaming.
inline int registration(const char *answer) {
  const char *at = after(answer, "REG:");
  if (at == nullptr || *at < '0' || *at > '9') {
    return -1;
  }
  char *end = nullptr;
  const long first = strtol(at, &end, 10);
  return *end == ',' ? atoi(end + 1) : (int)first;
}

inline bool registered(int status) { return status == 1 || status == 5; }

// The modem's own internet service. It closes by itself when the network goes away
// and stays closed when the network returns, although the modem is registered again.
inline bool dataOpen(const char *answer) {
  const char *at = after(answer, "+NETOPEN:");
  return at != nullptr && *at == '1';
}

// "+CIPSEND: 0,1400,1400" -> 1400. 0: its buffer is full. -1: the connection is gone.
inline int sent(const char *receipt) {
  const char *last = receipt ? strrchr(receipt, ',') : nullptr;
  return last == nullptr ? -1 : atoi(last + 1);
}

// The head of received data, " 2,0,384,1200": 384 bytes follow and 1200 are left. 1: here
// it is. 0: this is only the news that something arrived. -1: not understood.
inline int received(const char *head, int &coming, int &left) {
  char *at = nullptr;
  const long mode = strtol(head, &at, 10);
  if (at == head || *at != ',') {
    return -1;
  }
  if (mode == 1) {
    return 0;
  }
  strtol(at + 1, &at, 10);  // which connection
  if (mode != 2 || *at != ',') {
    return -1;
  }
  coming = (int)strtol(at + 1, &at, 10);
  if (*at != ',' || coming < 0) {
    return -1;
  }
  left = (int)strtol(at + 1, &at, 10);
  return left < 0 ? -1 : 1;
}

// Listens for "+CIPEVENT": the network closed the internet service, and all connections
// with it. The modem library must not see it. It answers by closing the service once more,
// in the middle of whatever was going on, and waits a minute for a word that doesn't come.
class Ear {
 public:
  // The letter to pass on
  char hear(char c) {
    static const char NEWS[] = "+CIPEVENT";
    at_ = c == NEWS[at_] ? at_ + 1 : c == NEWS[0] ? 1 : 0;
    if (NEWS[at_] != '\0') {
      return c;
    }
    at_ = 0;
    closed_++;
    return 't';
  }
  // How often it was closed so far
  uint32_t closed() const { return closed_; }

 private:
  uint8_t at_ = 0;
  volatile uint32_t closed_ = 0;
};

// IMEI, IMSI and the number of the SIM card. Something else that the modem says at the
// same moment can end up in their place, and they are only asked once.
inline bool isNumber(const char *text) {
  size_t length = 0;
  for (const char *c = text; *c != '\0'; c++, length++) {
    const bool digit = (*c >= '0' && *c <= '9') || ((*c == 'F' || *c == 'f') && length >= 18);
    if (!digit) {
      return false;
    }
  }
  return length >= 14 && length <= 22;
}
inline bool isName(const char *text) { return *text != '\0' && *text != '+' && strchr(text, ':') == nullptr; }

// How often the PIN may still be tried: "+SPIC: 3,10,3,10" -> 3. -1: it doesn't say.
inline int pinTriesLeft(const char *answer) {
  const char *at = after(answer, "+SPIC:");
  return at == nullptr ? -1 : atoi(at);
}

// The access point name of one context: +CGDCONT: 1,"IP","internet","0.0.0.0",0,0
inline bool apn(const char *answer, int context, char *out, size_t size) {
  const char *at = answer;
  while ((at = after(at, "+CGDCONT:")) != nullptr) {
    if (atoi(at) != context) {
      continue;
    }
    for (int quote = 0; quote < 3; quote++) {
      at = strchr(at, '"');
      if (at == nullptr) {
        return false;
      }
      at++;
    }
    const char *end = strchr(at, '"');
    if (end == nullptr || (size_t)(end - at) >= size) {
      return false;
    }
    memcpy(out, at, end - at);
    out[end - at] = '\0';
    return true;
  }
  return false;
}

// ---- where it is ----

struct Position {
  double lat = 0;  // degrees, south is negative
  double lon = 0;  // degrees, west is negative
  float altitude = 0;  // metres above the sea
  float speed = 0;     // knots
  float hdop = 0;      // how good it is: below 2 is good, above 10 is a guess
  int satellites = 0;
  uint32_t time = 0;  // seconds since 1970, UTC
};

// "11512.345678" is 115 degrees and 12.345678 minutes.
inline double decimal(const char *text) {
  const double value = strtod(text, nullptr);
  const double whole = floor(value / 100);
  return whole + (value - whole * 100) / 60;
}

inline uint32_t seconds(int year, int month, int day, int hour, int minute, int second) {
  const int y = month <= 2 ? year - 1 : year;
  const int era = y / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = (int64_t)era * 146097 + doe - 719468;
  return (uint32_t)(days * 86400 + hour * 3600 + minute * 60 + second);
}

// The answer to AT+CGNSSINFO:
//   2,09,05,00,3113.330650,N,12121.262554,E,131117,091918.0,32.9,0.0,255.0,1.1,0.8,0.7
// mode, satellites of every system, lat, N/S, lon, E/W, date, time, altitude, speed,
// course, PDOP, HDOP, VDOP. How many systems there are depends on the modem's own
// software, so the place of N or S counts. False: it doesn't know where it is.
inline bool position(const char *raw, Position &out) {
  const int MOST = 24;
  const char *field[MOST];
  int fields = 0, north = -1;
  if (raw == nullptr) {
    return false;
  }
  field[fields++] = raw;
  for (const char *c = raw; *c != '\0' && fields < MOST; c++) {
    if (*c == ',') {
      field[fields++] = c + 1;
    }
  }
  for (int i = 0; i < fields; i++) {
    if ((*field[i] == 'N' || *field[i] == 'S') && field[i][1] == ',') {
      north = i;
      break;
    }
  }
  if (north < 2 || north + 6 >= fields) {
    return false;
  }
  const char east = *field[north + 2];
  if ((east != 'E' && east != 'W') || *field[north - 1] == ',' || *field[north + 1] == ',') {
    return false;
  }
  Position p;
  p.lat = decimal(field[north - 1]) * (*field[north] == 'S' ? -1 : 1);
  p.lon = decimal(field[north + 1]) * (east == 'W' ? -1 : 1);
  if (p.lat < -90 || p.lat > 90 || p.lon < -180 || p.lon > 180 || (p.lat == 0 && p.lon == 0)) {
    return false;
  }
  for (int i = 1; i < north - 1; i++) {
    p.satellites += atoi(field[i]);
  }
  p.altitude = strtof(field[north + 5], nullptr);
  p.speed = strtof(field[north + 6], nullptr);
  p.hdop = north + 9 < fields ? strtof(field[north + 9], nullptr) : 0;
  const long date = atol(field[north + 3]);         // ddmmyy
  const long clock = atol(field[north + 4]);        // hhmmss
  if (date > 0) {
    p.time = seconds(2000 + date % 100, date / 100 % 100, date / 10000, clock / 10000,
                     clock / 100 % 100, clock % 100);
  }
  out = p;
  return true;
}

// ---- getting it back ----

enum class Step {
  NOTHING,  // the modem does its part, so the trouble is somewhere else
  WAIT,     // it looks for a network by itself, give it time
  REOPEN,   // close and open its internet service, takes a second
  RADIO,    // radio off and on, a new registration
  ROUSE,    // it is silent: it may be waiting for the rest of a message
  POWER,    // switch it off and on
};

struct State {
  bool answers;     // says OK to AT
  bool registered;  // has a network
  bool data;        // its internet service is open
};

// From gentle to rough. One step a time, and back to the beginning when it was quiet
// for a while, or sooner when the step before had helped and this is a new fault. Cutting the power helps against nearly everything, but it costs more
// than half a minute each time and the network doesn't like it either.
class Ladder {
 public:
  static const uint32_t QUIET_MS = 15UL * 60 * 1000;
  static const uint32_t HELPED_MS = 2UL * 60 * 1000;
  static const uint32_t REST_MS = 60UL * 60 * 1000;

  Step next(const State &state, uint32_t now) {
    const uint32_t quiet = now - last_;
    if (quiet > QUIET_MS || (helped_ && quiet > HELPED_MS && !(state.registered && state.data))) {
      level_ = 0;
    }
    helped_ = false;
    last_ = now;
    if (!state.answers) {
      if (!roused_) {
        roused_ = true;
        return Step::ROUSE;
      }
      return power(now);
    }
    roused_ = false;
    if (state.registered && state.data && cycled_ && now - cycledAt_ < REST_MS) {
      // Everything was tried not long ago and the modem is fine. The server isn't.
      return Step::NOTHING;
    }
    switch (level_++) {
      case 0:
        return state.registered ? Step::REOPEN : Step::WAIT;
      case 1:
        return Step::RADIO;
      default:
        return power(now);
    }
  }

  // The modem has a network and its internet service is open again. Whether the server
  // answers is another question, so this doesn't forget everything.
  void helped(uint32_t now) {
    helped_ = true;
    last_ = now;
  }

  // The server was reached.
  void works() {
    level_ = 0;
    roused_ = false;
    cycled_ = false;
  }

 private:
  Step power(uint32_t now) {
    level_ = 0;
    roused_ = false;
    cycled_ = true;
    cycledAt_ = now;
    return Step::POWER;
  }

  int level_ = 0;
  uint32_t last_ = 0;
  bool helped_ = false;
  bool roused_ = false;
  bool cycled_ = false;
  uint32_t cycledAt_ = 0;
};

}  // namespace modem
}  // namespace hyphen
