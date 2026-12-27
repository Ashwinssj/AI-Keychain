#include "claude.h"

#include <esp_random.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <nvs.h>

#include "config.h"
#include "net.h"

namespace {

using namespace Claude;

State st;
bool gPageOpen = false;                      // the laptop sends lists only while somebody looks at them
uint32_t gTalk = 0;                          // number of the command being spoken
char gSentTo[9] = "";                        // D7 sent a command to this session, and the laptop hasn't said yet that it has it
bool gLost = false;
char gPlain[kMaxWords + 140];                // the last message; News points into it

// --------------------------------------------------------------------------
// The sealed channel. Each side says 16 random bytes in the clear; from these and the key every direction gets an
// AES key of its own, and message n of a direction is AES-128-GCM with n as its nonce. So nothing can be read,
// changed, repeated, left out or sent back. The other end is Sealed in laptop_helper/claude_helper.py.
// --------------------------------------------------------------------------
constexpr size_t kTag = 16, kMostOut = 80;
bool gPaired = false;
uint8_t gKey[32];
bool gLaptop = false;                        // the phone says it is connected
bool gAsked = false, gSealed = false;        // our random bytes are out; both keys are made
uint8_t gMine[16], gKeyOut[16], gKeyIn[16];
uint32_t gOut = 0, gIn = 0, gAskedAt = 0;
constexpr uint32_t kSoon = 5000, kSeldom = 60000;
uint32_t gPatience = kSoon;                  // for the laptop's answer; longer each time, as it may have another key

void hex(char* to, const uint8_t* from, size_t n) {
  for (size_t i = 0; i < n; i++) snprintf(to + 2 * i, 3, "%02x", from[i]);
}
bool unhex(uint8_t* to, const char* from, size_t n) {
  for (size_t i = 0; i < 2 * n; i++) {
    char c = from[i];
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) return false;
    to[i / 2] = i % 2 ? to[i / 2] << 4 | v : v;
  }
  return true;
}

void hmac(uint8_t out[32], const uint8_t* key, const void* data, size_t n) {
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 32, (const uint8_t*)data, n, out);
}

bool crypt(bool seal, const uint8_t* key, uint32_t number, const uint8_t* in, size_t n, uint8_t* out, uint8_t* tag) {
  uint8_t iv[12] = {0, 0, 0, 0, 0, 0, 0, 0, (uint8_t)(number >> 24), (uint8_t)(number >> 16), (uint8_t)(number >> 8), (uint8_t)number};
  mbedtls_gcm_context c;
  mbedtls_gcm_init(&c);
  int bad = mbedtls_gcm_setkey(&c, MBEDTLS_CIPHER_ID_AES, key, 128);
  if (!bad) bad = seal ? mbedtls_gcm_crypt_and_tag(&c, MBEDTLS_GCM_ENCRYPT, n, iv, sizeof(iv), nullptr, 0, in, out, kTag, tag)
                       : mbedtls_gcm_auth_decrypt(&c, n, iv, sizeof(iv), nullptr, 0, tag, kTag, in, out);
  mbedtls_gcm_free(&c);
  return !bad;
}

void closeChannel() {
  gSealed = gAsked = st.on = false;
  st.one.mark = '-';                         // what it is doing now is not known any more, and it can't be stopped from here
  if (gSentTo[0]) gLost = true;
  gSentTo[0] = 0;
}

void ask() {                                 // our half of a new channel
  closeChannel();
  gAskedAt = millis();
  esp_fill_random(gMine, sizeof(gMine));
  char out[7 + 32 + 1] = "CC:HI:";
  hex(out + 6, gMine, sizeof(gMine));
  gAsked = Net::sendText(out);
}

void makeKeys(const uint8_t theirs[16]) {
  uint8_t mix[13 + 32], secret[32], key[32];
  memcpy(mix, "aikc-claude-1", 13);
  memcpy(mix + 13, gMine, 16);
  memcpy(mix + 29, theirs, 16);
  hmac(secret, gKey, mix, sizeof(mix));
  hmac(key, secret, "a>b", 3);
  memcpy(gKeyOut, key, 16);
  hmac(key, secret, "b>a", 3);
  memcpy(gKeyIn, key, 16);
  gOut = gIn = 0;
  gSealed = true;
  gAsked = false;                            // these random bytes are used up
}

bool send(const char* text) {
  size_t n = strlen(text);
  if (!gSealed || n > kMostOut) return false;
  uint8_t box[kMostOut + kTag];
  if (!crypt(true, gKeyOut, gOut, (const uint8_t*)text, n, box, box + n)) return false;
  char out[3 + 2 * sizeof(box) + 1] = "CC:";
  hex(out + 3, box, n + kTag);
  if (!Net::sendText(out)) return false;     // it never left: the number is still free
  gOut++;
  return true;
}
bool send(const char* what, const char* key) {
  char line[kMostOut + 1];
  snprintf(line, sizeof(line), "%s\t%s", what, key);
  return send(line);
}

bool receive(const char* digits) {           // into gPlain
  size_t n = strlen(digits);
  if (n % 2 || n / 2 <= kTag || n / 2 - kTag >= sizeof(gPlain)) return false;
  n /= 2;
  uint8_t* box = (uint8_t*)malloc(n);
  if (!box) return false;
  bool ok = unhex(box, digits, n) && crypt(false, gKeyIn, gIn, box, n - kTag, (uint8_t*)gPlain, box + n - kTag);
  free(box);
  if (!ok) return false;
  gPlain[n - kTag] = 0;
  gIn++;
  return true;
}

// --------------------------------------------------------------------------
// What the laptop says: fields between TABs, a longer text or rows after a line break.
// --------------------------------------------------------------------------
char* cut(char*& p, char at) {
  char *start = p, *end = strchr(p, at);
  if (end) { *end = 0; p = end + 1; }
  else p += strlen(p);
  return start;
}

void setMark(Session& s, const char* mark) {
  s.mark = mark[0] ? mark[0] : '-';
  s.fresh = mark[0] && mark[1] == '!';
}
template <size_t N> void put(char (&to)[N], const char* from) { snprintf(to, N, "%s", from); }

bool isOpen(const char* key) { return st.one.key[0] && !strcmp(st.one.key, key); }

void takeList(char* p) {
  char chosen[9];
  put(chosen, st.count ? st.list[st.at].key : "");
  st.count = 0;
  while (*p && st.count < kMaxSessions) {
    char* row = cut(p, '\n');
    Session& s = st.list[st.count++];
    put(s.key, cut(row, '\t'));
    setMark(s, cut(row, '\t'));
    put(s.title, cut(row, '\t'));
    put(s.info, row);
  }
  uint8_t before = st.at;
  st.at = st.count && before >= st.count ? st.count - 1 : st.count ? before : 0;
  for (uint8_t i = 0; i < st.count; i++) if (!strcmp(st.list[i].key, chosen)) st.at = i;   // it may have moved
  st.listed = true;
}

void got(const char* key, bool read) {
  char line[12];
  snprintf(line, sizeof(line), "%s\t%d", key, read);
  send("GOT", line);
}

void setWork(const char* seconds, const char* activity) {
  st.since = millis() - (uint32_t)atol(seconds) * 1000;
  put(st.activity, activity);
}

News take(char* p) {
  News news;
  char* type = cut(p, '\t');
  switch (type[0]) {
    case 'N':                                // the channel stands
      st.on = true;
      gPatience = kSoon;
      if (gPageOpen) st.one.key[0] ? send("GET", st.one.key) : send("LIST");
      break;
    case 'L':
      takeList(p);
      break;
    case 'S': {                              // the open session
      char* head = cut(p, '\n');
      char* key = cut(head, '\t');
      if (!isOpen(key)) break;
      setMark(st.one, cut(head, '\t'));
      put(st.one.title, cut(head, '\t'));
      char* seconds = cut(head, '\t');
      setWork(seconds, head);
      put(st.answer, p);
      st.loaded = true;
      news.what = Event::Opened;
      break;
    }
    case 'W': {                              // it began, waits, reads a file, is free again
      char *key = cut(p, '\t'), *mark = cut(p, '\t'), *seconds = cut(p, '\t');
      if (strchr("raq", mark[0]) && !strcmp(key, gSentTo)) gSentTo[0] = 0;
      for (uint8_t i = 0; i < st.count; i++) if (!strcmp(st.list[i].key, key)) setMark(st.list[i], mark);
      if (isOpen(key)) { setMark(st.one, mark); setWork(seconds, p); }
      break;
    }
    case 'A': {                              // what the phone understood: send it?
      char* head = cut(p, '\n');
      char* ticket = cut(head, '\t');
      uint32_t talk = strtoul(cut(head, '\t'), nullptr, 10);
      if (!st.said || talk != gTalk || !isOpen(head)) break;        // cancelled in the meantime, or not what was said
      if (strlen(p) > kMaxWords) break;      // it could not be shown
      put(st.ticket, ticket);
      put(st.words, p);
      stopTalking();
      news.what = Event::Ask;
      break;
    }
    case 'D': {                              // a session is done
      char* head = cut(p, '\n');
      news.key = cut(head, '\t');
      if (!strcmp(news.key, gSentTo)) gSentTo[0] = 0;
      news.title = head;
      news.text = p;
      news.open = isOpen(news.key);
      news.what = Event::Done;
      if (news.open) { put(st.answer, p); st.loaded = st.one.fresh = true; }
      break;
    }
    case 'P':                                // something else about a session, or about none (key "")
      news.key = cut(p, '\t');
      news.open = isOpen(news.key);
      news.title = cut(p, '\t');
      news.text = p;
      news.what = Event::Popup;
      break;
    case 'E':
      gSentTo[0] = 0;
      news.text = p;
      news.what = Event::Failed;
      break;
  }
  return news;
}

}  // namespace

namespace Claude {

void begin() {
  nvs_handle_t h;
  if (nvs_open("aikc", NVS_READONLY, &h) != ESP_OK) return;
  size_t n = sizeof(gKey);
  gPaired = nvs_get_blob(h, "cckey", gKey, &n) == ESP_OK && n == sizeof(gKey);
  nvs_close(h);
}

bool paired() { return gPaired; }

bool setKey(const String& digits) {
  bool off = digits == "OFF";
  uint8_t key[sizeof(gKey)];
  if (!off && (digits.length() != 2 * sizeof(key) || !unhex(key, digits.c_str(), sizeof(key)))) return false;
  nvs_handle_t h;
  if (nvs_open("aikc", NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t e = off ? nvs_erase_key(h, "cckey") : nvs_set_blob(h, "cckey", key, sizeof(key));
  if (off && e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  if (e != ESP_OK) return false;
  closeChannel();
  gLost = false;
  gPaired = !off;
  if (off) memset(gKey, 0, sizeof(gKey));
  else memcpy(gKey, key, sizeof(gKey));
  st = State();
  Net::sendText("CC:NEW");                   // the phone asks again whether the laptop is there
  return true;
}

News onPhone(const String& message) {
  News news;
  const char* m = message.c_str() + 3;
  if (!gPaired) return news;
  if (!strcmp(m, "ON")) {
    if (st.on) news.what = Event::Off;       // the laptop has started over: what waited for D7 is void
    gLaptop = true;
    gPatience = kSoon;
    ask();
    return news;
  }
  if (!strcmp(m, "OFF")) {
    if (st.on) news.what = Event::Off;
    linkDown();
    return news;
  }
  if (!strncmp(m, "HI:", 3)) {
    uint8_t theirs[16];
    if (!gAsked || strlen(m + 3) != 32 || !unhex(theirs, m + 3, sizeof(theirs))) return news;
    makeKeys(theirs);
    send("HI", FW_VERSION);
    return news;
  }
  if (gSealed && receive(m)) {
    Serial.printf("[claude] %c\n", gPlain[0]);
    return take(gPlain);
  }
  if (st.on) news.what = Event::Off;         // not from our laptop, or one was lost: loop() starts again
  closeChannel();
  return news;
}

void loop() {
  if (!gPaired || !gLaptop || st.on || millis() - gAskedAt < gPatience) return;     // connected = the laptop's first sealed word came
  gPatience = min(2 * gPatience, kSeldom);
  ask();
}

void linkDown() {
  gLaptop = false;
  closeChannel();
}

const State& state() { return st; }

void askList() {
  gPageOpen = true;
  st.one = Session();
  st.loaded = st.talking = st.said = false;
  if (st.on) send("LIST");
}

void choose(int step) {
  if (st.count) st.at = (st.at + st.count + step) % st.count;
}

void open() {
  if (!st.count) return;
  st.one = st.list[st.at];
  st.loaded = false;
  st.answer[0] = st.activity[0] = 0;
  st.since = millis();
  st.page = 0;
  send("GET", st.one.key);
}

void setPage(uint8_t page) {
  st.page = page;
  if (page && st.one.fresh) { st.one.fresh = false; got(st.one.key, true); }
}

void talk() {
  st.talking = true;
  st.said = false;
  char line[24];
  snprintf(line, sizeof(line), "%lu\t%s", (unsigned long)++gTalk, st.one.key);
  send("TALK", line);
}
String talkStart() { return "REC:START:CLAUDE:" + String((unsigned long)gTalk); }
void talkOver() { st.said = st.talking; }
void stopTalking() { st.talking = st.said = false; }

bool answerCard(bool yes) {
  bool told = send(yes ? "YES" : "NO", st.ticket);
  st.ticket[0] = st.words[0] = 0;
  if (yes && told) {                         // from now on its page is about this command, not about the answer before it
    st.page = 0;
    st.one.mark = 'r';
    setWork("0", "Sending");
    put(gSentTo, st.one.key);
  }
  return told;
}

bool lostCommand() {
  bool lost = gLost;
  gLost = false;
  return lost;
}

bool stopWork() { return send("STOP", st.one.key); }

void announced(const char* key) { got(key, false); }

void leave() {
  if (gPageOpen) send("BYE");
  gPageOpen = false;
  st.one = Session();
  st.loaded = st.talking = st.said = false;
}

String describe() {
  if (!gPaired) return "no key: laptop_helper/claude_helper.py pair";
  String s = st.on ? "laptop connected" : gSealed ? "laptop is being checked" : "laptop not connected";
  return s + ", " + String(st.count) + " sessions, open: " + (st.one.key[0] ? st.one.key : "none");
}

}  // namespace Claude
