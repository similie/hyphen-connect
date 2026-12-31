// Receipts.h — notices the receipts that the broker sends for messages.
//
// A message with QoS 1 is answered with a receipt (PUBACK). PubSubClient reads it
// and throws it away, so it can't say whether a message arrived. This sits between
// PubSubClient and the network, passes everything on, and counts the receipts.
#pragma once

#include <Arduino.h>
#ifndef HYPHEN_NATIVE_TEST
#include <Client.h>
#endif
#include <stdint.h>

namespace hyphen {
namespace receipts {

// Follows the packets in what the broker sends, one byte at a time: a type, a
// length of up to four bytes, and that many bytes after it.
class Reader {
 public:
  void reset() {
    part_ = Part::TYPE;
    left_ = 0;
  }

  // Not in the middle of a packet.
  bool between() const { return part_ == Part::TYPE; }

  // True for the last byte of a receipt.
  bool take(uint8_t byte) {
    switch (part_) {
      case Part::TYPE:
        receipt_ = (byte & 0xF0) == 0x40;
        left_ = 0;
        shift_ = 0;
        part_ = Part::LENGTH;
        return false;
      case Part::LENGTH:
        left_ |= (uint32_t)(byte & 0x7F) << shift_;
        shift_ += 7;
        if ((byte & 0x80) != 0 && shift_ < 28) {
          return false;
        }
        part_ = left_ > 0 ? Part::REST : Part::TYPE;
        return false;
      case Part::REST:
        if (--left_ > 0) {
          return false;
        }
        part_ = Part::TYPE;
        return receipt_;
    }
    return false;
  }

 private:
  enum class Part : uint8_t { TYPE, LENGTH, REST };
  Part part_ = Part::TYPE;
  bool receipt_ = false;
  uint8_t shift_ = 0;
  uint32_t left_ = 0;
};

class WatchedClient : public Client {
 public:
  WatchedClient &watch(Client &client) {
    client_ = &client;
    reader_.reset();
    return *this;
  }

  // How many receipts came in since the start.
  uint32_t count() const { return count_; }

  int connect(IPAddress ip, uint16_t port) override {
    reader_.reset();
    return client_ ? client_->connect(ip, port) : 0;
  }
  int connect(const char *host, uint16_t port) override {
    reader_.reset();
    return client_ ? client_->connect(host, port) : 0;
  }
  size_t write(uint8_t byte) override { return client_ ? client_->write(byte) : 0; }
  size_t write(const uint8_t *buf, size_t size) override {
    return client_ ? client_->write(buf, size) : 0;
  }
  // When the connection breaks, the TLS clients answer with an error below 0 once.
  // PubSubClient takes everything but 0 for data, and would wait for it until
  // MQTT_SOCKET_TIMEOUT, in the main loop. Between two packets it means: nothing.
  int available() override {
    const int there = client_ ? client_->available() : 0;
    return there < 0 && reader_.between() ? 0 : there;
  }
  int read() override {
    const int byte = client_ ? client_->read() : -1;
    if (byte >= 0) {
      see((uint8_t)byte);
    }
    return byte;
  }
  int read(uint8_t *buf, size_t size) override {
    const int got = client_ ? client_->read(buf, size) : -1;
    for (int i = 0; i < got; i++) {
      see(buf[i]);
    }
    return got;
  }
  int peek() override { return client_ ? client_->peek() : -1; }
  void flush() override {
    if (client_) {
      client_->flush();
    }
  }
  void stop() override {
    if (client_) {
      client_->stop();
    }
    reader_.reset();
  }
  uint8_t connected() override { return client_ ? client_->connected() : 0; }
  operator bool() override { return client_ && (bool)*client_; }

 private:
  void see(uint8_t byte) {
    if (reader_.take(byte)) {
      count_++;
    }
  }
  Client *client_ = nullptr;
  Reader reader_;
  uint32_t count_ = 0;
};

}  // namespace receipts
}  // namespace hyphen
