// OwnRecord.h — what belongs to one board, and how it is kept beside the firmware.
//
// Its id, certificates, broker, WiFi and so on are a record at the end of the file
// area (the partition of the kind "spiffs"), written twice:
//
//   ... files ... | first copy, 16 KB | second copy, 16 KB |
//
// One copy, all numbers little endian:
//
//    0  8 bytes  "HyphenOw"
//    8  uint32   number of the record, one higher with every change, never 0
//   12  uint32   length of the entries in bytes
//   16  uint32   CRC-32 (the one of zip) of bytes 8 to 15 and the entries
//   20  entries  name, 0, uint32 length of the value, value, 0
//
// Hyphen Command Center writes the same. Change it only by adding names.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>
#include <utility>
#include <vector>

namespace hyphen {
namespace own {

const size_t COPY_SIZE = 0x4000;
const size_t AREA_SIZE = 2 * COPY_SIZE;
const size_t HEAD_SIZE = 20;
const char MAGIC[] = "HyphenOw";

using Bytes = std::vector<uint8_t>;

// Start with 0, then give the last result to go on.
inline uint32_t crc32(const void *data, size_t length, uint32_t crc = 0) {
  const uint8_t *at = (const uint8_t *)data;
  crc = ~crc;
  while (length--) {
    crc ^= *at++;
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0);
    }
  }
  return ~crc;
}

inline uint32_t number32(const uint8_t *at) {
  return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

inline void put32(Bytes &out, uint32_t value) {
  for (int i = 0; i < 4; i++) {
    out.push_back((uint8_t)(value >> (8 * i)));
  }
}

// Puts a record together.
class Writer {
 public:
  void add(const char *name, const char *value, size_t length) {
    entries_.insert(entries_.end(), name, name + strlen(name) + 1);
    put32(entries_, (uint32_t)length);
    entries_.insert(entries_.end(), value, value + length);
    entries_.push_back(0);
  }
  void add(const char *name, const char *value) { add(name, value, strlen(value)); }

  // Tells two records apart by what is in them.
  uint32_t mark() const { return crc32(entries_.data(), entries_.size()); }

  // Empty when it doesn't fit.
  Bytes done(uint32_t number) const {
    Bytes out;
    if (HEAD_SIZE + entries_.size() > COPY_SIZE) {
      return out;
    }
    out.reserve(HEAD_SIZE + entries_.size());
    out.insert(out.end(), MAGIC, MAGIC + 8);
    put32(out, number);
    put32(out, (uint32_t)entries_.size());
    put32(out, crc32(entries_.data(), entries_.size(), crc32(out.data() + 8, 8)));
    out.insert(out.end(), entries_.begin(), entries_.end());
    return out;
  }

 private:
  Bytes entries_;
};

// Reads a record. The values stay where they are as long as the record lives, and a 0
// follows each of them, so they can be used as text.
class Record {
 public:
  // The length of the whole record that begins like this, 0 when it isn't one.
  static size_t sizeFrom(const uint8_t *head) {
    if (memcmp(head, MAGIC, 8) != 0 || number32(head + 8) == 0) {
      return 0;
    }
    const uint32_t length = number32(head + 12);
    return length <= COPY_SIZE - HEAD_SIZE ? HEAD_SIZE + length : 0;
  }

  bool read(Bytes bytes) {
    bytes_.clear();
    if (bytes.size() < HEAD_SIZE || sizeFrom(bytes.data()) != bytes.size() ||
        number32(bytes.data() + 16) !=
            crc32(bytes.data() + HEAD_SIZE, bytes.size() - HEAD_SIZE, crc32(bytes.data() + 8, 8))) {
      return false;
    }
    bytes_ = std::move(bytes);
    return true;
  }

  bool there() const { return !bytes_.empty(); }
  uint32_t number() const { return there() ? number32(bytes_.data() + 8) : 0; }
  const Bytes &bytes() const { return bytes_; }

  // nullptr when the record doesn't have it.
  const char *get(const char *name, size_t *length = nullptr) const {
    size_t at = HEAD_SIZE;
    while (at < bytes_.size()) {
      const char *here = (const char *)bytes_.data() + at;
      const size_t left = bytes_.size() - at;
      const size_t named = strnlen(here, left);
      if (left < named + 1 + 4 + 1) {
        return nullptr;
      }
      const uint32_t size = number32((const uint8_t *)here + named + 1);
      if (size > left - (named + 1 + 4 + 1)) {
        return nullptr;
      }
      const char *value = here + named + 1 + 4;
      if (strcmp(here, name) == 0 && value[size] == 0) {
        if (length != nullptr) {
          *length = size;
        }
        return value;
      }
      at += named + 1 + 4 + size + 1;
    }
    return nullptr;
  }

 private:
  Bytes bytes_;
};

// The two copies. Flash is the area on a board, 0 is where the first copy begins.
//
// At any moment at least one copy is good: a copy is only erased when the other one
// was read back and is right.
template <typename Flash>
class Store {
 public:
  explicit Store(Flash &flash) : flash_(flash) {}

  // The newer one of the good copies.
  bool load(Record &record) {
    Record found[2];
    for (int i = 0; i < 2; i++) {
      found[i].read(copy(i));
      number_[i] = found[i].number();
    }
    newest_ = number_[1] > number_[0] ? 1 : 0;
    whole_ = found[0].there() && found[0].bytes() == found[1].bytes();
    record = std::move(found[newest_]);
    return record.there();
  }

  // Whether both copies are good and the same, as of the last load, save or repair.
  bool whole() const { return whole_; }

  // True when the new record is safe. load() has to come first, once.
  bool save(const Writer &entries) {
    const Bytes bytes = entries.done(number_[newest_] + 1);
    return !bytes.empty() && write(bytes);
  }

  // Writes the good copy over the other one.
  bool repair(const Record &record) {
    if (!whole_ && record.there() && record.number() == number_[newest_]) {
      whole_ = put(1 - newest_, record.bytes());
    }
    return whole_;
  }

 private:
  Bytes copy(int which) {
    const size_t at = which * COPY_SIZE;
    Bytes bytes(HEAD_SIZE);
    if (!flash_.read(at, bytes.data(), HEAD_SIZE)) {
      return Bytes();
    }
    const size_t size = Record::sizeFrom(bytes.data());
    if (size == 0) {
      return Bytes();
    }
    bytes.resize(size);
    return flash_.read(at, bytes.data(), size) ? bytes : Bytes();
  }

  bool write(const Bytes &bytes) {
    const int first = 1 - newest_;
    whole_ = false;
    if (!put(first, bytes)) {
      return false;
    }
    newest_ = first;
    whole_ = put(1 - first, bytes);
    return true;
  }

  bool put(int which, const Bytes &bytes) {
    const size_t at = which * COPY_SIZE;
    number_[which] = 0;
    if (!flash_.erase(at, COPY_SIZE) || !flash_.write(at, bytes.data(), bytes.size()) || copy(which) != bytes) {
      return false;
    }
    number_[which] = number32(bytes.data() + 8);
    return true;
  }

  Flash &flash_;
  uint32_t number_[2] = {0, 0};
  int newest_ = 0;
  bool whole_ = false;
};

// Which values count. A firmware that was built for one board has them inside; one
// that was built for all boards has not, and lives on the record.
//
// What is built in counts once: when it is other than at the last save. Otherwise it
// would undo at every start what was changed on the board since.
struct Choice {
  bool record;  // the record counts, or else what is built in
  bool save;    // what is built in should become the record
};

inline Choice choose(bool builtForOneBoard, const std::string &builtIn, const Record &record) {
  if (!builtForOneBoard) {
    return {record.there(), false};
  }
  const char *last = record.get("built");
  const bool same = last != nullptr && builtIn == last;
  return {same, !same};
}

}  // namespace own
}  // namespace hyphen
