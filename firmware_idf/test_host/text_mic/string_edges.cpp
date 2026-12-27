// What random steps can't show: every kind of operand in every expression, no memory left, texts made from null.
#include "common.h"
#include "ref.h"

#include "Print.h"

#include <type_traits>

namespace {

template <class S> std::string text(const S& s) { return s.c_str() ? std::string(s.c_str(), s.length()) : "(null)"; }

// ---------------------------------------------------------------- operand types
// The compiler picks an overload by itself, so a missing one can silently mean something else (concat(5) once
// meant "the character 5"). Every expression with every type: both give the same, or the new one doesn't compile.
template <class P> struct Paper : P {              // a Print that keeps what was written
  std::string o;
  using P::write;
  size_t write(uint8_t c) override { o += (char)c; return 1; }
};
struct AString {};                                 // stand-ins for the two types that differ between the versions
struct AFlash {};
enum AnEnum { kThree = 3 };

struct Arduino {
  typedef ref::String S;
  typedef Paper<ref::Print> P;
  typedef const ref::__FlashStringHelper* F;
};
struct Native {
  typedef ::String S;
  typedef Paper<::Print> P;
  typedef const ::__FlashStringHelper* F;
};
template <class L, class V> struct Operand { typedef V type; static V of(V v) { return v; } };
template <class L> struct Operand<L, AString> { typedef typename L::S type; static type of(AString) { return type("bcd"); } };
template <class L> struct Operand<L, AFlash> { typedef typename L::F type; static type of(AFlash) { return reinterpret_cast<type>("bcd"); } };

struct Outcome {                                   // what an expression gave, and what it left behind
  std::string o;
  __attribute__((noinline)) void add(double v) { o += std::to_string(v) + " "; }
  __attribute__((noinline)) void add(const char* t, size_t n) { o += t ? std::string(t, n) + " | " : "(null) | "; }
  template <class R> __attribute__((noinline)) void take(const R& r) {
    if constexpr (std::is_arithmetic_v<R>) add((double)r);
    else add(r.c_str(), r.length());
  }
};
#define EXPRESSION(name, ...)                                                                                  \
  struct name {                                                                                                \
    static constexpr const char* source = #__VA_ARGS__;                                                        \
    template <class S, class P, class V>                                                                       \
    static auto run(Outcome& r, [[maybe_unused]] S& s, [[maybe_unused]] P& p, const V& v) -> decltype(void(__VA_ARGS__)) { r.take(__VA_ARGS__); } \
  };
EXPRESSION(Make, S(v))
EXPRESSION(Make2, S(v, 2))
EXPRESSION(Make16, S(v, 3))
EXPRESSION(Assign, s = v)
EXPRESSION(Append, s += v)
EXPRESSION(Concat, s.concat(v))
EXPRESSION(Concat2, s.concat(v, 2))
EXPRESSION(Plus, s + v)
EXPRESSION(PlusBefore, v + s)
EXPRESSION(PlusChain, "x" + s + v + v)
EXPRESSION(Equal, s == v)
EXPRESSION(NotEqual, s != v)
EXPRESSION(Less, s < v)
EXPRESSION(More, s > v)
EXPRESSION(Equals, s.equals(v))
EXPRESSION(IgnoreCase, s.equalsIgnoreCase(v))
EXPRESSION(Compare, s.compareTo(v) > 0)
EXPRESSION(Starts, s.startsWith(v))
EXPRESSION(Ends, s.endsWith(v))
EXPRESSION(Index, s.indexOf(v))
EXPRESSION(Index1, s.indexOf(v, 1))
EXPRESSION(LastIndex, s.lastIndexOf(v))
EXPRESSION(Replace, (s.replace(v, v), 0))
EXPRESSION(Remove, (s.remove(v), 0))
EXPRESSION(Substring, s.substring(v))
EXPRESSION(At, s[v])
EXPRESSION(CharAt, s.charAt(v))
EXPRESSION(SetCharAt, (s.setCharAt(1, v), 0))
EXPRESSION(Reserve, s.reserve(v))
EXPRESSION(PrintIt, p.print(v))
EXPRESSION(PrintBase, p.print(v, 16))
EXPRESSION(Print3, p.print(v, 3))
EXPRESSION(PrintBase0, p.print(v, 0))
EXPRESSION(PrintLine, (p.print(v), p.println(v)))          // println accepts what print accepts
EXPRESSION(PrintLine16, (p.print(v, 16), p.println(v, 16)))
EXPRESSION(Write, p.write(v))
EXPRESSION(Write2, p.write(v, 2))

template <class E, class L, class V, class = void> struct Compiles : std::false_type {};
template <class E, class L, class V>
struct Compiles<E, L, V, std::void_t<decltype(E::run(std::declval<Outcome&>(), std::declval<typename L::S&>(), std::declval<typename L::P&>(), std::declval<const typename Operand<L, V>::type&>()))>>
    : std::true_type {};

struct Counts { int both = 0, only = 0, extra = 0; std::string list; } gTypes;

// Not inline, and only one copy per type: this file compiles about a thousand expressions.
template <class L, class O>
__attribute__((noinline)) std::string outcome(void (*run)(Outcome&, typename L::S&, typename L::P&, const O&), const O& operand) {
  typename L::S s("abcbcdb");
  typename L::P p;
  Outcome r;
  run(r, s, p, operand);
  r.take(s);
  r.add(p.o.data(), p.o.size());
  return r.o;
}
template <class E, class L, class V> std::string outcomeOf(V v) {
  typedef typename Operand<L, V>::type O;
  return outcome<L, O>(&E::template run<typename L::S, typename L::P, O>, Operand<L, V>::of(v));
}
__attribute__((noinline)) void compareOutcomes(Report& report, const char* type, const char* source, const std::string& arduino, const std::string& now) {
  gTypes.both++;
  report.same(std::string("operand ") + type + ": " + source, "s = \"abcbcdb\"", arduino, now);
}
__attribute__((noinline)) void refused(const char* type, const char* source) {
  gTypes.only++;
  gTypes.list += std::string("\n    ") + type + ": " + source;
}
template <class E, class V> void tryOne(Report& report, const char* type, V v) {
  constexpr bool old = Compiles<E, Arduino, V>::value, neu = Compiles<E, Native, V>::value;
  if constexpr (old && neu) compareOutcomes(report, type, E::source, outcomeOf<E, Arduino>(v), outcomeOf<E, Native>(v));
  else if constexpr (old) refused(type, E::source);
  else if constexpr (neu) gTypes.extra++;
}
template <class... E> struct All {
  template <class V> static void with(Report& report, const char* type, V v) { (tryOne<E>(report, type, v), ...); }
};

void operandTypes(Report& report) {
  typedef All<Make, Make2, Make16, Assign, Append, Concat, Concat2, Plus, PlusBefore, PlusChain, Equal, NotEqual, Less, More, Equals, IgnoreCase,
              Compare, Starts, Ends, Index, Index1, LastIndex, Replace, Remove, Substring, At, CharAt, SetCharAt, Reserve, PrintIt, PrintBase,
              Print3, PrintBase0, PrintLine, PrintLine16, Write, Write2> Each;
  Each::with(report, "char", 'b');
  Each::with(report, "signed char", (signed char)3);
  Each::with(report, "unsigned char", (unsigned char)3);
  Each::with(report, "bool", true);
  Each::with(report, "short", (short)3);
  Each::with(report, "unsigned short", (unsigned short)98);
  Each::with(report, "int", 98);
  Each::with(report, "int < 0", -98);
  Each::with(report, "unsigned", 98u);
  Each::with(report, "long", 98l);
  Each::with(report, "long < 0", -98l);
  Each::with(report, "unsigned long", 98ul);
  Each::with(report, "long long", 98ll);
  Each::with(report, "long long < 0", -98ll);
  Each::with(report, "unsigned long long", 98ull);
  Each::with(report, "float", 1.5f);
  Each::with(report, "double", 2.625);
  Each::with(report, "enum", kThree);
  Each::with(report, "const char*", (const char*)"bcd");
  Each::with(report, "char*", const_cast<char*>("bcd"));
  Each::with(report, "String", AString());
  Each::with(report, "F()", AFlash());
}

// ---------------------------------------------------------------- no memory, null
// One line per case: what is left in the new version and in Arduino's. "(null)" = Arduino's "invalid" String,
// whose c_str() is a null pointer. The new one never has that state: it is an empty text instead.
struct Row { const char* what; std::string now, arduino; };

const char* const kLong = "0123456789012345678901234567890123456789";
const char* const kOther = "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz";

template <class S> void noMemory(std::vector<std::string>& r, bool canSearch) {
  const S heap(kLong), other(kOther), shorter("12345");
  auto after = [&](auto change) { S s(heap); { Memory::Short none; change(s); } r.push_back(text(s)); };
  after([&](S& s) { s = kOther; });
  after([&](S& s) { s = other; });
  after([&](S& s) { S x(s); s = std::move(x); });
  after([&](S& s) { s = s.substring(1, 30); });
  after([&](S& s) { s += other; });
  after([&](S& s) { s += "abc"; });                // fits in the block it has
  after([&](S& s) { s += s; });
  after([&](S& s) { s = S("<") + other + ">"; });
  after([&](S& s) { s = shorter + kOther; });
  after([&](S& s) { s = heap + "x"; });
  after([&](S& s) { s = S(3.14159); });
  after([&](S& s) { s = S(1234567890123456.0); });
  after([&](S& s) { s = S(-123456); });
  after([&](S& s) { s = S(-1234567890123456789LL); });     // 20 characters: Arduino's holds up to 18 inside on this 64-bit computer
  after([&](S& s) { s.replace("1", "one"); });
  after([&](S& s) { s.replace("1", "X"); });
  after([&](S& s) { s.replace("12", ""); });
  after([&](S& s) { s = "a1b1"; s.replace("1", kOther); });
  after([&](S& s) { s.replace('1', 'X'); s.remove(20); s.trim(); s.toUpperCase(); });
  after([&](S& s) { s = s.reserve(500) ? "yes" : "no"; });
  after([&](S& s) { s = s.startsWith("0123456789012345678") ? "yes" : "no"; });
  after([&](S& s) { s = s.endsWith("0123456789012345678") ? "yes" : "no"; });
  after([&](S& s) { s = s.endsWith("1234567890123456789") ? "yes" : "no"; });
  if (!canSearch) { r.push_back("crash"); return; }
  after([&](S& s) { s = s.indexOf("9012345678901234567") == 9 && s.indexOf(kOther) == -1 ? "right" : "wrong"; });
}

template <class S> void fromNull(std::vector<std::string>& r, bool canSearch) {
  const char* const null = nullptr;
  S a(null), b("x"), c("text"), moved("text"), taker;
  b = null;
  taker = std::move(moved);
  r.push_back(text(a));
  r.push_back(text(b));
  r.push_back(text(moved));                        // NOLINT: on purpose
  r.push_back(std::to_string(a.length()) + std::to_string(a == "") + std::to_string(a == b) + std::to_string(a == null) + std::to_string(a.toInt()));
  r.push_back(text(c + a));
  r.push_back(text(a + c));
  r.push_back(text(c + null));
  { S s(c); s += a; s += null; r.push_back(text(s)); }
  { S s(a); s += c; r.push_back(text(s)); }
  { S s(a); s.trim(); s.toUpperCase(); s.remove(0, 1); s.replace("a", "b"); r.push_back(text(s.substring(0))); }
  r.push_back(std::to_string(c.startsWith(a)) + std::to_string(c.endsWith(a)) + std::to_string(a.startsWith("")));
  r.push_back(std::to_string(c.startsWith(null)) + std::to_string(c.endsWith(null)));
  if (canSearch) r.push_back(std::to_string(c.indexOf(null)) + " " + std::to_string(c.indexOf(null, 9)));
  else r.push_back("crash");
}

void table(Report& report, const char* title, const std::vector<Row>& want, const std::vector<std::string>& now, const std::vector<std::string>& arduino) {
  int differ = 0;
  report.expect(want.size() == now.size() && now.size() == arduino.size(), title, "number of cases");
  for (size_t i = 0; i < want.size() && i < now.size(); i++) {
    report.same(std::string(title) + ": " + want[i].what + " (new)", "", want[i].now, now[i]);
    report.same(std::string(title) + ": " + want[i].what + " (Arduino)", "", want[i].arduino, arduino[i]);
    if (now[i] == arduino[i]) continue;
    if (!differ++) printf("%s, where the two differ:\n", title);
    printf("  %-44s new %-20s arduino %s\n", want[i].what, now[i].substr(0, 18).c_str(), arduino[i].substr(0, 18).c_str());
  }
}

}  // namespace

int runMore(Report& report) {
  operandTypes(report);
  printf("operand types: %d expressions the same, %d only in Arduino's (the compiler refuses them here), %d only in the new one\n",
         gTypes.both, gTypes.only, gTypes.extra);
  if (getenv("LIST")) printf("  refused:%s\n", gTypes.list.c_str());

  const std::string all = kLong, same = "0X234567890X234567890X234567890X23456789";
  std::string gone = all;
  for (size_t at; (at = gone.find("12")) != std::string::npos;) gone.erase(at, 2);
  std::vector<std::string> now, arduino;
  noMemory<::String>(now, true);
  noMemory<ref::String>(arduino, false);
  table(report, "no memory left", {
      {"text = longer const char*", "", "(null)"},
      {"text = longer String", "", "(null)"},
      {"copy of a text", "", ""},
      {"substring", "", ""},
      {"text += String", all, all},
      {"text += what still fits", all + "abc", all + "abc"},
      {"text += itself", all, all},
      {"\"<\" + text + \">\"", "<>", ">"},
      {"short + long", "12345", "(null)"},
      {"long + \"x\"", "x", "x"},
      {"String(3.14159)", "3.14", "nan"},
      {"String(1234567890123456.0)", "", "nan"},
      {"String(-123456)", "-123456", "-123456"},
      {"String(-1234567890123456789LL)", "", ""},
      {"replace by longer", all, all},
      {"replace by the same length", all, same},      // the new one builds the result beside the old text
      {"replace by shorter", all, gone},
      {"replace by a text that gets no memory", "ab", "ab"},
      {"replace(char), remove, trim, toUpperCase", same.substr(0, 20), same.substr(0, 20)},
      {"reserve", "no", "no"},
      {"startsWith(const char*), it does", "yes", "no"},
      {"endsWith(const char*), it does not", "no", "no"},
      {"endsWith(const char*), it does", "yes", "no"},
      {"indexOf(const char*)", "right", "crash"},
  }, now, arduino);

  now.clear();
  arduino.clear();
  fromNull<::String>(now, true);
  fromNull<ref::String>(arduino, false);
  table(report, "texts from null", {
      {"String(null)", "", "(null)"},
      {"text = null", "", "(null)"},
      {"a text that was moved away", "", "(null)"},
      {"length, == \"\", == null, toInt", "01110", "01110"},
      {"text + it", "text", "(null)"},
      {"it + text", "text", "text"},
      {"text + null", "text", "(null)"},
      {"text += it, += null", "text", "text"},
      {"it += text", "text", "text"},
      {"trim, remove, replace, substring of it", "", ""},
      {"startsWith(it), endsWith(it), it.startsWith(\"\")", "111", "000"},
      {"startsWith(null), endsWith(null)", "00", "00"},
      {"indexOf(null)", "-1 -1", "crash"},
  }, now, arduino);
  return 0;
}
