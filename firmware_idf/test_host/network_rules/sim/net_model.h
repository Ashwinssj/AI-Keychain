// TCP and UDP between the keychain and the phones, as lwIP shows it to the firmware.
#pragma once
#include <stdint.h>

#include <deque>
#include <string>

struct Phone;
struct Server;                                    // the phone's end of a connection (phones.cpp)

struct Tcp {
  enum State { Fresh, Calling, Open, Dead } state = Fresh;
  int err = 0;                                    // why it is dead, told once
  bool given = false;                             // the firmware closed it
  std::string ip;
  int port = 0;
  std::string rx;                                 // arrived, not read yet
  bool rxFin = false;                             // the phone closed its side
  size_t unacked = 0;                             // part of the send buffer in use
  bool finSent = false;

  Phone* phone = nullptr;
  int epoch = 0;
  Server* server = nullptr;                       // null: the phone doesn't know this connection (any more)

  struct Piece { std::string bytes; bool fin = false, rst = false; };
  std::deque<Piece> up, down;                     // not delivered yet, in order
  bool upBusy = false, downBusy = false;          // a delivery or a retry is on its way
  int upTries = 0, downTries = 0;
};

void tcpFromPhone(Tcp* c, const std::string& bytes, bool fin = false, bool rst = false);
void tcpDie(Tcp* c, int err);

// phones.cpp
void serverAccepted(Tcp* c, Phone* p);
void serverData(Tcp* c, const std::string& bytes);
void serverFin(Tcp* c, bool rst);
