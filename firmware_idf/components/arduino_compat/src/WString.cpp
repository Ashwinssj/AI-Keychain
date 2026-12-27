#include "WString.h"

#include <math.h>

bool String::reserve(unsigned int n) {
  if (n <= cap_) return true;
  if (n >= 65520) return false;                     // Arduino's limit (a negative length lands here too)
  size_t size = (n + 16) & ~15u;                    // room for the terminator, in steps of 16 bytes
  char* p = (char*)realloc(heap_, size);
  if (!p) return false;
  if (!heap_) memcpy(p, small_, len_ + 1);
  heap_ = p;
  cap_ = size - 1;
  return true;
}

void String::assign(const char* s, size_t n) {
  if (!s || !reserve(n)) { setLen(0); return; }     // no text / no memory: empty, never a crash
  memmove(buf(), s, n);
  setLen(n);
}

void String::steal(String& o) {
  heap_ = o.heap_;
  len_ = o.len_;
  cap_ = o.cap_;
  memcpy(small_, o.small_, kInline);
  o.heap_ = nullptr;
  o.len_ = 0;
  o.cap_ = kInline - 1;
  o.small_[0] = 0;
}

void String::number(unsigned long long v, bool negative, unsigned base, unsigned maxBase) {
  if (base < 2 || base > maxBase) return;           // an empty text, as in Arduino's
  char t[8 * sizeof(v) + 2];
  char* p = t + sizeof(t);
  do { unsigned d = v % base; *--p = d < 10 ? '0' + d : 'a' + d - 10; v /= base; } while (v);
  if (negative) *--p = '-';
  assign(p, t + sizeof(t) - p);
}

// In other bases than 10 an int shows its two's complement (up to base 36), a long "-" (up to base 16).
void String::signedNumber(long long v, bool isLong, unsigned base) {
  bool negative = v < 0 && (isLong || base == 10);
  number(negative ? 0ULL - (unsigned long long)v : isLong ? v : (uint32_t)v, negative, base, isLong ? 16 : 36);
}

// Arduino's steps (round half up, then digit by digit), not snprintf's: the last digit must be the same.
String::String(double v, unsigned int decimals) {
  if (isnan(v) || isinf(v)) { assign(isnan(v) ? "nan" : "inf", 3); return; }
  bool negative = v < 0;
  if (negative) v = -v;
  double half = 2, unit = 1;
  for (unsigned i = 0; i < decimals; i++) half *= 10;
  v += 1 / half;
  unsigned before = 1;                              // digits before the point
  for (; v >= 10 * unit; before++) unit *= 10;
  v /= unit;
  if (!reserve(before + decimals + 2)) return;
  if (negative) concat('-');
  else if (!decimals && before == 1) concat(' ');   // filled up to decimals + 2 characters
  for (unsigned left = before + decimals; left--;) {
    int digit = v < 9 ? (int)v : 9;
    concat((char)('0' + digit));
    if (decimals && left == decimals) concat('.');
    v = (v - digit) * 10;
  }
}

bool String::concat(const char* s, unsigned int n) {
  if (!s) return false;
  if (!n) return true;
  // The source may be part of this very text (s += s): remember where, the buffer may move.
  const char* old = data();
  bool inside = s >= old && s <= old + len_;
  size_t at = inside ? s - old : 0;
  if (!reserve(len_ + n)) return false;
  memmove(buf() + len_, inside ? data() + at : s, n);
  setLen(len_ + n);
  return true;
}

bool String::equalsIgnoreCase(const String& o) const {
  if (len_ != o.len_) return false;
  for (uint32_t i = 0; data()[i]; i++)
    if (tolower((unsigned char)data()[i]) != tolower((unsigned char)o.data()[i])) return false;
  return true;
}

char& String::operator[](unsigned int i) {
  static char nowhere;
  if (i >= len_) { nowhere = 0; return nowhere; }
  return buf()[i];
}

int String::indexOf(char c, unsigned int from) const {
  if (from >= len_) return -1;
  const char* p = strchr(data() + from, c);
  return p ? (int)(p - data()) : -1;
}

int String::indexOf(const char* s, unsigned int from) const {
  if (!s || from >= len_) return -1;
  const char* p = strstr(data() + from, s);
  return p ? (int)(p - data()) : -1;
}

int String::lastIndexOf(char c) const {
  if (!len_) return -1;
  const char* p = strrchr(data(), c);
  return p && (uint32_t)(p - data()) < len_ ? (int)(p - data()) : -1;
}

String String::substring(unsigned int from, unsigned int to) const {
  if (from > to) { unsigned int t = from; from = to; to = t; }
  String out;
  if (from >= len_) return out;
  if (to > len_) to = len_;
  out.assign(data() + from, to - from);
  return out;
}

void String::replace(char find, char with) {
  for (char* p = buf(); *p; p++) if (*p == find) *p = with;
}

void String::replace(const String& find, const String& with) {
  if (!len_ || !find.len_) return;
  String out;
  const char* p = data();
  bool ok = true, any = false;
  for (const char* hit; (hit = strstr(p, find.data())) != nullptr; p = hit + find.len_) {
    ok = ok && out.concat(p, hit - p) && out.concat(with);
    any = true;
  }
  if (!any || !ok || !out.concat(p, data() + len_ - p)) return;
  *this = static_cast<String&&>(out);
}

void String::remove(unsigned int index, unsigned int count) {
  if (index >= len_ || !count) return;
  if (count > len_ - index) count = len_ - index;
  memmove(buf() + index, data() + index + count, len_ - index - count);
  setLen(len_ - count);
}

void String::trim() {
  const char* a = data();
  const char* b = a + len_;
  while (a < b && isspace((unsigned char)*a)) a++;
  while (b > a && isspace((unsigned char)b[-1])) b--;
  uint32_t n = b - a;
  memmove(buf(), a, n);
  setLen(n);
}
