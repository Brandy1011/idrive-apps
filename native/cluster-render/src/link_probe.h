/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
/* The TCP connection that carries the upload to the display, as the kernel
 * sees it (sock_diag with tcp_info, no privileges needed): round-trip time,
 * data in flight, retransmissions, time limited by the receiver's window,
 * delivery rate. LinkTrace (link_trace.h) puts it in the log beside the
 * bytes written, second by second. The connection is the established one,
 * loopback left out, whose acknowledged bytes in a second grew most and by
 * at least half of what the writes sent in it: the one they go over (on
 * the head unit, vsomeipd's connection to the cluster). Until one has,
 * nothing is read. */
#ifndef CRS_LINK_PROBE_H
#define CRS_LINK_PROBE_H

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <string>
#include <vector>

namespace crs {

struct TcpState {
    std::string peer;               /* "a.b.c.d:port", or the IPv6 address in hex */
    uint64_t bytes_acked = 0;
    uint32_t rtt_us = 0, min_rtt_us = 0;
    uint32_t unacked = 0, mss = 0;  /* segments in flight, their size */
    uint32_t total_retrans = 0;
    uint32_t notsent = 0;           /* bytes written, not sent yet */
    uint64_t delivery_rate = 0;     /* bytes a second */
    uint64_t busy_us = 0, rwnd_limited_us = 0;
};

/* The established, non-loopback connections of a sock_diag answer (netlink
 * messages, INET_DIAG_INFO asked for) added to out; *done: the answer's
 * last message was in buf. */
void parse_diag(const char *buf, size_t len, std::vector<TcpState> *out, bool *done);

class LinkProbe {
public:
    ~LinkProbe();
    /* Reads every TCP connection: the writes' one into *out; false while
     * none is known, or the kernel cannot be asked. */
    bool read(TcpState *out);
    /* read() with the connections given: all of them, as parse_diag gives
     * them. */
    bool take(const std::vector<TcpState> &all, TcpState *out);
    /* A second ended in which the writes sent written bytes: the
     * connection whose acknowledged bytes grew most in it, by at least
     * half of them, is the writes' one from now. */
    void second(uint64_t written);
    /* The writes' connection, "" while none is known. */
    const std::string &connection() const { return locked_; }

private:
    int fd_ = -1;
    bool failed_ = false;
    std::map<std::string, uint64_t> acked_;   /* each connection's bytes_acked at the last read */
    std::map<std::string, uint64_t> grew_;    /* each one's growth in this second */
    std::string locked_;
};

}  // namespace crs

#endif
