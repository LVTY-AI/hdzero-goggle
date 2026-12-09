#pragma once
#include <stddef.h>
#include <stdint.h>

class UsageEnvironment;

struct RtspSourceCallbacks {
    // One H.264 NAL unit (no start code). SPS/PPS from the SDP are delivered
    // through here before the first frame (rtp_ts 0, marker false).
    // rtp_ts = RTP timestamp (90 kHz) of the NAL; marker = RTP marker bit of
    // the packet that completed it. RTP timestamps are used instead of
    // live555 presentation times, which jump when the first RTCP SR arrives.
    void (*on_nal)(void *ctx, const uint8_t *nal, size_t len, uint32_t rtp_ts, bool marker);
    // The session failed or ended (error response, connection refused, BYE,
    // source closure, stall). Called at most once per RtspSource; the owner
    // is expected to RtspSource::close() it.
    void (*on_lost)(void *ctx);
    void *ctx;
};

class RTSPClient;
class RtspClientImpl;
class FrameSink;
class MediaSession;
class MediaSubsession;
typedef void *TaskToken;

// Pulls one H.264 video subsession over RTSP (RTP over TCP) on the live555
// scheduler of env. Single-threaded.
class RtspSource {
public:
    // Starts DESCRIBE -> SETUP -> PLAY. Returns NULL only if the client could
    // not be created (on_lost is not called in that case). on_lost is always
    // delivered from a later scheduler task, never from inside open().
    static RtspSource *open(UsageEnvironment &env, const char *url, RtspSourceCallbacks cb);
    // Stops callbacks immediately and tears the session down from a scheduler
    // task, so it is safe to call from inside any callback. NULL is ignored.
    static void close(RtspSource *s);

private:
    RtspSource(UsageEnvironment &env, RtspSourceCallbacks cb);
    ~RtspSource();

    void lost(const char *why);
    void startPlaying();
    void frame(const uint8_t *data, unsigned size, unsigned truncated);

    static void onDescribe(RTSPClient *c, int code, char *result);
    static void onSetup(RTSPClient *c, int code, char *result);
    static void onPlay(RTSPClient *c, int code, char *result);
    static void onBye(void *self);
    static void onSourceClosed(void *self);
    static void onWatchdog(void *self);
    static void onNotifyLost(void *self);
    static void onDestroy(void *self);

    friend class RtspClientImpl;
    friend class FrameSink;

    UsageEnvironment &env_;
    RtspSourceCallbacks cb_;
    RtspClientImpl *client_ = nullptr;
    MediaSession *session_ = nullptr;
    MediaSubsession *video_ = nullptr;
    FrameSink *sink_ = nullptr;
    bool closing_ = false;
    bool lost_ = false;
    bool activity_ = false;
    int idle_s_ = 0;
    TaskToken watchdog_ = nullptr;
    TaskToken notify_ = nullptr;
};
