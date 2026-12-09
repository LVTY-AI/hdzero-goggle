#include "rtsp_source.hh"

#include <stdio.h>
#include <string.h>

#include <BasicUsageEnvironment.hh>
#include <liveMedia.hh>

// No frame for this long after open (or since the last frame) = session lost.
// Covers a peer that accepts the connection but never answers, and a TCP
// connection that dies without the RTP source noticing.
#define RTSP_STALL_S 10
#define RTSP_SINK_BUFFER (2 * 1024 * 1024)

class RtspClientImpl : public RTSPClient {
public:
    static RtspClientImpl *createNew(UsageEnvironment &env, const char *url, RtspSource *owner) {
        return new RtspClientImpl(env, url, owner);
    }
    RtspSource *owner;

private:
    RtspClientImpl(UsageEnvironment &env, const char *url, RtspSource *o)
        : RTSPClient(env, url, 0, "hdzero-portal", 0, -1), owner(o) {}
};

class FrameSink : public MediaSink {
public:
    static FrameSink *createNew(UsageEnvironment &env, RtspSource *owner) { return new FrameSink(env, owner); }

private:
    FrameSink(UsageEnvironment &env, RtspSource *o) : MediaSink(env), owner_(o) { buf_ = new uint8_t[RTSP_SINK_BUFFER]; }
    virtual ~FrameSink() { delete[] buf_; }

    static void afterGettingFrame(void *self, unsigned size, unsigned truncated, struct timeval, unsigned) {
        FrameSink *s = (FrameSink *)self;
        s->owner_->frame(s->buf_, size, truncated);
        // Owner may have stopped us (close() suppresses further delivery).
        if (!s->owner_->closing_ && !s->owner_->lost_)
            s->continuePlaying();
    }

    virtual Boolean continuePlaying() {
        if (fSource == NULL)
            return False;
        fSource->getNextFrame(buf_, RTSP_SINK_BUFFER, afterGettingFrame, this, onSourceClosure, this);
        return True;
    }

    RtspSource *owner_;
    uint8_t *buf_;
};

// RTPSource::curPacketRTPTimestamp() is private (friend MediaSubsession only),
// but the field behind it is protected. A pointer-to-member formed in a
// derived class's scope reads it from any RTPSource without subclassing the
// whole MediaSession/MediaSubsession/H264VideoRTPSource chain. Never instantiated.
struct RtpTimestampOf : RTPSource {
    static uint32_t get(RTPSource *s) { return s->*(&RtpTimestampOf::fCurPacketRTPTimestamp); }
};

RtspSource::RtspSource(UsageEnvironment &env, RtspSourceCallbacks cb) : env_(env), cb_(cb) {}

RtspSource *RtspSource::open(UsageEnvironment &env, const char *url, RtspSourceCallbacks cb) {
    RtspSource *s = new RtspSource(env, cb);
    s->client_ = RtspClientImpl::createNew(env, url, s);
    if (s->client_ == NULL) {
        printf("rtsp: cannot create client for %s: %s\n", url, env.getResultMsg());
        delete s;
        return NULL;
    }
    printf("rtsp: opening %s\n", url);
    s->watchdog_ = env.taskScheduler().scheduleDelayedTask(1000000, onWatchdog, s);
    s->client_->sendDescribeCommand(onDescribe);
    return s;
}

void RtspSource::close(RtspSource *s) {
    if (s == NULL || s->closing_)
        return;
    s->closing_ = true;
    s->env_.taskScheduler().unscheduleDelayedTask(s->watchdog_);
    s->env_.taskScheduler().unscheduleDelayedTask(s->notify_);
    s->env_.taskScheduler().scheduleDelayedTask(0, onDestroy, s);
}

void RtspSource::onDestroy(void *self) {
    delete (RtspSource *)self;
}

RtspSource::~RtspSource() {
    env_.taskScheduler().unscheduleDelayedTask(watchdog_);
    env_.taskScheduler().unscheduleDelayedTask(notify_);
    if (sink_ != NULL) {
        sink_->stopPlaying();
        Medium::close(sink_);
        sink_ = NULL;
    }
    if (video_ != NULL && video_->rtcpInstance() != NULL)
        video_->rtcpInstance()->setByeHandler(NULL, NULL);
    if (client_ != NULL) {
        if (session_ != NULL && video_ != NULL && video_->sessionId() != NULL)
            client_->sendTeardownCommand(*session_, NULL);
        Medium::close(client_);
        client_ = NULL;
    }
    Medium::close(session_);
    session_ = NULL;
    printf("rtsp: closed\n");
}

// on_lost is delivered from a scheduler task, never synchronously: a refused
// loopback connect makes live555 call onDescribe from inside open(), before
// the owner has the RtspSource pointer.
void RtspSource::lost(const char *why) {
    if (lost_ || closing_)
        return;
    lost_ = true;
    printf("rtsp: lost (%s)\n", why);
    notify_ = env_.taskScheduler().scheduleDelayedTask(0, onNotifyLost, this);
}

void RtspSource::onNotifyLost(void *self) {
    RtspSource *s = (RtspSource *)self;
    s->notify_ = NULL;
    if (!s->closing_ && s->cb_.on_lost != NULL)
        s->cb_.on_lost(s->cb_.ctx);
}

static RtspSource *owner_of(RTSPClient *c) {
    return ((RtspClientImpl *)c)->owner;
}

void RtspSource::onDescribe(RTSPClient *c, int code, char *result) {
    RtspSource *s = owner_of(c);
    if (s->closing_ || s->lost_) {
        delete[] result;
        return;
    }
    if (code != 0) {
        printf("rtsp: DESCRIBE failed: %d %s\n", code, result ? result : "");
        delete[] result;
        s->lost("describe");
        return;
    }
    s->session_ = MediaSession::createNew(s->env_, result);
    delete[] result;
    if (s->session_ == NULL) {
        printf("rtsp: bad SDP: %s\n", s->env_.getResultMsg());
        s->lost("sdp");
        return;
    }

    MediaSubsessionIterator it(*s->session_);
    MediaSubsession *sub;
    while ((sub = it.next()) != NULL) {
        if (strcmp(sub->mediumName(), "video") == 0 && strcmp(sub->codecName(), "H264") == 0)
            break;
    }
    if (sub == NULL) {
        printf("rtsp: no H264 video subsession\n");
        s->lost("no h264");
        return;
    }
    if (!sub->initiate()) {
        printf("rtsp: subsession initiate failed: %s\n", s->env_.getResultMsg());
        s->lost("initiate");
        return;
    }
    s->video_ = sub;
    c->sendSetupCommand(*sub, onSetup, False, True /* streamUsingTCP */);
}

void RtspSource::onSetup(RTSPClient *c, int code, char *result) {
    RtspSource *s = owner_of(c);
    delete[] result;
    if (s->closing_ || s->lost_)
        return;
    if (code != 0) {
        printf("rtsp: SETUP failed: %d\n", code);
        s->lost("setup");
        return;
    }
    s->startPlaying();
    if (s->closing_ || s->lost_)
        return;
    c->sendPlayCommand(*s->session_, onPlay);
}

void RtspSource::onPlay(RTSPClient *c, int code, char *result) {
    RtspSource *s = owner_of(c);
    delete[] result;
    if (s->closing_ || s->lost_)
        return;
    if (code != 0) {
        printf("rtsp: PLAY failed: %d\n", code);
        s->lost("play");
        return;
    }
    printf("rtsp: playing\n");
}

void RtspSource::startPlaying() {
    // Parameter sets from the SDP first, so the owner can build the init
    // segment before the first frame arrives.
    const char *sprop = video_->fmtp_spropparametersets();
    if (sprop != NULL && sprop[0] != '\0') {
        unsigned n = 0;
        SPropRecord *recs = parseSPropParameterSets(sprop, n);
        for (unsigned i = 0; i < n && !closing_ && !lost_; i++)
            if (recs[i].sPropLength > 0 && cb_.on_nal != NULL)
                cb_.on_nal(cb_.ctx, recs[i].sPropBytes, recs[i].sPropLength, 0, false);
        delete[] recs;
        if (closing_ || lost_)
            return;
    }

    sink_ = FrameSink::createNew(env_, this);
    if (video_->rtcpInstance() != NULL)
        video_->rtcpInstance()->setByeHandler(onBye, this);
    if (!sink_->startPlaying(*video_->readSource(), onSourceClosed, this)) {
        printf("rtsp: sink start failed: %s\n", env_.getResultMsg());
        lost("sink");
    }
}

void RtspSource::frame(const uint8_t *data, unsigned size, unsigned truncated) {
    if (closing_ || lost_)
        return;
    activity_ = true;
    if (truncated > 0) {
        printf("rtsp: dropped truncated NAL (%u bytes over)\n", truncated);
        return;
    }
    if (size == 0 || cb_.on_nal == NULL)
        return;
    RTPSource *rtp = video_->rtpSource();
    if (rtp == NULL)
        return;
    cb_.on_nal(cb_.ctx, data, size, RtpTimestampOf::get(rtp), rtp->curPacketMarkerBit());
}

void RtspSource::onBye(void *self) {
    ((RtspSource *)self)->lost("BYE");
}

void RtspSource::onSourceClosed(void *self) {
    ((RtspSource *)self)->lost("source closed");
}

void RtspSource::onWatchdog(void *self) {
    RtspSource *s = (RtspSource *)self;
    s->watchdog_ = NULL;
    if (s->closing_ || s->lost_)
        return;
    s->idle_s_ = s->activity_ ? 0 : s->idle_s_ + 1;
    s->activity_ = false;
    if (s->idle_s_ >= RTSP_STALL_S) {
        s->lost("stalled");
        return;
    }
    s->watchdog_ = s->env_.taskScheduler().scheduleDelayedTask(1000000, onWatchdog, s);
}
