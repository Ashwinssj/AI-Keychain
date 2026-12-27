// The new String against Arduino's own WString.cpp: the same random operations run on six texts of each kind,
// and after every step all texts, lengths and returned values must be equal. Where Arduino's class itself goes
// wrong (it reads freed memory, or writes past its end) a plain std::string says what is right.
#include "common.h"
#include "ref.h"

#include "WString.h"

#include <type_traits>

using Old = ref::String;
using New = ::String;

namespace {

Report report;
constexpr int kTexts = 6;

struct Step {                                      // everything one operation may need
  unsigned a, b, c;                                // which of the six texts
  unsigned i, j;                                   // positions, lengths
  unsigned char base;
  unsigned decimals;
  char ch, ch2;
  long long n;
  double d;
  std::string t, u;
};

struct Op {
  const char* name;
  int weight;                                      // how often it is picked
  void (*old)(Old*, const Step&, std::string&);
  void (*neu)(New*, const Step&, std::string&);
  long runs = 0;
};

// Returned values are collected as text.
template <class V> void say(std::string& r, V v) {
  char b[40];
  if constexpr (std::is_floating_point_v<V>) snprintf(b, sizeof(b), "%a ", v);
  else snprintf(b, sizeof(b), "%lld ", (long long)v);
  r += b;
}
template <class S> std::string text(const S& s) { return s.c_str() ? std::string(s.c_str(), s.length()) : ""; }
int sign(int v) { return (v > 0) - (v < 0); }
double upTo15Digits(double d) { return isfinite(d) && fabs(d) >= 1e15 ? 1.5 : d; }   // more overflows Arduino's char buf[20]

// The same source text, compiled once for each of the two classes.
#define OP(weight, name, ...)                                                                                   \
  {name, weight,                                                                                                \
   []([[maybe_unused]] Old* s, [[maybe_unused]] const Step& p, [[maybe_unused]] std::string& r) {               \
     [[maybe_unused]] typedef Old S; [[maybe_unused]] typedef const ref::__FlashStringHelper* FS; __VA_ARGS__; }, \
   []([[maybe_unused]] New* s, [[maybe_unused]] const Step& p, [[maybe_unused]] std::string& r) {               \
     [[maybe_unused]] typedef New S; [[maybe_unused]] typedef const ::__FlashStringHelper* FS; __VA_ARGS__; }}
#define A s[p.a]
#define B s[p.b]
#define C s[p.c]
#define T p.t.c_str()
#define FLASH(x) reinterpret_cast<FS>(x)

Op kOps[] = {
    // ---- making and assigning
    OP(2, "String()", A = S()),
    OP(4, "String(const char*)", A = S(T)),
    OP(4, "String(const char*, n)", A = S(p.t.data(), p.t.size())),
    OP(2, "String(F())", A = S(FLASH(T))),
    OP(4, "String(const String&)", S x(B); S y = x; A = y),
    OP(4, "String(String&&)", S x(B); S y(std::move(x)); A = std::move(y)),
    OP(2, "String(char)", A = S(p.ch)),
    OP(2, "String(unsigned char, base)", A = S((unsigned char)p.n, p.base)),
    OP(3, "String(int, base)", A = S((int)p.n, p.base)),
    OP(2, "String(unsigned, base)", A = S((unsigned)p.n, p.base)),
    OP(2, "String(long, base)", A = S((long)p.n, p.base)),
    OP(2, "String(unsigned long, base)", A = S((unsigned long)p.n, p.base)),
    OP(2, "String(long long, base)", A = S((long long)p.n, p.base)),
    OP(2, "String(unsigned long long, base)", A = S((unsigned long long)p.n, p.base)),
    OP(3, "String(int)", A = S((int)p.n)),
    OP(1, "String(bool), String(short)", A = S(p.n > 0); B = S((short)p.n)),
    OP(3, "String(double, decimals)", A = S(p.d, p.decimals)),
    OP(3, "String(float, decimals)", A = S((float)p.d, p.decimals)),
    OP(6, "= const char*", say(r, &(A = T) == &A)),
    OP(8, "= String", say(r, &(A = B) == &A)),     // sometimes itself
    OP(4, "= String&&", S x(B); say(r, &(A = std::move(x)) == &A)),
    OP(3, "= String&& of another text", if (p.a != p.b) { A = std::move(B); B = ""; }),
    OP(1, "= String&& of itself", S& x = A; A = std::move(x)),
    OP(2, "= F()", A = FLASH(T)),
    OP(4, "= a piece of itself", A = A.c_str() + p.i % (A.length() + 1)),
    OP(4, "= its own substring", A = A.substring(p.i, p.j)),
    OP(2, "= cond ? String : String(\"Auto\")", A = p.n & 1 ? B : S("Auto")),
    OP(2, "= cond ? \"\" : substring", A = p.n & 1 ? "" : B.substring(p.i)),
    // ---- appending
    OP(8, "+= String", A += B),
    OP(4, "+= itself", A += A),
    OP(8, "+= const char*", A += T),
    OP(8, "+= char", A += p.ch),
    OP(3, "+= F()", A += FLASH(T)),
    OP(2, "+= unsigned char", A += (unsigned char)p.n),
    OP(3, "+= int", A += (int)p.n),
    OP(2, "+= unsigned", A += (unsigned)p.n),
    OP(2, "+= long", A += (long)p.n),
    OP(2, "+= unsigned long", A += (unsigned long)p.n),
    OP(1, "+= bool, short, signed char", A += p.n > 0; A += (short)p.n; A += (signed char)p.n),
    OP(3, "+= double", A += upTo15Digits(p.d)),
    OP(3, "+= float", A += (float)upTo15Digits(p.d)),
    // With room reserved first: without it Arduino's version reads the text it has just freed (see ownPieces()).
    OP(4, "+= a piece of itself", unsigned k = p.i % (A.length() + 1); A.reserve(2 * A.length()); A += A.c_str() + k),
    OP(3, "concat(piece of itself, n)", unsigned k = p.i % (A.length() + 1); A.reserve(2 * A.length());
       say(r, A.concat(A.c_str() + k, p.j % (A.length() - k + 1)))),
    OP(3, "concat(String)", say(r, A.concat(B))),
    OP(3, "concat(const char*)", say(r, A.concat(T))),
    OP(3, "concat(const char*, n)", say(r, A.concat(p.t.data(), p.t.size()))),
    OP(3, "concat(char)", say(r, A.concat(p.ch))),
    OP(1, "concat(null)", say(r, A.concat((const char*)nullptr)); say(r, A.concat((const char*)nullptr, 3)); A += (const char*)nullptr),
    // ---- a + b
    OP(5, "String + String", A = B + C),
    OP(5, "String + const char*", A = B + T),
    OP(5, "const char* + String", A = T + B),
    OP(4, "String + char", A = B + p.ch),
    OP(2, "String + F()", A = B + FLASH(T)),
    OP(2, "String + unsigned char", A = B + (unsigned char)p.n),
    OP(2, "String + int", A = B + (int)p.n),
    OP(2, "String + unsigned", A = B + (unsigned)p.n),
    OP(2, "String + long", A = B + (long)p.n),
    OP(2, "String + unsigned long", A = B + (unsigned long)p.n),
    OP(2, "String + double", A = B + upTo15Digits(p.d)),
    OP(2, "String + float", A = B + (float)upTo15Digits(p.d)),
    OP(5, "a = a + b", A = A + T),
    OP(5, "a = b + a", A = B + A),
    OP(6, "a chain of +", A = "{\"x\":\"" + B + p.ch + C + "\",\"n\":" + S((int)p.n) + "," + T + "}"),
    OP(4, "(a + b) + (c + d)", A = (B + T) + (C + p.ch)),
    OP(3, "+= String(..) + ..", A += S(": ") + T),
    // ---- asking
    OP(6, "compare with String", say(r, A == B); say(r, A != B); say(r, A < B); say(r, A > B); say(r, A.equals(B));
       say(r, sign(A.compareTo(B)))),
    OP(6, "compare with const char*", say(r, A == T); say(r, A != T); say(r, A < T); say(r, A > T); say(r, A.equals(T));
       say(r, sign(A.compareTo(T)))),
    OP(2, "compare with null", say(r, A == (const char*)nullptr); say(r, A != (const char*)nullptr)),
    OP(4, "equalsIgnoreCase", S x(A); x.toUpperCase(); say(r, A.equalsIgnoreCase(x)); say(r, A.equalsIgnoreCase(B));
       say(r, A.equalsIgnoreCase(T))),
    OP(8, "startsWith", say(r, A.startsWith(B)); say(r, A.startsWith(T)); say(r, A.startsWith(S(T)))),
    OP(1, "startsWith(null)", say(r, A.startsWith((const char*)nullptr))),
    OP(6, "endsWith", say(r, A.endsWith(B)); say(r, A.endsWith(T)); say(r, A.endsWith(S(T)))),
    OP(8, "indexOf(char)", say(r, A.indexOf(p.ch)); say(r, A.indexOf(p.ch, p.i))),
    OP(8, "indexOf(text)", say(r, A.indexOf(B)); say(r, A.indexOf(B, p.i)); say(r, A.indexOf(T)); say(r, A.indexOf(T, p.i))),
    OP(5, "lastIndexOf(char)", say(r, A.lastIndexOf(p.ch))),
    OP(6, "charAt, [], const []", const S& k = A; say(r, k[p.i]); say(r, A[p.i]); say(r, A.charAt(p.i))),
    OP(4, "toInt", say(r, A.toInt())),
    OP(3, "toFloat, toDouble", say(r, A.toFloat()); say(r, A.toDouble())),
    OP(2, "begin, end, isEmpty", const S& k = A; r += std::string(k.begin(), k.end()); say(r, k.isEmpty())),
    // ---- changing
    OP(8, "substring(from)", A = B.substring(p.i)),
    OP(10, "substring(from, to)", A = B.substring(p.i, p.j)),
    OP(5, "[] = char", A[p.i] = p.ch; say(r, A[p.i])),
    OP(3, "setCharAt", A.setCharAt(p.i, p.ch)),
    OP(5, "replace(char, char)", A.replace(p.ch, p.ch2)),
    OP(9, "replace(text, text)", A.replace(T, p.u.c_str())),
    OP(5, "replace(String, String)", S x(T); S y(p.u.c_str()); A.replace(x, y)),
    OP(3, "remove(i)", A.remove(p.i)),
    OP(6, "remove(i, n)", A.remove(p.i, p.j)),
    OP(3, "toLowerCase", A.toLowerCase()),
    OP(3, "toUpperCase", A.toUpperCase()),
    OP(8, "trim", A.trim()),
    OP(4, "reserve", say(r, A.reserve(p.j % 700))),
    OP(3, "clear", A.clear()),
};
constexpr int kOpCount = sizeof(kOps) / sizeof(kOps[0]);
#undef A
#undef B
#undef C
#undef T

// ---------------------------------------------------------------- random input
std::string letters(Rng& g, bool zeros) {
  static const char* const kAlphabets[] = {"ab", "aab", " \t\r\n\v\fx", "0123456789+-. e", "abcXYZ :|~\"\\{},"};
  static const unsigned kLengths[] = {1, 3, 8, 13, 14, 15, 16, 17, 31, 32, 33, 60, 300};
  unsigned n = kLengths[g.below(g.chance(3) ? 13 : 12)];
  if (g.chance(50)) n = g.below(n + 1);
  std::string t;
  int kind = g.below(zeros ? 7 : 6);
  while (t.size() < n) {
    if (kind < 5) t += kAlphabets[kind][g.below(strlen(kAlphabets[kind]))];
    else if (kind == 5) t += (char)(1 + g.below(255));
    else t += "ab\0\0c "[g.below(6)];
  }
  return t;
}

std::string piece(Rng& g, const std::string& t) {
  unsigned at = g.below(t.size() + 1);
  return t.substr(at, g.below(std::min<size_t>(t.size() - at, 40) + 1));
}

unsigned position(Rng& g, unsigned length) {
  switch (g.below(9)) {
    case 0: return (unsigned)g.next();
    case 1: return (unsigned)-1 - g.below(3);      // what substring(0, -1) and indexOf's -1 become
    case 2: return length + g.below(3);
    case 3: return length ? length - 1 : 0;
    default: return g.below(length + 1);
  }
}

double number(Rng& g) {
  static const double kSpecial[] = {0.0, -0.0, NAN, -NAN, INFINITY, -INFINITY, 0.5, 1.5, 2.5, -0.5, -0.001, 0.005, 1.005,
                                    0.125, 0.375, 9.995, 99.995, 999.5, 0.05, 4.2, 1e-310, 4294967040.0, 4294967295.0,
                                    1e15, 123456789012345678.0, 1e22, 3.4028234e38, 1e100, 1.7976931348623157e308};
  switch (g.below(7)) {
    case 0: return kSpecial[g.below(sizeof(kSpecial) / sizeof(double))];
    case 1: return (int)g.below(2000001) / 1000.0 - 1000;                 // 3 decimals: often half-way between two
    case 2: return (int)(g.below(20001) - 10000) / (double)(1 << g.below(12));    // exact halves, quarters, ...
    case 3: return ((int)g.below(20001) - 10000) * 0.5 * pow(10, -(int)g.below(7));
    case 4: return ldexp((double)(int64_t)g.next(), (int)g.below(120) - 100);
    case 5: { uint64_t bits = g.next(); double d; memcpy(&d, &bits, 8); return d; }     // anything at all
    default: return ((int)g.below(2000000) - 1000000) * 1e-4;
  }
}

Step randomStep(Rng& g, const std::string* now, bool zeros) {
  Step p;
  p.a = g.below(kTexts);
  p.b = g.below(kTexts);
  p.c = g.below(kTexts);
  const std::string &a = now[p.a], &b = now[p.b];
  unsigned length = g.chance(50) ? a.size() : b.size();
  p.i = position(g, length);
  p.j = position(g, length);
  p.t = g.chance(45) ? piece(g, g.chance(60) ? a : b) : letters(g, zeros);      // often something that is in there
  p.u = g.chance(30) ? piece(g, g.chance(50) ? a : p.t) : letters(g, false);
  if (g.chance(40)) p.u.resize(std::min<size_t>(p.u.size(), 3));
  if (g.chance(20)) p.u.resize(p.t.size(), 'z');                                 // replace by the same length
  p.ch = a.size() && g.chance(60) ? a[g.below(a.size())] : zeros && g.chance(20) ? 0 : (char)(1 + g.below(255));
  p.ch2 = (char)(zeros && g.chance(20) ? 0 : 1 + g.below(255));
  static const int kBases[] = {10, 10, 16, 2, 8, 36};
  p.base = g.chance(70) ? kBases[g.below(6)] : g.chance(80) ? g.below(40) : g.below(256);
  p.decimals = g.chance(90) ? g.below(7) : g.below(40);
  p.n = g.chance(30) ? (long long)g.below(300) - 100 : (long long)(g.next() >> g.below(64)) * (g.chance(50) ? 1 : -1);
  p.d = number(g);
  return p;
}

// ---------------------------------------------------------------- where Arduino's replace() is wrong
// A longer text is put in from the end, and what was put in is searched again: "aab" with "ab" -> "bab" gives
// "babab" instead of "abab", and it can write past the room it made. A shorter one: when the text has a zero byte,
// what comes after that is not moved along. All of them search no further than the first zero byte.
std::string forwards(const std::string& all, const std::string& find, const std::string& with) {      // what is right
  std::string s = all.c_str(), o;
  size_t at = 0;
  for (size_t hit; !find.empty() && (hit = s.find(find, at)) != std::string::npos; at = hit + find.size()) o += s.substr(at, hit - at) + with;
  return o + all.substr(at);
}
std::string backwards(const std::string& all, const std::string& find, const std::string& with, bool& fits) {
  std::string s = all.c_str(), rest = all.substr(s.size());
  size_t room = forwards(all, find, with).size() - rest.size();
  fits = true;
  for (size_t at = s.size(); at-- > 0 && !find.empty() && (at = s.rfind(find, at)) != std::string::npos;) {
    s.replace(at, find.size(), with);
    fits = fits && s.size() <= room;
    if (s.size() > 100000) break;
  }
  return s + rest;
}

long gLooksAgain = 0, gPastItsEnd = 0, gLeavesTheRest = 0;
bool replaceGoesWrong(const char* name, const std::string* now, const Step& p) {
  if (strncmp(name, "replace(text", 12) && strncmp(name, "replace(String", 14)) return false;
  const std::string &s = now[p.a], find = p.t.c_str(), with = p.u.c_str(), right = forwards(s, find, with);
  if (right == s || with.size() == find.size()) return false;
  if (with.size() < find.size()) {
    bool zero = s.find('\0') != std::string::npos;
    gLeavesTheRest += zero;
    return zero;
  }
  bool fits;
  bool wrong = backwards(s, find, with, fits) != right || !fits;
  if (wrong) ++(fits ? gLooksAgain : gPastItsEnd);
  return wrong;
}

// ---------------------------------------------------------------- the tests
template <class S> bool is(const S& s, const std::string& want) {
  const char* t = s.c_str();
  return t && s.length() == want.size() && !memcmp(t, want.data(), want.size()) && t[want.size()] == 0 && s.isEmpty() == want.empty();
}
template <class S> void check(const char* name, const std::string& want, const S& s, const std::string& input) {
  report.checks++;
  if (!is(s, want)) report.differ(name, input, show(want), s.c_str() ? show(text(s)) : "null");
}

std::string describe(const Step& p, const std::string* now) {
  char b[300];
  snprintf(b, sizeof(b), "i=%d j=%d ch=%d->%d n=%lld base=%d d=%.17g decimals=%u", (int)p.i, (int)p.j, p.ch, p.ch2, p.n, p.base, p.d, p.decimals);
  return "a=" + show(now[p.a]) + (p.b == p.a ? " b=a" : " b=" + show(now[p.b])) + " c=" + show(now[p.c]) + " t=" + show(p.t) + " u=" + show(p.u) + " " + b;
}

// Random steps on both. With zeros, texts may contain zero bytes, which none of the firmware's texts do.
void fuzz(uint64_t seed, long steps, bool zeros, int memoryFails) {
  Rng g(seed);
  Old o[kTexts];
  New n[kTexts];
  std::string now[kTexts], before[kTexts];
  static std::vector<int> wheel;
  if (wheel.empty()) for (int k = 0; k < kOpCount; k++) wheel.insert(wheel.end(), kOps[k].weight, k);

  for (long i = 0; i < steps; i++) {
    Op& op = kOps[wheel[g.below(wheel.size())]];
    Step p = randomStep(g, now, zeros);
    if (replaceGoesWrong(op.name, now, p)) {       // Arduino's class can't be asked: compare with what is right
      New x(now[p.a].data(), now[p.a].size());
      x.replace(p.t.c_str(), p.u.c_str());
      check("replace(text, text)", forwards(now[p.a], p.t.c_str(), p.u.c_str()), x, describe(p, now));
      continue;
    }
    std::string ro, rn;
    op.runs++;
    op.old(o, p, ro);
    bool failed;
    {
      Memory::Short memory(memoryFails);
      op.neu(n, p, rn);
      failed = memory.happened();
    }
    for (int k = 0; k < kTexts; k++) { before[k].swap(now[k]); now[k].assign(o[k].c_str(), o[k].length()); }
    if (!failed) {
      if (ro != rn) report.differ(std::string("returned by ") + op.name, describe(p, before), ro, rn);
      for (int k = 0; k < kTexts; k++, report.checks++)
        if (!is(n[k], now[k])) report.differ(op.name, describe(p, before), show(now[k]), n[k].c_str() ? show(text(n[k])) : "null");
    } else {
      // Out of memory: a text is as before, as it should be, or shorter (parts of a sum are missing). Never anything
      // else. replace() has no parts; but if there is no memory for the new text it removes what it finds, like Arduino's.
      bool replace = !strncmp(op.name, "replace", 7);
      for (int k = 0; k < kTexts; k++) {
        report.checks++;
        std::string t = text(n[k]);
        size_t at = 0;
        for (char c : now[k]) at += at < t.size() && t[at] == c;
        bool good = n[k].c_str() && strlen(n[k].c_str()) == t.size() &&
                    (t == before[k] || t == now[k] || (replace ? t == forwards(before[k], p.t.c_str(), "") : at == t.size()));
        if (!good) report.differ(std::string("out of memory: ") + op.name, describe(p, before), show(now[k]), show(t));
      }
    }
    for (int k = 0; k < kTexts; k++) {             // equal again; and not longer and longer
      if (now[k].size() > 1500) { now[k].resize(g.below(40)); o[k] = Old(now[k].data(), now[k].size()); n[k] = ""; }
      if (text(n[k]) != now[k]) n[k] = New(now[k].data(), now[k].size());
    }
  }
}

// Every pair of lengths around the 15 characters that fit inside the object.
void lengths() {
  for (unsigned x = 0; x <= 40; x++) {
    for (unsigned y = 0; y <= 40; y++) {
      std::string a(x, 'a'), b(y, 'b');
      for (unsigned k = 0; k < x; k++) a[k] = 'A' + k % 26;
      for (unsigned k = 0; k < y; k++) b[k] = 'a' + k % 26;
      std::string in = std::to_string(x) + " and " + std::to_string(y) + " characters";
      New s(a.c_str()), t(b.c_str());
      check("lengths: a + b", a + b, s + t, in);
      New u(s); u += t; check("lengths: a += b", a + b, u, in);
      u = s; check("lengths: shorter again", a, u, in);
      u = t; check("lengths: a = b", b, u, in);
      u = std::move(s); check("lengths: moved", a, u, in); check("lengths: moved from", "", s, in);
      s += t; check("lengths: moved from, used again", b, s, in);
      s = u; s += s; check("lengths: a += a", a + a, s, in);
      s = u; s.remove(y); check("lengths: remove", a.substr(0, y), s, in);
      check("lengths: substring", x > y ? a.substr(y) : std::string(), u.substring(y), in);
      report.expect(s.reserve(y) && s.reserve(x + y) && text(s) == a.substr(0, y), "lengths: reserve", in);
    }
  }
}

// Both take texts of up to 65519 characters.
void longest() {
  for (unsigned n : {65500u, 65518u, 65519u, 65520u, 65521u, 70000u, 0x7FFFFFF0u, 0x80000000u, 0xFFFFFFE0u, 0xFFFFFFEFu, 0xFFFFFFF0u, 0xFFFFFFFFu}) {
    std::string in = std::to_string(n) + " characters";
    bool fits = n < 65520;
    Old a("abc");
    New b("abc");
    report.expect(b.reserve(n) == fits && text(b) == "abc", "longest: reserve", in);
    if (n < 0xFFFFFFF0u) report.expect(a.reserve(n) == fits, "longest: reserve (Arduino)", in);       // above that it writes to a block of 0 bytes
    if (n > 100000) continue;
    std::string t(n, 'x');
    report.same("longest: String(const char*)", in, text(Old(t.c_str())), text(New(t.c_str())));
    std::string sum = "ab" + t.substr(2);          // too long is like no memory: see that table in string_edges.cpp
    report.same("longest: String + String", in, fits ? sum : "ab", text(New("ab") + New(t.c_str() + 2)));
    report.same("longest: String + String (Arduino)", in, fits ? sum : "", text(Old("ab") + Old(t.c_str() + 2)));
    a = "a";
    b = "a";
    std::string added = std::to_string(a.concat(t.c_str() + 1)) + std::to_string(a.concat('b')), now = std::to_string(b.concat(t.c_str() + 1)) + std::to_string(b.concat('b'));
    report.same("longest: concat", in, added + text(a), now + text(b));
  }
}

// s += s.c_str() + k and s.concat(s.c_str() + k, n) without room reserved: the text moves while it is read.
void ownPieces() {
  for (unsigned n = 0; n <= 70; n++) {
    for (unsigned k = 0; k <= n; k++) {
      std::string t;
      while (t.size() < n) t += (char)('a' + t.size() % 26);
      New s(t.c_str());
      s += s.c_str() + k;
      check("+= a piece of itself, no room reserved", t + t.substr(k), s, std::to_string(n) + " from " + std::to_string(k));
      New u(t.c_str());
      u.concat(u.c_str() + k, (n - k) / 2);
      check("concat(piece of itself), no room reserved", t + t.substr(k, (n - k) / 2), u, std::to_string(n) + " from " + std::to_string(k));
      s = s.c_str() + k;
      check("= a piece of itself", (t + t.substr(k)).substr(k), s, std::to_string(n) + " from " + std::to_string(k));
    }
  }
}

std::string smallest(long long v, int base) {
  std::string digits;
  for (unsigned long long u = 0 - (unsigned long long)v; u && base >= 2 && base <= 16; u /= base) digits.insert(0, 1, "0123456789abcdef"[u % base]);
  return digits.empty() ? "" : "-" + digits;
}
template <class V> void integers(const char* type, Rng& g) {
  typedef std::numeric_limits<V> L;
  std::vector<V> v = {0, 1, 2, 7, 8, 9, 10, 11, 15, 16, 17, 35, 36, 37, 99, 100, 101, 127, (V)128, (V)255, (V)-1, (V)-2,
                      (V)-9, (V)-10, (V)-16, (V)-100, (V)-128, L::min(), (V)(L::min() + 1), (V)(L::max() - 1), L::max(), (V)(L::max() / 2)};
  for (int i = 0; i < 400; i++) v.push_back((V)(g.next() >> g.below(64)));
  for (V x : v) {
    std::string in = std::string(type) + " " + std::to_string(x), name = std::string("String(") + type;
    bool wrong = sizeof(V) == sizeof(long) && x < 0 && x == L::min();      // ltoa() can't negate it: "-48833*803."
    for (int base = 0; base < 256; base += base < 40 ? 1 : 43) {
      std::string want = wrong ? smallest(x, base) : text(Old(x, (unsigned char)base));
      report.same(name + ", base)", in + " base " + std::to_string(base), want, text(New(x, (unsigned char)base)));
    }
    report.same(name + ")", in, wrong ? smallest(x, 10) : text(Old(x)), text(New(x)));
  }
}

void decimals(Rng& g) {
  for (int i = 0; i < 200000; i++) {
    double d = number(g);
    unsigned n = i % 8 ? i % 7 : g.below(i % 64 ? 40 : 400);
    char in[60];
    snprintf(in, sizeof(in), "%.17g, %u decimals", d, n);
    report.same("String(double, decimals)", in, text(Old(d, n)), text(New(d, n)));
    report.same("String(float, decimals)", in, text(Old((float)d, n)), text(New((float)d, n)));
  }
  for (double unit = 1; isfinite(unit * 10); unit *= 10) {      // just below, at and above every power of ten
    for (double d : {nextafter(unit * 10, 0.0), unit * 10, nextafter(unit * 10, INFINITY)}) {
      std::string in = std::to_string(d);
      for (unsigned n = 0; n < 3; n++) report.same("String(double, decimals)", in, text(Old(d, n)), text(New(d, n)));
    }
  }
  for (double d : {1e15, -1e15, 123456789012345678.0, 1e22, 1e300, -1.7976931348623157e308}) {   // where Arduino's += overflows its buffer
    New s("x"), t("x");
    s += d;
    check("+= a huge double", "x" + text(Old(d)), s, std::to_string(d));
    check("+ a huge double", "x" + text(Old(d)), t + d, std::to_string(d));
  }
}

}  // namespace

int runMore(Report& report);                       // string_edges.cpp

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  long steps = argc > 1 ? atol(argv[1]) : 1000000;
  long seed = argc > 2 ? atol(argv[2]) * 10 : 0;
  long blocks = Memory::live;
  Rng g(seed + 1);
  integers<unsigned char>("unsigned char", g);
  integers<int>("int", g);
  integers<unsigned>("unsigned", g);
  integers<long>("long", g);
  integers<unsigned long>("unsigned long", g);
  integers<long long>("long long", g);
  integers<unsigned long long>("unsigned long long", g);
  decimals(g);
  lengths();
  longest();
  ownPieces();
  fuzz(seed + 2, steps, false, 0);
  fuzz(seed + 3, steps / 4, true, 0);
  fuzz(seed + 4, steps / 4, false, 40);
  runMore(report);
  report.expect(Memory::live == blocks, "all memory given back", std::to_string(Memory::live - blocks) + " blocks left");
  long least = steps;
  const char* rare = "";
  for (Op& op : kOps) if (op.runs < least) { least = op.runs; rare = op.name; }
  printf("%ld random steps over %d operations (least often: %s, %ld times), %ld memory requests refused\n",
         steps + 2 * (steps / 4), kOpCount, rare, least, Memory::failed);
  printf("replace(), where Arduino's is wrong: %ld times it searches what it put in, %ld times it writes past its end, %ld times a zero byte\n",
         gLooksAgain, gPastItsEnd, gLeavesTheRest);
  return report.finish("String");
}
