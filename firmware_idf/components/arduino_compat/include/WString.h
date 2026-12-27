// A small String with the same behaviour as the Arduino one, for the parts of it this firmware uses.
//
// The screen and app code is shared with the Arduino build, so it still speaks "String". This is an
// independent implementation; test_host/text_mic checks it against Arduino's own WString.cpp.
// Like Arduino's (and unlike std::string without exceptions), running out of memory never aborts: the
// text just comes out empty.
//
// Differences on purpose:
//  - a text is never "invalid": made from null, moved away or out of memory it is empty, c_str() is never null;
//  - when a + b + c runs out of memory, the parts that fit stay (Arduino's keeps only what comes after the gap);
//  - appending a piece of itself, and replace() by a longer text, never touch memory that isn't theirs.
#pragma once
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "pgmspace.h"

class __FlashStringHelper;
#define FPSTR(p) (reinterpret_cast<const __FlashStringHelper*>(p))
#define F(s) (FPSTR(PSTR(s)))

class String {
 public:
  String() {}
  String(const char* s) { assign(s, s ? strlen(s) : 0); }
  String(const char* s, unsigned int n) { assign(s, n); }
  String(const __FlashStringHelper* s) : String(reinterpret_cast<const char*>(s)) {}
  String(const String& o) { assign(o.data(), o.len_); }
  String(String&& o) noexcept { steal(o); }
  explicit String(char c) { assign(&c, c ? 1 : 0); }
  explicit String(unsigned char v, unsigned char base = 10) { number(v, false, base, 36); }
  explicit String(int v, unsigned char base = 10) { signedNumber(v, false, base); }
  explicit String(unsigned int v, unsigned char base = 10) { number(v, false, base, 36); }
  explicit String(long v, unsigned char base = 10) { signedNumber(v, true, base); }
  explicit String(unsigned long v, unsigned char base = 10) { number(v, false, base, 16); }
  explicit String(long long v, unsigned char base = 10) { signedNumber(v, true, base); }
  explicit String(unsigned long long v, unsigned char base = 10) { number(v, false, base, 16); }
  explicit String(float v, unsigned int decimals = 2) : String((double)v, decimals) {}
  explicit String(double v, unsigned int decimals = 2);
  ~String() { free(heap_); }

  String& operator=(const String& o) { if (this != &o) assign(o.data(), o.len_); return *this; }
  String& operator=(String&& o) noexcept { if (this != &o) { free(heap_); heap_ = nullptr; steal(o); } return *this; }
  String& operator=(const char* s) { assign(s, s ? strlen(s) : 0); return *this; }

  bool reserve(unsigned int n);
  unsigned int length() const { return len_; }
  bool isEmpty() const { return len_ == 0; }
  void clear() { setLen(0); }
  const char* c_str() const { return data(); }
  const char* begin() const { return data(); }
  const char* end() const { return data() + len_; }

  bool concat(const char* s, unsigned int n);
  bool concat(const char* s) { return s && concat(s, strlen(s)); }
  bool concat(const String& s) { return concat(s.data(), s.len_); }
  bool concat(char c) { return concat(&c, 1); }
  bool concat(unsigned char v) { return concat(String(v)); }
  bool concat(int v) { return concat(String(v)); }
  bool concat(unsigned int v) { return concat(String(v)); }
  bool concat(long v) { return concat(String(v)); }
  bool concat(unsigned long v) { return concat(String(v)); }
  bool concat(long long v) { return concat(String(v)); }
  bool concat(unsigned long long v) { return concat(String(v)); }
  bool concat(double v) { return concat(String(v)); }
  template <typename T> String& operator+=(const T& v) { concat(v); return *this; }

  bool equals(const String& o) const { return len_ == o.len_ && strcmp(data(), o.data()) == 0; }
  bool equals(const char* s) const { return s ? strcmp(data(), s) == 0 : data()[0] == 0; }
  int compareTo(const String& o) const { return strcmp(data(), o.data()); }
  bool equalsIgnoreCase(const String& o) const;
  bool operator==(const String& o) const { return equals(o); }
  bool operator==(const char* s) const { return equals(s); }
  bool operator!=(const String& o) const { return !equals(o); }
  bool operator!=(const char* s) const { return !equals(s); }
  bool operator<(const String& o) const { return compareTo(o) < 0; }
  bool operator>(const String& o) const { return compareTo(o) > 0; }

  bool startsWith(const String& p) const { return p.len_ <= len_ && strncmp(data(), p.data(), p.len_) == 0; }
  bool startsWith(const char* p) const { return p && strncmp(data(), p, strlen(p)) == 0; }
  bool endsWith(const String& s) const { return s.len_ <= len_ && strcmp(data() + len_ - s.len_, s.data()) == 0; }
  bool endsWith(const char* s) const { return s && strlen(s) <= len_ && strcmp(data() + len_ - strlen(s), s) == 0; }

  char charAt(unsigned int i) const { return (*this)[i]; }
  void setCharAt(unsigned int i, char c) { if (i < len_) buf()[i] = c; }
  char operator[](unsigned int i) const { return i < len_ ? data()[i] : 0; }
  char& operator[](unsigned int i);

  int indexOf(char c, unsigned int from = 0) const;
  int indexOf(const String& s, unsigned int from = 0) const { return indexOf(s.data(), from); }
  int indexOf(const char* s, unsigned int from = 0) const;
  int lastIndexOf(char c) const;
  String substring(unsigned int from) const { return substring(from, len_); }
  String substring(unsigned int from, unsigned int to) const;

  void replace(char find, char with);
  void replace(const String& find, const String& with);
  void remove(unsigned int index, unsigned int count = (unsigned int)-1);
  void toLowerCase() { for (char* p = buf(); *p; p++) *p = tolower((unsigned char)*p); }
  void toUpperCase() { for (char* p = buf(); *p; p++) *p = toupper((unsigned char)*p); }
  void trim();

  long toInt() const { return atol(data()); }
  float toFloat() const { return (float)atof(data()); }
  double toDouble() const { return atof(data()); }

 private:
  static constexpr unsigned kInline = 16;        // short texts live inside the object, no heap
  char* heap_ = nullptr;
  uint32_t len_ = 0, cap_ = kInline - 1;
  char small_[kInline] = {0};

  const char* data() const { return heap_ ? heap_ : small_; }
  char* buf() { return heap_ ? heap_ : small_; }
  void setLen(uint32_t n) { len_ = n; buf()[n] = 0; }
  void assign(const char* s, size_t n);
  void steal(String& o);
  void number(unsigned long long v, bool negative, unsigned base, unsigned maxBase);
  void signedNumber(long long v, bool isLong, unsigned base);
};

inline String operator+(String a, const String& b) { a.concat(b); return a; }
inline String operator+(String a, const char* b) { a.concat(b); return a; }
inline String operator+(String a, char b) { a.concat(b); return a; }
inline String operator+(String a, int b) { a += b; return a; }
inline String operator+(String a, unsigned int b) { a += b; return a; }
inline String operator+(String a, long b) { a += b; return a; }
inline String operator+(String a, unsigned long b) { a += b; return a; }
inline String operator+(String a, double b) { a += b; return a; }
inline String operator+(const char* a, const String& b) { String s(a); s.concat(b); return s; }
inline bool operator==(const char* a, const String& b) { return b.equals(a); }
