// The helper on the laptop (laptop_helper/claude_helper.py) as the keychain sees it through the phone: its end of the
// sealed channel, and answers to what the keychain asks by itself. The test says the rest.
#pragma once
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <string.h>

#include <string>
#include <vector>

#include "app_api.h"

struct Laptop {
  static constexpr const char* kKey = "00112233445566778899aabbccddeeff0123456789abcdef0123456789ABCDEF";
  bool silent = false;                              // doesn't answer by itself
  int deaf = 0, mute = 0;                           // so many greetings, or first sealed words to the keychain, get lost
  std::string list = "aaaaaaaa\to\tFix the printer\tardino 5m ago\nbbbbbbbb\t-\tWrite the letter to the landlord about the roof\tdocs 1d ago";
  std::string page = "-\tFix the printer\t0\t\nIt prints again.";     // of the session that is opened
  std::vector<std::string> heard;                   // what the keychain said, readable
  size_t served = 0;

  void serve(AppWorld& w) {                         // what is new in w.out
    if (served > w.out.size()) served = 0;
    while (served < w.out.size()) {
      std::string m = w.out[served++];
      if (m.compare(0, 6, "CC:HI:") == 0) { if (deaf) deaf--; else hello(w, m.substr(6)); }
      else if (m.compare(0, 3, "CC:") == 0 && m != "CC:NEW") take(w, m.substr(3));
    }
  }
  void says(AppWorld& w, const std::string& text) { w.in.push_back("CC:" + hex(crypt(true, in_, sent_++, text))); }
  int count(const char* what) const { int n = 0; for (auto& h : heard) n += h.compare(0, strlen(what), what) == 0; return n; }

 private:
  std::string out_, in_;                            // keys: from the keychain, to the keychain
  uint32_t got_ = 0, sent_ = 0;

  static std::string hex(const std::string& b) { std::string s; char d[3]; for (uint8_t c : b) { snprintf(d, 3, "%02x", c); s += d; } return s; }
  static std::string unhex(const std::string& s) { std::string b; for (size_t i = 0; i + 1 < s.size(); i += 2) b += (char)strtoul(s.substr(i, 2).c_str(), nullptr, 16); return b; }
  static std::string hmac(const std::string& key, const std::string& text) {
    std::string h(32, 0);
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t*)key.data(), key.size(), (const uint8_t*)text.data(), text.size(), (uint8_t*)&h[0]);
    return h;
  }
  static std::string crypt(bool seal, const std::string& key, uint32_t n, const std::string& text) {      // "" = not genuine
    uint8_t iv[12] = {0, 0, 0, 0, 0, 0, 0, 0, uint8_t(n >> 24), uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n)};
    if (key.empty() || (!seal && text.size() < 16)) return "";
    size_t size = seal ? text.size() : text.size() - 16;
    std::string to(size + (seal ? 16 : 0), 0);
    mbedtls_gcm_context c;
    mbedtls_gcm_init(&c);
    mbedtls_gcm_setkey(&c, MBEDTLS_CIPHER_ID_AES, (const uint8_t*)key.data(), 128);
    int bad = seal ? mbedtls_gcm_crypt_and_tag(&c, MBEDTLS_GCM_ENCRYPT, size, iv, 12, nullptr, 0, (const uint8_t*)text.data(), (uint8_t*)&to[0], 16, (uint8_t*)&to[size])
                   : mbedtls_gcm_auth_decrypt(&c, size, iv, 12, nullptr, 0, (const uint8_t*)text.data() + size, 16, (const uint8_t*)text.data(), (uint8_t*)&to[0]);
    mbedtls_gcm_free(&c);
    return bad ? "" : to;
  }
  void hello(AppWorld& w, const std::string& theirs) {
    std::string mine(16, (char)(theirs[0] + 1)), secret = hmac(unhex(kKey), "aikc-claude-1" + unhex(theirs) + mine);
    out_ = hmac(secret, "a>b").substr(0, 16);
    in_ = hmac(secret, "b>a").substr(0, 16);
    got_ = sent_ = 0;
    w.in.push_back("CC:HI:" + hex(mine));
  }
  void take(AppWorld& w, const std::string& box) {
    std::string text = crypt(false, out_, got_, unhex(box));
    if (text.empty()) { heard.push_back("(unreadable)"); return; }
    got_++;
    heard.push_back(text);
    if (silent) return;
    if (text.compare(0, 3, "HI\t") == 0) { if (mute) mute--; else says(w, "N"); }
    if (text == "LIST") says(w, "L\t" + list);
    if (text.compare(0, 4, "GET\t") == 0) says(w, "S\t" + text.substr(4) + "\t" + page);
  }
};
