// The new Print against Arduino's own Print.cpp: the same calls must write the same bytes and return the same
// number, on four kinds of output: byte by byte like the display, in blocks like the USB console, one that is full
// after a few bytes, and one that refuses some bytes in between.
#include "common.h"
#include "ref.h"

#include "Print.h"

#include <limits>

namespace {

Report report;

template <class P> struct Bytes : P {              // the display only has write(one byte)
  std::string o;
  size_t room = (size_t)-1;                        // bytes it still takes
  unsigned picky = 0, asked = 0;                   // it refuses every so-many-th byte
  using P::write;
  size_t write(uint8_t c) override {
    if (!room || (picky && ++asked % picky == 0)) return 0;
    room--;
    o += (char)c;
    return 1;
  }
};
template <class P> struct Blocks : Bytes<P> {      // the console has its own write(block)
  using Bytes<P>::write;
  size_t write(const uint8_t* data, size_t n) override {
    n = std::min(n, this->room);
    this->room -= n;
    this->o.append((const char*)data, n);
    return n;
  }
};

struct Arduino { typedef ref::Print P; typedef ref::String S; typedef const ref::__FlashStringHelper* F; };
struct Native { typedef ::Print P; typedef ::String S; typedef const ::__FlashStringHelper* F; };

// call(paper, version) runs once per kind of output on each of the two.
template <class Call> void both(const char* what, const std::string& input, Rng& g, Call call) {
  size_t rooms[] = {(size_t)-1, (size_t)-1, g.below(12), (size_t)-1};
  for (int kind = 0; kind < 4; kind++) {
    std::string out[2];
    size_t n[2];
    auto run = [&](auto& paper, auto version, int i) {
      paper.room = rooms[kind];
      paper.picky = kind == 3 ? 5 : 0;
      n[i] = call(static_cast<typename decltype(version)::P&>(paper), version);
      out[i] = paper.o + " returned " + std::to_string(n[i]);
    };
    if (kind == 1 || kind == 2) { Blocks<ref::Print> a; Blocks<::Print> b; run(a, Arduino(), 0); run(b, Native(), 1); }
    else { Bytes<ref::Print> a; Bytes<::Print> b; run(a, Arduino(), 0); run(b, Native(), 1); }
    report.same(what, input, out[0], out[1]);
  }
}
#define BOTH(what, input, ...) both(what, input, g, [&](auto& p, auto version) -> size_t { typedef decltype(version) L; \
                                    [[maybe_unused]] typedef typename L::S S; [[maybe_unused]] typedef typename L::F F; return __VA_ARGS__; })

template <class V> void integers(const char* type, Rng& g) {
  typedef std::numeric_limits<V> L;
  std::vector<V> v = {0, 1, 2, 9, 10, 15, 16, 35, 36, 65, 99, 100, 127, (V)128, (V)255, (V)-1, (V)-2, (V)-10, (V)-128,
                      L::min(), (V)(L::min() + 1), (V)(L::max() - 1), L::max()};
  for (int i = 0; i < 60; i++) v.push_back((V)(g.next() >> g.below(64)));
  for (V x : v) {
    std::string in = std::string(type) + " " + std::to_string(x);
    BOTH("print(whole number)", in, p.print(x));
    BOTH("println(whole number)", in, p.println(x));
    for (int base = -3; base < 300; base += base < 40 ? 1 : 24) {
      BOTH("print(whole number, base)", in + " base " + std::to_string(base), p.print(x, base));
      if (base % 6 == 4) BOTH("println(whole number, base)", in + " base " + std::to_string(base), p.println(x, base));
    }
  }
}

void decimals(Rng& g) {
  static const double kSpecial[] = {0.0, -0.0, NAN, -NAN, INFINITY, -INFINITY, 0.5, 1.5, 2.5, -0.5, -0.001, 0.005, 1.005, 1.999, 9.995, 99.995,
                                    0.05, 0.25, 0.125, 1e-310, 4294967039.0, 4294967040.0, 4294967040.5, 4294967041.0, -4294967040.0,
                                    -4294967041.0, 4294967295.0, 4294967296.0, 1e10, 1e22, 1e308, -1e308};
  for (int i = 0; i < 60000; i++) {
    double d;
    switch (g.below(5)) {
      case 0: d = kSpecial[g.below(sizeof(kSpecial) / sizeof(double))]; break;
      case 1: d = ((int)g.below(2000001) - 1000000) / 1000.0; break;
      case 2: d = ((int)g.below(20001) - 10000) / (double)(1 << g.below(12)); break;
      case 3: d = ldexp((double)(int64_t)g.next(), (int)g.below(90) - 90); break;
      default: { uint64_t bits = g.next(); memcpy(&d, &bits, 8); }
    }
    static const int kDigits[] = {2, 0, 1, 2, 3, 4, 5, 6, 7, 10, 15, 20, -1, 255, 256, 258};
    int digits = i % 4 ? g.below(7) : kDigits[g.below(16)];
    char in[60];
    snprintf(in, sizeof(in), "%.17g, %d digits", d, digits);
    BOTH("print(double)", in, p.print(d));
    BOTH("print(double, digits)", in, p.print(d, digits));
    BOTH("print(float, digits)", in, p.print((float)d, digits));
    if (i % 4 == 0) BOTH("println(double), println(float, digits)", in, p.println(d) + p.println((float)d, digits));
  }
}

void texts(Rng& g) {
  const char* const null = nullptr;
  BOTH("print(null)", "", p.print(null) + p.println(null) + p.write(null));
  BOTH("println()", "", p.println());
  for (int c = 0; c < 256; c++) {
    std::string in = "character " + std::to_string(c);
    BOTH("print(char)", in, p.print((char)c) + p.println((char)c));
    BOTH("write(byte)", in, p.write((uint8_t)c));
    BOTH("print(signed char)", in, p.print((signed char)c) + p.println((signed char)c));
  }
  BOTH("print(bool), print(short)", "", p.print(true) + p.println(false) + p.print((short)-7) + p.println((unsigned short)65535));
  for (int i = 0; i < 4000; i++) {
    std::string t;
    for (unsigned n = i < 200 ? i : g.below(i % 50 ? 80 : 3000); n > 0; n--) t += (char)g.below(256);
    if (i % 3) for (char& c : t) if (!c) c = '0';  // two out of three without zero bytes
    std::string in = show(t);
    BOTH("print(const char*)", in, p.print(t.c_str()));
    BOTH("println(const char*)", in, p.println(t.c_str()));
    BOTH("print(String)", in, p.print(S(t.data(), t.size())));
    BOTH("println(String)", in, p.println(S(t.data(), t.size())));
    BOTH("println(String + ..)", in, p.println(S(t.data(), t.size()) + ": " + 5));
    BOTH("print(F()), println(F())", in, p.print(reinterpret_cast<F>(t.c_str())) + p.println(reinterpret_cast<F>(t.c_str())));
    BOTH("write(text), write(text, n)", in, p.write(t.c_str()) + p.write(t.data(), t.size()) + p.write((const uint8_t*)t.data(), t.size()));
    BOTH("printf(%s)", in, p.printf("%s", t.c_str()));
    BOTH("printf(..%s..)", in, p.printf("[srv] %s\n", t.c_str()));
  }
}

// Every result length from 0 to 1300, around both small buffers (64 and 96) and past 1000; then the kinds of
// format this firmware's own messages use.
void formats(Rng& g) {
  std::string t;
  for (int n = 0; n <= 1300; n++) {
    std::string in = std::to_string(n) + " characters";
    BOTH("printf, by length", in, p.printf("%s", t.c_str()));
    BOTH("printf, by width", in, p.printf("%*d", n, 42));
    BOTH("printf, two parts", in, p.printf("%.*s|%s", n / 2, t.c_str(), t.c_str() + n / 2));
    t += (char)('a' + n % 26);
  }
  t = std::string(5000, 'x');
  BOTH("printf, long", "5003 characters", p.printf("<%s>\n", t.c_str()));
  BOTH("printf, empty", "", p.printf("%s", ""));
  BOTH("printf, zero byte inside", "", p.printf("a%cb%c", 0, 0));
  BOTH("printf, zero byte inside, long", "", p.printf("%100d%cb", 7, 0));
  BOTH("printf, impossible character", "", p.printf("abc %lc", (wint_t)0x7FFFFFFF));                 // vsnprintf fails: nothing at all
  BOTH("printf, impossible character, long", "", p.printf("%200d %lc", 1, (wint_t)0x7FFFFFFF));
  for (int i = 0; i < 20000; i++) {
    int a = (int)g.next() >> g.below(32);
    unsigned long u = g.next() >> g.below(64);
    double d = ((int)g.below(2000001) - 1000000) / 997.0;
    std::string s(g.below(i % 9 ? 30 : 300), (char)('A' + i % 26));
    std::string in = std::to_string(a) + " " + std::to_string(u) + " " + std::to_string(d) + " " + show(s);
    switch (i % 8) {
      case 0: BOTH("printf, mixed", in, p.printf("[status] wifi %s (%s) rssi %d ip %s\n", a & 1 ? "up" : "down", s.c_str(), a, "192.168.43.1")); break;
      case 1: BOTH("printf, mixed", in, p.printf("[perf] %.1f s window: loop avg %.1f ms max %.1f ms (%lu loops/s) | %s\n", d, d / 3, -d, u, s.c_str())); break;
      case 2: BOTH("printf, mixed", in, p.printf("%02x%02X%#x %o", (unsigned)a & 255, (unsigned)a & 15, (unsigned)a, (unsigned)a)); break;
      case 3: BOTH("printf, mixed", in, p.printf("[tasks] %-16s prio %2u  stack left %5u\n", s.c_str(), (unsigned)a % 100, (unsigned)a)); break;
      case 4: BOTH("printf, mixed", in, p.printf("%d.%d dBm %5.2f%% %.21s|%*s", a / 4, (a % 4) * 10 / 4, d, s.c_str(), (int)(u % 90), "r")); break;
      case 5: BOTH("printf, mixed", in, p.printf("%lld %llu %zu %p %c", (long long)a * a, (unsigned long long)u, s.size(), (void*)nullptr, 'c')); break;
      case 6: BOTH("printf, mixed", in, p.printf("%g %e %.0f %f", d, d, d, d)); break;
      default: BOTH("printf, mixed", in, p.printf("pc %08lx ra %08lx cause %lu\n", u, u >> 3, u >> 5) + p.printf("%s", s.c_str())); break;
    }
  }
}

void noMemory() {                                  // a text that needs a block: nothing is written, nothing breaks
  for (unsigned n : {10u, 63u, 64u, 95u, 96u, 2000u}) {
    std::string t(n, 'x');
    Bytes<ref::Print> a;
    Bytes<::Print> b;
    size_t ra, rb;
    { Memory::Short none; ra = a.printf("%s", t.c_str()); rb = b.printf("%s", t.c_str()); }
    std::string in = std::to_string(n) + " characters";
    report.expect(ra == (n < 64 ? n : 0) && a.o == (n < 64 ? t : ""), "printf without memory (Arduino's: 63 characters fit)", in);
    report.expect(rb == (n < 96 ? n : 0) && b.o == (n < 96 ? t : ""), "printf without memory (the new one: 95 characters fit)", in);
  }
}

}  // namespace

int main() {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  long blocks = Memory::live;
  Rng g(7);
  integers<unsigned char>("unsigned char", g);
  integers<int>("int", g);
  integers<unsigned>("unsigned", g);
  integers<long>("long", g);
  integers<unsigned long>("unsigned long", g);
  decimals(g);
  texts(g);
  formats(g);
  noMemory();
  report.expect(Memory::live == blocks, "all memory given back");
  return report.finish("Print");
}
