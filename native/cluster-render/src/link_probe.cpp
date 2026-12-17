/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#include "link_probe.h"

#include <arpa/inet.h>
#include <errno.h>
#include <linux/inet_diag.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sock_diag.h>
#include <linux/tcp.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

#include "log.h"

namespace crs {

namespace {

const unsigned kEstablished = 1;   /* TCP_ESTABLISHED */

std::string address(int family, const uint32_t *a, uint16_t port_be)
{
    char b[INET6_ADDRSTRLEN + 8];
    if (family == AF_INET) {
        inet_ntop(AF_INET, a, b, sizeof b);
    } else {
        /* IPv4-mapped written as IPv4 */
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::memcmp(a, mapped, 12) == 0)
            inet_ntop(AF_INET, a + 3, b, sizeof b);
        else
            inet_ntop(AF_INET6, a, b, sizeof b);
    }
    return std::string(b) + ":" + std::to_string(ntohs(port_be));
}

bool loopback(int family, const uint32_t *a)
{
    if (family == AF_INET)
        return (ntohl(a[0]) >> 24) == 127;
    static const uint8_t one[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    return std::memcmp(a, one, 16) == 0 ||
           (std::memcmp(a, mapped, 12) == 0 && reinterpret_cast<const uint8_t *>(a)[12] == 127);
}

}  // namespace

void parse_diag(const char *buf, size_t len, std::vector<TcpState> *out, bool *done)
{
    *done = false;
    int left = (int)len;
    for (const nlmsghdr *h = reinterpret_cast<const nlmsghdr *>(buf); NLMSG_OK(h, left); h = NLMSG_NEXT(h, left)) {
        if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR) {
            *done = true;
            return;
        }
        if (h->nlmsg_type != SOCK_DIAG_BY_FAMILY || h->nlmsg_len < NLMSG_LENGTH(sizeof(inet_diag_msg)))
            continue;
        const inet_diag_msg *m = static_cast<const inet_diag_msg *>(NLMSG_DATA(h));
        if (m->idiag_state != kEstablished || loopback(m->idiag_family, m->id.idiag_dst))
            continue;
        TcpState t;
        t.peer = address(m->idiag_family, m->id.idiag_dst, m->id.idiag_dport);
        bool info = false;
        int alen = (int)(h->nlmsg_len - NLMSG_LENGTH(sizeof(inet_diag_msg)));
        for (const rtattr *a = reinterpret_cast<const rtattr *>(m + 1); RTA_OK(a, alen); a = RTA_NEXT(a, alen)) {
            if (a->rta_type != INET_DIAG_INFO)
                continue;
            /* an older kernel's tcp_info is a prefix of this one */
            tcp_info ti;
            std::memset(&ti, 0, sizeof ti);
            const size_t n = RTA_PAYLOAD(a) < sizeof ti ? RTA_PAYLOAD(a) : sizeof ti;
            std::memcpy(&ti, RTA_DATA(a), n);
            t.bytes_acked = ti.tcpi_bytes_acked;
            t.rtt_us = ti.tcpi_rtt;
            t.min_rtt_us = ti.tcpi_min_rtt;
            t.unacked = ti.tcpi_unacked;
            t.mss = ti.tcpi_snd_mss;
            t.total_retrans = ti.tcpi_total_retrans;
            t.notsent = ti.tcpi_notsent_bytes;
            t.delivery_rate = ti.tcpi_delivery_rate;
            t.busy_us = ti.tcpi_busy_time;
            t.rwnd_limited_us = ti.tcpi_rwnd_limited;
            info = true;
        }
        if (!info)
            continue;
        /* one connection: its local port with the peer */
        t.peer += "/" + std::to_string(ntohs(m->id.idiag_sport));
        out->push_back(t);
    }
}

LinkProbe::~LinkProbe()
{
    if (fd_ >= 0)
        ::close(fd_);
}

bool LinkProbe::read(TcpState *out)
{
    if (failed_)
        return false;
    if (fd_ < 0) {
        fd_ = ::socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_SOCK_DIAG);
        if (fd_ < 0) {
            failed_ = true;
            log_warn("upload: the TCP connection to the display cannot be read: %s", std::strerror(errno));
            return false;
        }
    }
    std::vector<TcpState> all;
    for (int family : {AF_INET, AF_INET6}) {
        struct {
            nlmsghdr nlh;
            inet_diag_req_v2 r;
        } req;
        std::memset(&req, 0, sizeof req);
        req.nlh.nlmsg_len = sizeof req;
        req.nlh.nlmsg_type = SOCK_DIAG_BY_FAMILY;
        req.nlh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
        req.r.sdiag_family = (uint8_t)family;
        req.r.sdiag_protocol = IPPROTO_TCP;
        req.r.idiag_states = 1u << kEstablished;
        req.r.idiag_ext = 1u << (INET_DIAG_INFO - 1);
        if (::send(fd_, &req, sizeof req, 0) != (ssize_t)sizeof req)
            return false;
        alignas(nlmsghdr) char buf[32768];
        bool done = false;
        while (!done) {
            const ssize_t n = ::recv(fd_, buf, sizeof buf, 0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return false;
            parse_diag(buf, (size_t)n, &all, &done);
        }
    }
    return take(all, out);
}

bool LinkProbe::take(const std::vector<TcpState> &all, TcpState *out)
{
    const TcpState *mine = nullptr;
    std::map<std::string, uint64_t> acked;
    for (const TcpState &t : all) {
        acked[t.peer] = t.bytes_acked;
        const auto it = acked_.find(t.peer);
        if (it != acked_.end() && t.bytes_acked > it->second)
            grew_[t.peer] += t.bytes_acked - it->second;
        if (t.peer == locked_)
            mine = &t;
    }
    acked_.swap(acked);
    if (!locked_.empty() && !mine) {
        log_info("upload: the TCP connection to %s is gone", locked_.c_str());
        locked_.clear();
    }
    if (!mine)
        return false;
    *out = *mine;
    const size_t slash = out->peer.rfind('/');
    if (slash != std::string::npos)
        out->peer.resize(slash);
    return true;
}

void LinkProbe::second(uint64_t written)
{
    std::string best;
    uint64_t most = 0;
    for (const auto &kv : grew_)
        if (kv.second > most) {
            most = kv.second;
            best = kv.first;
        }
    grew_.clear();
    if (!written || most < written / 2 || best == locked_)
        return;
    locked_ = best;
    log_info("upload: the writes go over the TCP connection to %s", locked_.c_str());
}

}  // namespace crs
