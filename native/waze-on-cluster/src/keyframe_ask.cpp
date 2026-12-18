// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "keyframe_ask.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace woc {

namespace {

/* The wait after the first, second and third request; kSteadyMs after
 * those. */
const int64_t kBackoffMs[] = {2000, 4000, 8000};

}  // namespace

KeyframeAsk::Ask KeyframeAsk::sample(int64_t now_ms, bool lost, bool carplay, int64_t last_frame_ms, std::string *line)
{
    line->clear();
    if (!lost || !carplay) {
        if (episode_ && asks_) {
            char l[160];
            std::snprintf(l, sizeof l, "waze: %s %lld s after the first of %u keyframe requests",
                          last_frame_ms >= start_ms_ ? "the picture is back"
                          : !carplay              ? "CarPlay's cluster stream ended"
                                                  : "the stream stopped arriving",
                          (long long)((now_ms - start_ms_) / 1000), asks_);
            *line = l;
        }
        episode_ = false;
        return None;
    }
    if (!episode_) {
        episode_ = true;
        start_ms_ = next_ms_ = now_ms;
        asks_ = showuis_ = 0;
        showui_ms_ = -1;
    }
    if (now_ms < next_ms_ || (last_ms_ >= 0 && now_ms - last_ms_ < kMinGapMs))
        return None;
    Ask a = Keyframe;
    if (now_ms - start_ms_ >= kShowUiAfterMs && showuis_ < kShowUiMax &&
        (showui_ms_ < 0 || now_ms - showui_ms_ >= kShowUiGapMs)) {
        a = ShowUi;
        showuis_++;
        showui_ms_ = now_ms;
    }
    next_ms_ = now_ms + (asks_ < sizeof kBackoffMs / sizeof kBackoffMs[0] ? kBackoffMs[asks_] : kSteadyMs);
    asks_++;
    last_ms_ = now_ms;
    if (asks_ == 1)
        *line = "waze: the picture is lost on CarPlay's cluster stream: asking the phone for a keyframe";
    else if (a == ShowUi)
        *line = "waze: no picture " + std::to_string((now_ms - start_ms_) / 1000) + " s after " +
                std::to_string(asks_ - 1) + " keyframe requests: the cluster display's ShowUI sent again";
    return a;
}

std::string KeyframeAsk::request_text(Ask a, uint64_t seq)
{
    return std::string(a == ShowUi ? "showui " : "keyframe ") + std::to_string((unsigned long long)seq) + "\n";
}

bool write_request(const std::string &path, const std::string &text, std::string *err)
{
    const std::string::size_type slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) {
        *err = path + ": not an absolute path in a folder";
        return false;
    }
    const std::string dir = path.substr(0, slash), tmp = path + ".tmp";
    /* carplay's user reads the request: the folder 0755 whatever the umask */
    if (mkdir(dir.c_str(), 0755) == 0 ? chmod(dir.c_str(), 0755) != 0 : errno != EEXIST) {
        *err = dir + ": " + std::strerror(errno);
        return false;
    }
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) {
        *err = tmp + ": " + std::strerror(errno);
        return false;
    }
    const bool wrote = fchmod(fd, 0644) == 0 && write(fd, text.data(), text.size()) == (ssize_t)text.size();
    const int werr = errno;
    if (close(fd) != 0 || !wrote) {
        *err = tmp + ": " + std::strerror(wrote ? errno : werr);
        unlink(tmp.c_str());
        return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        *err = path + ": " + std::strerror(errno);
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

}  // namespace woc
