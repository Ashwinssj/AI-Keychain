// itoa and utoa of the ESP32-C3's ROM, which the computer's C library does not have. Same rules as the code in
// the chip (read from esp32c3_rev3_rom.elf): bases 2..36, "-" only in base 10, anything else gives an empty text.
char* utoa(unsigned int v, char* s, int base) {
  char t[33];
  int n = 0, i = 0;
  if (base < 2 || base > 36) { s[0] = 0; return 0; }
  do t[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[v % base]; while (v /= base);
  while (n) s[i++] = t[--n];
  s[i] = 0;
  return s;
}

char* itoa(int v, char* s, int base) {
  if (base < 2 || base > 36) { s[0] = 0; return 0; }
  if (base == 10 && v < 0) { s[0] = '-'; utoa(0u - (unsigned)v, s + 1, base); }
  else utoa((unsigned)v, s, base);
  return s;
}
