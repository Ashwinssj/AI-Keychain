// The core's byte buffer for received UDP packets, without the FreeRTOS ring buffer below it.
#pragma once
#include <string.h>
#include <algorithm>
#include <string>
class cbuf {
 public:
  explicit cbuf(size_t size) : room_(size) {}
  size_t available() const { return d_.size(); }
  size_t size() { return room_; }
  size_t room() const { return room_ - d_.size(); }
  bool empty() const { return d_.empty(); }
  int peek() { return d_.empty() ? -1 : (uint8_t)d_[0]; }
  int read() { if (d_.empty()) return -1; uint8_t c = d_[0]; d_.erase(0, 1); return c; }
  size_t read(char* dst, size_t n) { n = std::min(n, d_.size()); memcpy(dst, d_.data(), n); d_.erase(0, n); return n; }
  size_t write(const char* src, size_t n) { n = std::min(n, room()); d_.append(src, n); return n; }
  void flush() { d_.clear(); }
 private:
  std::string d_;
  size_t room_;
};
