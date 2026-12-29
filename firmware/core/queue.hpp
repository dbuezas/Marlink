// A short queue. An empty std::deque already takes some 560 bytes, this takes nothing.
#pragma once
#include <utility>
#include <vector>

namespace marlink {

// Unlike in a std::deque, references to the items are only good until something is added or removed.
template <class T>
class Queue : public std::vector<T> {
 public:
  // Moves all the others: fine for some dozens of small items.
  void pop_front() {
    this->erase(this->begin());
    if (this->empty() && this->capacity() > 8) std::vector<T>().swap(*this);  // after a rush, give the memory back
  }
};

}  // namespace marlink
