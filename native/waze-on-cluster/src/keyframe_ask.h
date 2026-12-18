// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Asking the phone for a keyframe while the cluster map's picture is lost
 * (PATCH.md "Keyframe cadence").
 *
 * The phone sends SPS, PPS and an IDR only when its stream starts. A render
 * that missed the start, or whose decoder gave up its sequence, decodes
 * nothing until the phone sends another: the stream is lost
 * (StreamHealth::lost), or the keyframe wait's stall (keyframe_wait.h) has
 * reached StreamHealth::kLostMs. While that lasts and CarPlay's cluster
 * stream is connected (AltScreen), the render
 * asks carplay to request one from the phone: libwocpatch.so in carplay
 * watches the request file's folder and calls Cinemo's ForceKeyframe with
 * the cluster display's uuid.
 *
 * Each request costs the phone about a second of heavy frames, so they are
 * spaced: the first at once, the next 2, 4 and 8 s after the one before,
 * then one every 15 s while the picture stays lost, never two within
 * kMinGapMs (across episodes too). From kShowUiAfterMs into an episode a
 * request also sends the cluster display's ShowUI again (the URL carplay
 * gave it), at most kShowUiMax times an episode, kShowUiGapMs apart. Nothing
 * is asked while a picture decodes or the stream is not CarPlay's; the
 * episode ends there. Not thread-safe. */
#ifndef WOC_KEYFRAME_ASK_H
#define WOC_KEYFRAME_ASK_H

#include <stdint.h>
#include <string>

namespace woc {

class KeyframeAsk {
public:
    enum Ask { None, Keyframe, ShowUi };
    static const int64_t kSteadyMs = 15000;
    static const int64_t kMinGapMs = 2000;
    static const int64_t kShowUiAfterMs = 20000;
    static const int64_t kShowUiGapMs = 60000;
    static const unsigned kShowUiMax = 2;

    /* Sampled about once a second: whether the picture is lost, whether
     * CarPlay's cluster stream is connected, and when the last frame
     * decoded (-1: none; the same clock as now_ms). What to ask now; *line,
     * when not empty, is a line to log (an episode's first request, a
     * ShowUI, the episode's end after a request). */
    Ask sample(int64_t now_ms, bool lost, bool carplay, int64_t last_frame_ms, std::string *line);
    /* Requests made this episode; 0 outside one. */
    unsigned asks() const { return episode_ ? asks_ : 0; }

    /* The request's text: "<kind> <seq>\n", kind "keyframe" or "showui". */
    static std::string request_text(Ask a, uint64_t seq);

private:
    bool episode_ = false;
    int64_t start_ms_ = 0, next_ms_ = 0, last_ms_ = -1, showui_ms_ = -1;
    unsigned asks_ = 0, showuis_ = 0;
};

/* Writes text to path whole (a temporary file beside it, mode 0644,
 * renamed over it), making path's folder (0755) when it is missing. false
 * with *err when it cannot. */
bool write_request(const std::string &path, const std::string &text, std::string *err);

}  // namespace woc

#endif
