#pragma once
#include "IPAddress.h"
struct NetworkManager { int hostByName(const char* name, IPAddress& out) { return out.fromString(name); } };
extern NetworkManager Network;
