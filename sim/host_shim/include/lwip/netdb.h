#pragma once

/* See lwip/sockets.h -- peerlink_rs_client.c only uses plain POSIX
 * getaddrinfo()/freeaddrinfo()/struct addrinfo, which the real macOS
 * netdb.h already provides. */

#include <netdb.h>
