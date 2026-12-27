#pragma once
#include <arpa/inet.h>
#include <stdint.h>
#include "lwip/err.h"
#undef INADDR_NONE                                // the core has a variable of this name
typedef struct ip4_addr { uint32_t addr; } ip4_addr_t;
typedef ip4_addr_t ip_addr_t;                     // IPv4 only
#define IPADDR_TYPE_V4 0
#define IPADDR_TYPE_V6 6
static const ip_addr_t ip_addr_any = {0};
#define ip_addr_isany(a) ((a) == 0 || (a)->addr == 0)
#define ip_addr_ismulticast(a) ((ntohl((a)->addr) & 0xF0000000u) == 0xE0000000u)
