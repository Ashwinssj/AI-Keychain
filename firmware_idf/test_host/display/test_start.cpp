// One transfer gets lost while the panel is being started. Later failures must be treated just as well as after a
// perfect start: a lit panel is left alone (its registers being written makes it blink), a restarted one is repaired.
#include <unistd.h>

#include "bus.h"
#include "test.h"

static const DriverApi* fresh(const char* file) {              // a copy of the driver with its variables as after a reset
  std::string copy = std::string(file) + ".XXXXXX";
  int to = mkstemp(&copy[0]);
  FILE *in = fopen(file, "rb"), *out = fdopen(to, "wb");
  static char p[65536];
  while (size_t n = fread(p, 1, sizeof(p), in)) fwrite(p, 1, n, out);
  fclose(in);
  fclose(out);
  const DriverApi* a = loadDriver(copy.c_str());
  unlink(copy.c_str());
  return a;
}

int main(int, char** argv) {
  int cases = 0;
  for (bool stillLit : {false, true})                          // true: only the keychain restarted, the panel shows a picture
    for (int how = 0; how < 3; how++)
      for (int at = -1; at < 11; at++) {                       // which transfer fails (-1: none)
        Bus b;
        b.hz = 400000;
        b.dip();
        if (stillLit) {
          const uint8_t on[] = {0x00, 0xD5, 0x80, 0xA8, 0x3F, 0xAD, 0x8B, 0xA1, 0xC8, 0xDA, 0x12, 0xAF};
          b.panel.write(on, sizeof(on));
        }
        const DriverApi* d = fresh(argv[1]);
        d->attach(&b);
        d->create();
        b.failAt = at;
        b.failHow = (Bus::How)how;
        d->begin();
        d->contrast(0xCF);
        auto frames = [&](int n) {
          for (int i = 0; i < n; i++) {
            Op o = {};
            o.kind = kFillRect;
            o.a[0] = i % 100;
            o.a[1] = 10;
            o.a[2] = o.a[3] = 20;
            o.color = i & 1;
            d->draw(o);
            d->display();
            b.wait(20);
          }
        };
        auto fine = [&] { return b.panel.shows(d->buffer()) && b.panel.lit(); };
        frames(100);
        bool started = fine();
        int blinks = 0;
        b.tap = [&](const uint8_t* p, size_t n) { blinks += n > 10 && p[0] == 0 && b.panel.lit(); };
        for (int k = 0; k < 20; k++) { b.failAt = 2; b.failHow = Bus::kNoAnswer; frames(50); }
        b.failAt = -1;
        frames(50);
        int blinked = blinks;
        b.dip();                                               // the panel restarts between two transfers
        frames(250);
        cases++;
        if (!started || blinked || !fine())
          fail("%s, transfer %d lost (%s): %s after 2 s, %d blinks from 20 lost transfers, %s 5 s after a restart of the panel",
               stillLit ? "panel still lit" : "panel just powered", at, howName((Bus::How)how), started ? "fine" : "NOT FINE", blinked,
               fine() ? "fine" : "DARK");
      }
  printf("  %d starts with one lost transfer\n", cases);
  return finish("start");
}
