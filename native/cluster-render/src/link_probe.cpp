/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#include "link_probe.h"

#include "log.h"

namespace crs {

bool LinkProbe::take(const std::vector<TcpRow> &rows, TcpRow *out)
{
    const TcpRow *mine = nullptr;
    for (const TcpRow &r : rows) {
        held_[r.key] += r.queue;
        peers_[r.key] = r.peer;
        if (r.key == locked_)
            mine = &r;
    }
    if (!locked_.empty() && !mine) {
        log_info("upload: the TCP connection to %s is gone", peer_.c_str());
        locked_.clear();
        peer_.clear();
    }
    if (!mine)
        return false;
    *out = *mine;
    return true;
}

void LinkProbe::second(uint64_t written)
{
    std::string best;
    uint64_t most = 0;
    for (const auto &kv : held_)
        if (kv.second > most) {
            most = kv.second;
            best = kv.first;
        }
    const std::string peer = best.empty() ? "" : peers_[best];
    held_.clear();
    peers_.clear();
    if (written < kMinWritten || best.empty() || !locked_.empty())
        return;
    locked_ = best;
    peer_ = peer;
    log_info("upload: the writes go over the TCP connection to %s", peer_.c_str());
}

}  // namespace crs
