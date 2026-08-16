#pragma once

/*
 * lwIP's socket layer is intentionally BSD-socket-compatible, and
 * peerlink_rs_client.c's tcp_connect()/send_frame()/rs_task() only ever
 * call plain POSIX socket functions (socket/connect/send/recv/close/
 * fcntl/select/setsockopt) and structs (struct addrinfo, struct timeval) --
 * none of lwIP's own extensions -- so the real macOS system headers are a
 * correct, direct substitute with zero translation needed.
 */

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
