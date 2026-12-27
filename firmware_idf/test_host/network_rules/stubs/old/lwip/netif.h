#pragma once
#include "lwip/ip_addr.h"
// only for printing IPv6 zones, which we never have
struct netif { struct netif* next; unsigned char num; char name[2]; };
static struct netif* const netif_list = 0;
static inline int netif_get_index(const struct netif* n) { return n->num + 1; }
