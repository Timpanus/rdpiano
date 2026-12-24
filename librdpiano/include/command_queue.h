#ifndef COMMAND_QUEUE_H
#define COMMAND_QUEUE_H

#include <stddef.h>

#include "mame_utils.h"

// Bytes waiting to be strobed into CPU-B. A fixed ring buffer: pushing never
// allocates, so it is safe on the audio thread (std::queue grows on demand).
// Callers check space() before pushing a whole message, so a full queue drops
// complete messages rather than splitting one.
class CommandQueue {
public:
  static constexpr size_t CAPACITY = 4096;

  bool empty() const { return count == 0; }
  size_t size() const { return count; }
  size_t space() const { return CAPACITY - count; }
  u8 front() const { return buf[head]; }
  u8 at(size_t i) const { return buf[(head + i) % CAPACITY]; }  // i < size()

  void pop() {
    if (count == 0)
      return;
    head = (head + 1) % CAPACITY;
    count--;
  }

  bool push(u8 byte) {
    if (count == CAPACITY) {
      dropped++;
      return false;
    }
    buf[(head + count) % CAPACITY] = byte;
    count++;
    return true;
  }

  void clear() { head = count = 0; }

  unsigned long dropped = 0;  // diagnostic: bytes refused because full

private:
  u8 buf[CAPACITY] = {0};
  size_t head = 0, count = 0;
};

#endif
