// Shared by the three tests: random numbers, a report of differences, memory that can run out on command.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

struct Rng {                                       // splitmix64: same numbers on every run
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed) {}
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? (uint32_t)((next() >> 32) * n >> 32) : 0; }
  bool chance(uint32_t percent) { return below(100) < percent; }
};

// Text as it can be read in a report: "ab\x00c" (5 bytes)
inline std::string show(const std::string& t) {
  std::string o = "\"";
  for (unsigned char c : t.substr(0, 120)) {
    char b[8];
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c >= 32 && c < 127) o += (char)c;
    else { snprintf(b, sizeof(b), "\\x%02x", c); o += b; }
  }
  o += t.size() > 120 ? "...\"" : "\"";
  return t.size() > 24 ? o + " (" + std::to_string(t.size()) + " bytes)" : o;
}

// Every difference is counted under its name; the first two of each are printed. Any at all = the test fails.
struct Report {
  std::map<std::string, long> found;
  long checks = 0;
  void differ(const std::string& what, const std::string& input, const std::string& arduino, const std::string& now) {
    if (++found[what] <= 2)
      printf("DIFFERENT  %s\n    input    %s\n    arduino  %s\n    new      %s\n", what.c_str(), input.c_str(), arduino.c_str(), now.c_str());
  }
  void same(const std::string& what, const std::string& input, const std::string& arduino, const std::string& now) {
    checks++;
    if (arduino != now) differ(what, input, show(arduino), show(now));
  }
  void expect(bool ok, const char* what, const std::string& detail = "") {
    checks++;
    if (!ok && ++found[what] <= 2) printf("FAILED     %s  %s\n", what, detail.c_str());
  }
  int finish(const char* name) {
    for (auto& f : found) printf("  %ld x %s\n", f.second, f.first.c_str());
    printf("%s: %s (%ld checks)\n", found.empty() ? "PASS" : "FAIL", name, checks);
    return found.empty() ? 0 : 1;
  }
};

// malloc, realloc and free of the code under test go through alloc.cpp (linker option --wrap).
namespace Memory {
extern int failPercent;                            // how many of the requests fail right now
extern long asked, failed, live;                   // requests, failures, blocks in use
struct Short {                                     // memory is short as long as this object lives
  long before = failed;
  explicit Short(int percent = 100) { failPercent = percent; }
  ~Short() { failPercent = 0; }
  bool happened() const { return failed != before; }
};
}  // namespace Memory
