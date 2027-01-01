// PatientClient.h — stands between the encryption and the modem.
//
// The encryption (SSLClientESP32) can't tell "nothing yet" from "gone": it gets 0 in
// both cases and tries again. Sending on a dead connection is then a loop without an
// end, and a connection that closes during the handshake is waited for until the
// handshake's own limit. This client says -1 when it is over.
//
// It also cuts what is sent into pieces the modem takes (1500 bytes at most).
//
// Only needs a Client, so it is tested on a computer (test/native/test_patient_client).
#pragma once

#include <Arduino.h>
#if __has_include(<Client.h>)
#include <Client.h>
#endif
#include <stdint.h>

#include "managers/CoreDelay.h"

class PatientClient : public Client {
 public:
  // What a write answers when the connection is broken: -1 for the encryption.
  static const size_t BROKEN = (size_t)-1;
  static const size_t PIECE = 1400;
  // Nothing was taken for so long: give up.
  static const unsigned long SEND_LIMIT_MS = 20000;
  // The modem is asked every half second, and one wrong answer proves nothing.
  static const unsigned long GONE_MS = 1600;

  void use(Client *client) {
    inner_ = client;
    missing_ = false;
  }
  // It is known that the connection is gone, nobody has to find out.
  void over() { over_ = true; }

  int connect(IPAddress ip, uint16_t port) override {
    missing_ = over_ = false;
    return inner_ ? inner_->connect(ip, port) : 0;
  }
  int connect(const char *host, uint16_t port) override {
    missing_ = over_ = false;
    return inner_ ? inner_->connect(host, port) : 0;
  }

  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t *buf, size_t size) override {
    if (inner_ == nullptr || over_) {
      return BROKEN;
    }
    if (size == 0) {
      return 0;
    }
    const unsigned long started = millis();
    for (;;) {
      const size_t taken = inner_->write(buf, size > PIECE ? PIECE : size);
      if (taken != 0) {
        return taken;  // also BROKEN
      }
      if (gone() || millis() - started >= SEND_LIMIT_MS) {
        return BROKEN;
      }
      coreDelay(100);
    }
  }

  int read(uint8_t *buf, size_t size) override {
    if (inner_ == nullptr || over_) {
      return size > 0 ? -1 : 0;
    }
    const int got = inner_->read(buf, size);
    if (got > 0) {
      missing_ = false;
      return got;
    }
    return size > 0 && (got < 0 || gone()) ? -1 : 0;
  }
  int read() override {
    uint8_t b;
    return read(&b, 1) == 1 ? b : -1;
  }

  int available() override { return inner_ && !over_ ? inner_->available() : 0; }
  int peek() override { return inner_ ? inner_->peek() : -1; }
  void flush() override {
    if (inner_) inner_->flush();
  }
  void stop() override {
    if (inner_) inner_->stop();
  }
  uint8_t connected() override { return inner_ && !over_ ? inner_->connected() : 0; }
  operator bool() override { return inner_ != nullptr; }

 private:
  bool gone() {
    if (inner_->connected()) {
      missing_ = false;
      return false;
    }
    if (!missing_) {
      missing_ = true;
      missingSince_ = millis();
    }
    return millis() - missingSince_ >= GONE_MS;
  }

  Client *inner_ = nullptr;
  bool missing_ = false;
  volatile bool over_ = false;
  unsigned long missingSince_ = 0;
};
