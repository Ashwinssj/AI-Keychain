// Frame-buffer fuzz: the same random drawing calls on both drivers; all 1024 bytes, the return value and the
// text cursor are compared after every single call.
//   test_fuzz original.so new.so <seed> <calls>
// Known and left out, because no screen comes near:
//  - a line that ends at pixel 32767 loops forever in the original and one that ends beyond it is drawn wrong
//    (16-bit overflow); the new driver draws both correctly, unless the picture is turned sideways;
//  - character 255 with cp437 off reads 5 bytes behind Adafruit's font table, in both (it is the same file).
#include "test.h"

namespace {

struct NoBus : Host {
  uint64_t us() override { return 0; }
  void wait(uint32_t) override {}
  long rnd(long from, long) override { return from; }
  void speed(uint32_t) override {}
  bool probe(uint8_t, int) override { return true; }
  bool write(uint8_t, const uint8_t*, size_t, int) override { return true; }
  void recover() override {}
  bool read(uint8_t, uint8_t, uint8_t*, size_t, int) override { return false; }
} bus;

const char* const kNames[kKinds] = {
    "pixel", "vline", "hline", "line", "rect", "fillRect", "roundRect", "fillRoundRect", "circle", "fillCircle", "triangle",
    "fillTriangle", "bitmap", "bitmapBg", "text", "char", "clear", "rotation", "fillScreen", "writeFillRect", "writeFastVLine",
    "writeFastHLine", "xBitmap", "ellipse", "fillEllipse", "circleHelper", "fillCircleHelper", "rotatedRect", "fillRotatedRect",
    "getPixel"};

// How often each kind is drawn, out of the sum
const int kWeights[kKinds] = {12, 14, 14, 10, 6, 12, 6, 12, 5, 6, 4, 12, 4, 4, 14, 5, 2, 2, 1, 3, 3, 3, 2, 1, 1, 1, 1, 1, 1, 6};

uint8_t bits[64 * 1024];                            // random picture data for the bitmaps

int coordinate(Random& r, int size) {
  static const int edges[] = {-9, -8, -7, -1, 0, 1, 7, 8, 9, 15, 16, 31, 32, 54, 55, 56, 62, 63, 64, 65, 71, 72, 126, 127, 128, 129};
  int k = r.in(0, 99);
  if (k < 60) return r.in(0, size - 1);             // on the screen
  if (k < 75) return r.of(edges);
  if (k < 95) return r.in(-40, size + 40);          // around it
  return r.in(-1500, 1500);                         // far away
}
int length(Random& r) {
  int k = r.in(0, 99);
  if (k < 45) return r.in(1, 20);
  if (k < 80) return r.in(1, 128);
  if (k < 86) return 0;
  if (k < 94) return r.in(-20, -1);
  return r.in(100, 260);
}
uint16_t color(Random& r) {
  int k = r.in(0, 99);
  return k < 38 ? 1 : k < 66 ? 0 : k < 93 ? 2 : k < 97 ? 3 : r.in(3, 65535);
}

Op randomOp(Random& r, bool sideways) {
  static int total = 0;
  if (!total) for (int w : kWeights) total += w;
  Op o = {};
  int k = r.in(0, total - 1);
  while (k >= kWeights[o.kind]) k -= kWeights[o.kind++];
  int w = sideways ? 64 : 128, h = sideways ? 128 : 64;
  o.a[0] = coordinate(r, w);
  o.a[1] = coordinate(r, h);
  o.color = color(r);
  o.bg = color(r);
  switch (o.kind) {
    case kVLine: case kHLine: case kWriteVLine: case kWriteHLine: o.a[2] = length(r); break;
    case kLine: case kTriangle: case kFillTriangle:
      for (int i = 2; i < 6; i++) o.a[i] = i & 1 ? coordinate(r, h) : coordinate(r, w);
      break;
    case kRect: case kFillRect: case kWriteRect: o.a[2] = length(r); o.a[3] = length(r); break;
    case kRoundRect: case kFillRoundRect: o.a[2] = length(r); o.a[3] = length(r); o.a[4] = r.in(-1, 14); break;
    case kCircle: case kFillCircle: o.a[2] = r.chance(90) ? r.in(0, 34) : r.in(-3, 90); break;
    case kCircleHelper: o.a[2] = r.in(0, 30); o.a[3] = r.in(0, 15); break;
    case kFillCircleHelper: o.a[2] = r.in(0, 30); o.a[3] = r.in(0, 3); o.a[4] = r.in(-3, 40); break;
    case kEllipse: case kFillEllipse: o.a[2] = r.in(0, 40); o.a[3] = r.in(0, 40); break;
    case kRotatedRect: case kFillRotatedRect: o.a[2] = r.in(1, 60); o.a[3] = r.in(1, 60); o.a[4] = r.in(-400, 400); break;
    case kBitmap: case kBitmapBg: case kXBitmap:
      o.a[2] = r.chance(8) ? r.in(-5, 0) : r.in(1, 130);
      o.a[3] = r.chance(8) ? r.in(-5, 0) : r.in(1, 70);
      o.bits = bits + r.in(0, sizeof(bits) - 17 * 70 - 1);
      break;
    case kText: case kChar: {
      o.cp437 = r.chance(70);
      o.wrap = r.chance(40);
      o.sizeX = r.chance(60) ? 1 : r.in(0, 5);
      o.sizeY = r.chance(70) ? o.sizeX : r.in(0, 5);
      if (o.kind == kChar && !o.sizeX) o.sizeX = 1;
      if (r.chance(45)) o.bg = o.color;             // no background
      int n = r.in(1, r.chance(80) ? 6 : 22);
      for (int i = 0; i < n; i++) o.text[i] = r.chance(6) ? '\n' : r.chance(3) ? '\r' : r.chance(75) ? r.in(32, 126) : r.in(1, o.cp437 ? 255 : 254);
      break;
    }
    case kRotation: o.a[0] = r.chance(95) ? r.in(0, 3) : r.in(4, 255); break;
    case kGetPixel: break;
  }
  return o;
}

void describe(const Op& o, int rotation, char* out, size_t n) {
  int k = snprintf(out, n, "rotation %d: %s(%d, %d, %d, %d, %d, %d) color %u bg %u", rotation & 3, kNames[o.kind], o.a[0], o.a[1], o.a[2],
                   o.a[3], o.a[4], o.a[5], o.color, o.bg);
  if (o.kind == kText || o.kind == kChar) snprintf(out + k, n - k, " size %d,%d wrap %d cp437 %d", o.sizeX, o.sizeY, o.wrap, o.cp437);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) return 2;
  const DriverApi *a = loadDriver(argv[1]), *b = loadDriver(argv[2]);
  uint64_t seed = strtoull(argv[3], nullptr, 0);
  long calls = atol(argv[4]);
  Random r(seed);
  for (uint8_t& x : bits) x = r.chance(30) ? (r.chance(50) ? 0xFF : 0) : r.next();
  for (const DriverApi* d : {a, b}) { d->attach(&bus); d->create(); if (!d->begin()) fail("begin"); }
  Op clear = {};
  clear.kind = kClear;
  a->draw(clear); b->draw(clear);                   // begin() leaves Adafruit's logo in the original's buffer

  long byKind[kKinds] = {}, byRotation[4] = {}, changed = 0;
  int rotation = 0;
  uint8_t before[1024];
  memcpy(before, a->buffer(), 1024);
  for (long i = 0; i < calls && gFailures < 12; i++) {
    Op o = randomOp(r, rotation & 1);
    int ra = a->draw(o), rb = b->draw(o);
    byKind[o.kind]++;
    if (o.kind == kRotation) rotation = o.a[0];
    byRotation[rotation & 3]++;
    bool same = !memcmp(a->buffer(), b->buffer(), 1024);
    if (!same || ra != rb || a->state() != b->state()) {
      char t[200];
      describe(o, rotation, t, sizeof(t));
      fail("call %ld, %s: %s (returned %d / %d)", i, t, same ? "buffers equal, state differs" : "buffers differ", ra, rb);
      if (!same && gFailures <= 2) { printf("    1 = only the original, 2 = only the new driver\n"); printBuffer(a->buffer(), b->buffer()); }
      a->draw(clear); b->draw(clear);
      continue;
    }
    if (memcmp(before, a->buffer(), 1024)) { changed++; memcpy(before, a->buffer(), 1024); }
  }
  long done = 0;
  for (long n : byKind) done += n;
  printf("fuzz seed %llu: %ld calls compared, %ld of them changed the picture; rotations %ld/%ld/%ld/%ld\n", (unsigned long long)seed, done,
         changed, byRotation[0], byRotation[1], byRotation[2], byRotation[3]);
  printf("  ");
  for (int k = 0; k < kKinds; k++) printf("%s %ld%s", kNames[k], byKind[k], k + 1 < kKinds ? ", " : "\n");
  return finish("fuzz");
}
