// MicFilter against the loop in the original's microphone task: the same raw words must give the same bytes for
// the phone and the same loudness, also where the original's 32-bit multiplication overflows.
#include "common.h"
#include "ref_mic.h"

#include "mic_filter.h"

namespace {

Report report;
constexpr int kMax = 1 << 23;                      // 24-bit samples: -kMax .. kMax - 1
constexpr int kLimit = INT32_MAX / 255;            // beyond this, output * 255 does not fit in 32 bits

struct Chain {
  MicFilter filter;                                // the new one
  int32_t in = 0, out = 0;                         // the same arithmetic written out, wrapping like the chip does
  int level = 0;
  long samples = 0, overflows = 0;
  int32_t highest = 0;
  std::vector<int32_t> pending;

  void block(const char* what, const int32_t* raw, int n, int oddBytes) {
    int16_t a[256], b[256], c[256];
    int32_t loudest = 0;
    for (int i = 0; i < n; i++) {
      int32_t x = raw[i] >> 8;
      int64_t product = (int64_t)out * 255;
      overflows += product != (int32_t)product;
      int32_t y = x - in + ((int32_t)(uint32_t)product >> 8);
      in = x;
      out = y;
      highest = std::max(highest, abs(y));
      c[i] = (int16_t)std::min(32767, std::max(-32768, y >> OldMic::kShift));
      loudest = std::max(loudest, abs((int)c[i]));
    }
    std::vector<int32_t> read(raw, raw + n);
    read.push_back(-1);                            // up to 3 bytes of a next sample
    int sent = OldMic::feed(read.data(), n * 4 + (n < 256 ? oddBytes : 0), a);
    int32_t peak = filter.run(raw, b, n, OldMic::kShift);
    uint8_t now = MicFilter::level(peak);
    level = now > level ? now : level > 3 ? level - 3 : 0;      // as in main/audio.cpp: fast up, slowly down
    samples += n;
    report.checks++;
    bool same = sent == n && !memcmp(a, b, n * 2) && !memcmp(b, c, n * 2) && peak == loudest && level == OldMic::level();
    if (same) return;
    int at = 0;
    while (at < n - 1 && a[at] == b[at] && b[at] == c[at]) at++;
    char t[3][60];
    snprintf(t[0], 60, "raw %08x after %ld samples", (unsigned)raw[at], samples - n + at);
    snprintf(t[1], 60, "%d, level %d, %d sent", a[at], OldMic::level(), sent);
    snprintf(t[2], 60, "%d, level %d, peak %d, by hand %d", b[at], level, (int)peak, c[at]);
    report.differ(what, t[0], t[1], t[2]);
  }
};

Chain chain;
Rng g(11);
const char* gWhat = "";
long gStart = 0, gStartOverflows = 0;

void flush() {
  if (!chain.pending.empty()) chain.block(gWhat, chain.pending.data(), chain.pending.size(), g.below(4));
  chain.pending.clear();
}
void end() {
  flush();
  printf("  %-46s %9ld samples, %8ld overflows\n", gWhat, chain.samples - gStart, chain.overflows - gStartOverflows);
}
size_t gBlock = 256;
void word(int32_t raw) {                           // the raw word as the microphone sends it
  chain.pending.push_back(raw);
  if (chain.pending.size() < gBlock) return;
  flush();
  gBlock = g.chance(80) ? 256 : 1 + g.below(256);
}
void begin(const char* what) {                     // after silence, so that each kind starts from rest
  for (int i = 0; i < 6000; i++) word(0);
  flush();
  gWhat = what;
  gStart = chain.samples;
  gStartOverflows = chain.overflows;
}
void sample(double x) {                            // a 24-bit value, clipped, with anything in the 8 unused bits
  int v = (int)std::min<double>(kMax - 1, std::max<double>(-kMax, x));
  word((int32_t)((uint32_t)v << 8 | g.below(256)));
}
double noise(double size) { return (g.below(2001) + g.below(2001) + g.below(2001) - 3000.0) / 3000 * size; }

void streams(long scale) {
  begin("silence");
  for (long i = 0; i < 10 * scale; i++) word(0);
  end();

  begin("constant values");
  const int32_t kValues[] = {1, -1, 255, 256, -256, -257, 0x7FFFFFFF, INT32_MIN, 0x7FFFFF00, 0x40000000, -0x40000000, 12345678, -87654321};
  for (int32_t v : kValues) for (long i = 0; i < scale; i++) word(v);
  end();

  begin("DC steps");
  for (long i = 0; i < 40 * scale;) {
    int32_t v = g.chance(30) ? (g.chance(50) ? INT32_MAX : INT32_MIN) : g.chance(50) ? (int32_t)g.next() : (int32_t)g.next() >> g.below(24);
    for (long n = 1 + g.below(g.chance(50) ? 30 : 3000); n > 0; n--, i++) word(v);
  }
  end();

  begin("square waves, 100 % to 25 % of full scale");
  for (int half = 1; half <= 400; half++)
    for (double size : {1.0, 0.75, 0.51, 0.503, 0.5, 0.25})
      for (long i = 0, n = std::max<long>(half * 6, scale / 20); i < n; i++) sample((i / half) & 1 ? -kMax * size : kMax * size - 1);
  end();

  begin("random 32-bit words");
  for (long i = 0; i < 80 * scale; i++) word((int32_t)g.next());
  end();

  begin("quiet room: noise around an offset");
  for (int k = 0; k < 40; k++) {
    double offset = noise(40000), size = 20 + g.below(4000), drift = noise(0.2);
    for (long i = 0; i < scale; i++) sample(offset + drift * i + noise(size));
  }
  end();

  begin("speech-like: tones that swell, with noise");
  for (int k = 0; k < 40; k++) {
    double f1 = 100 + g.below(200), f2 = 500 + g.below(3000), loud = pow(10, -(double)g.below(40) / 10) * kMax, offset = noise(30000);
    for (long i = 0; i < scale; i++) {
      double t = i / 16000.0, swell = 0.5 - 0.5 * cos(2 * M_PI * 4 * t);
      sample(offset + swell * loud * (0.6 * sin(2 * M_PI * f1 * t) + 0.4 * sin(2 * M_PI * f2 * t)) + noise(300));
    }
  }
  end();

  begin("too loud: sines and thumps cut off at full scale");
  for (int k = 0; k < 40; k++) {
    double f = k % 2 ? 5 + g.below(60) : 100 + g.below(7000), gain = 1 + g.below(80) / 10.0, offset = noise(400000);
    for (long i = 0; i < scale; i++) sample(offset + gain * kMax * sin(2 * M_PI * f * i / 16000.0) + noise(2000));
  }
  end();

  begin("jumps between the extremes");
  for (long i = 0; i < 40 * scale;) {
    const double kSpots[] = {-kMax, kMax - 1, -kMax / 2, kMax / 2, 0, -kMax, kMax - 1};
    double v = kSpots[g.below(7)];
    for (int n = 1 + g.below(6); n > 0; n--, i++) sample(v);
  }
  end();

  // Steer the filter's output to exact values on both sides of the limit where the multiplication overflows.
  begin("output just below and above the overflow limit");
  for (long i = 0; i < 20 * scale; i++) {
    flush();                                       // the state below is only current then
    int64_t want = (g.chance(50) ? 1 : -1) * (int64_t)(kLimit - 3 + g.below(8));
    if (g.chance(40)) want = noise(kMax);
    int64_t x = want + chain.in - ((int32_t)((uint32_t)chain.out * 255u) >> 8);
    if (x < -kMax || x >= kMax) x = g.chance(50) ? -kMax : kMax - 1;
    word((int32_t)((uint32_t)x << 8));
    if (i >= 2 * scale) for (int n = 0; n < 9; n++, i++) sample(x);      // most of them in longer reads
  }
  end();
}

}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  long scale = argc > 1 ? atol(argv[1]) : 50000;
  OldMic::start();
  for (int32_t p = -5; p <= 70000; p++) report.expect(OldMic::toLevel(p) == MicFilter::level(p), "level(peak)", std::to_string(p));
  for (int i = 0; i < 1000000; i++) {
    int32_t p = (int32_t)g.next() >> g.below(32);
    report.expect(OldMic::toLevel(p) == MicFilter::level(p), "level(peak)", std::to_string(p));
  }
  streams(scale);
  printf("%ld samples (shift %d), the multiplication overflowed for %ld of them, highest |output| %d (limit %d)\n",
         chain.samples, OldMic::kShift, chain.overflows, (int)chain.highest, kLimit);
  report.expect(chain.overflows > 0, "the overflow was reached");
  return report.finish("MicFilter");
}
