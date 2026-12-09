// #define LOG_NDEBUG 0
#define LOG_TAG "record"
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <log/dvr_trace.h>
#include <log/record_control.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/msg.h>
#include <sys/stat.h>
#include <unistd.h>
#include <minIni.h>

#include "avshare.h"
#include "confparser.h"
#include "disk.h"
#include "ffpack.h"
#include "gogglemsg.h"
#include "jpegenc.h"
#include "log.h"
#include "record.h"
#include "rolling.h"
#include "version.h"
#include "vi2venc_live.h"

void show_version(int argc, char *argv[]) {
    if ((argc > 1) && (strcmp(argv[1], "-v") == 0)) {
        printf("version: %s(%s, %s)\n", VERSION_FULL, __DATE__, __TIME__);
        exit(0);
    }
}

uint32_t get_tickCount(void) {
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/******************************************************************************
 * funciton : signal handler
 ******************************************************************************/
void signal_pipe(int sig) {
    LOGE("signal sigpipe\n");

    return;
}

void signal_segv(int sig) {
    LOGE("signal sigsegv\n");

    abort();
}

void dump_bytes(uint8_t *data, int len) {
#define BYTES_perLINE 16
    int nLines = (len / BYTES_perLINE) + ((len & ~BYTES_perLINE) > 0);
    int i;

    LOGD("addr=%p len=%d lines=%d", data, len, nLines);
    for (i = 0; i < nLines; i++) {
        if (len >= BYTES_perLINE) {
            LOGD("%04x: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
                 i * BYTES_perLINE,
                 data[0], data[1], data[2], data[3], data[4], data[5], data[6], data[7],
                 data[8], data[9], data[10], data[11], data[12], data[13], data[14], data[15]);
            data += BYTES_perLINE;
            len -= BYTES_perLINE;
        } else {
            uint8_t dataLine[BYTES_perLINE];
            memset(dataLine, 0xFF, BYTES_perLINE);
            memcpy(dataLine, data, len);
            data = dataLine;
            LOGD("%04x: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
                 i * BYTES_perLINE,
                 data[0], data[1], data[2], data[3], data[4], data[5], data[6], data[7],
                 data[8], data[9], data[10], data[11], data[12], data[13], data[14], data[15]);
            break;
        }
    }
}
/******************************************************************************
 * funciton : lock file
 ******************************************************************************/
int lockfile(int fd) {
    struct flock fl;

    fl.l_type = F_WRLCK;
    fl.l_start = 0;
    fl.l_whence = SEEK_SET;
    fl.l_len = 0;
    return (fcntl(fd, F_SETLK, &fl));
}

/******************************************************************************
 * funciton : check if application is already running
 ******************************************************************************/
int already_running(void) {
    int fd;
    char buf[16];

    fd = open(LOCKFILE, O_RDWR | O_CREAT, LOCKMODE);
    if (fd < 0) {
        LOGE("can't open %s: %s", LOCKFILE, strerror(errno));
        exit(1);
    }
    if (lockfile(fd) < 0) {
        if (errno == EACCES || errno == EAGAIN) {

            close(fd);
            return (1);
        }
        LOGE("can't lock %s: %s", LOCKFILE, strerror(errno));
        exit(1);
    }
    ftruncate(fd, 0);
    snprintf(buf, sizeof(buf), "%ld", (long)getpid());
    write(fd, buf, strlen(buf) + 1);
    return (0);
}

void record_dumpParams(RecordParams_t *params) {
    LOGD("record params");
    LOGD("disk: %s", params->diskPath);
    LOGD("path: %s", params->packPath);
    LOGD("type: %s", params->packType);
    LOGD("size: %llu MB", params->packSize / (1024 * 1024));
    LOGD("full: %d MB", params->minDiskSize);
    LOGD("duration: %d minutes", params->packDuration / (60 * 1000));
    LOGD("audio   : %s", params->enableAudio ? "yes" : "no");
    LOGD("rolling : %s", params->rolling ? "yes" : "no");
    const char *naming = params->fileNaming == NAMING_DATE ? "Date" :
                         params->fileNaming == NAMING_ELRS ? "ELRS" : "Contiguous";
    LOGD("naming  : %s", naming);
}

void record_dumpVeParams(VencParams_t *params) {
    LOGD("venc params");
    LOGD("codec : %s", (params->codecType == PT_H264) ? "H.264" : "H.265");
    LOGD("width : %d", params->width);
    LOGD("height: %d", params->height);
    LOGD("fps   : %d", params->fps);
    LOGD("bps   : %d", params->bps);
    LOGD("rc    : %s", vi2venc_getRcModeName(params->rcMode));
    LOGD("profile: %s", vi2venc_getProfileName(params->veAttr.mAttrH264.mProfile, (params->codecType == PT_H265)));
}

void record_dumpViParams(ViParams_t *params) {
    LOGD("vi params");
    LOGD("width : %d", params->width);
    LOGD("height: %d", params->height);
    LOGD("fps   : %d", params->fps);
}

void record_dumpAeParams(AencParams_t *params) {
    LOGD("aenc params");
    LOGD("codec : %s", (params->codecType == PT_AAC) ? "AAC" : "MP3");
    LOGD("bps   : %d", params->bitRate);
}

void record_dumpAiParams(AiParams_t *params) {
    LOGD("ai params");
    LOGD("audio device: %d", params->aiDev);
    LOGD("sample rate : %d", params->sampleRate);
    LOGD("channels    : %d", params->channels);
    LOGD("sample bits : %d", params->bitsPerSample);
}

void record_saveStatus(RecordContext_t *recCtx, RecordStatus_e recStatus) {
    int fd;
    char buf[16];

    if (recStatus == REC_statusSave) {
        if (recCtx->status == recCtx->statusSaved) {
            return;
        }
    } else if (recStatus == recCtx->status) {
        return;
    }
    recCtx->status = recStatus;

    fd = open(REC_dataFILE, O_RDWR | O_CREAT, LOCKMODE);
    if (fd < 0) {
        LOGE("can't open %s: %s", REC_dataFILE, strerror(errno));
    }
    if (lockfile(fd) < 0) {
        if (errno == EACCES || errno == EAGAIN) {

            close(fd);
            return;
        }
        LOGE("can't lock %s: %s", REC_dataFILE, strerror(errno));
    }
    ftruncate(fd, 0);
    snprintf(buf, sizeof(buf), "%d", recCtx->status);
    write(fd, buf, strlen(buf) + 1);
    close(fd);

    recCtx->statusSaved = recCtx->status;
}

int record_takePicture(RecordContext_t *recCtx, char *sFile) {
    int ret = SUCCESS;

    LOGD("start");

    JpegEncConfig_t jencCfg;
    JpegEncIO_t jencIO;

    memset(&jencCfg, 0, sizeof(jencCfg));
    memset(&jencIO, 0, sizeof(jencIO));

    jencIO.cbOnFrame = NULL;
    jencIO.ctxOnFrame = NULL;
    jencIO.viDev = recCtx->vv->viDev;
    jencIO.viChn = recCtx->vv->viChn + 1;
    jencIO.sFile = sFile;
    jencIO.bThumb = true;

    jencCfg.width = VI_WIDTH;
    jencCfg.height = VI_HEIGHT;
    jencCfg.quality = 60;
    jencCfg.thumbnailWidth = VE_thumbWIDTH;
    jencCfg.thumbnailHeight = VE_thumbHEIGHT;
    jencCfg.thunbnailQuality = VE_thumbQUALITY;

    ret = jpegenc_takePicture(&jencIO, &jencCfg, 500);

    LOGD("done: %x", ret);
    return ret;
}

inline static bool record_shouldStop(RecordContext_t *recCtx) {
    return (recCtx->sdstat.full || !recCtx->sdstat.mounted);
}

inline static int record_stopStatus(RecordContext_t *recCtx) {
    if (!recCtx->sdstat.mounted) {
        return REC_statusDiskUmounted;
    } else if (recCtx->sdstat.full) {
        return REC_statusDiskFull;
    }

    return REC_statusIdle;
}

inline static bool record_isGoing(Vi2Venc_t *vv) {
    return (vv->threadId > 0);
}

inline static bool record_isArecording(RecordContext_t *recCtx) {
    return record_isGoing(recCtx->vv) && recCtx->params.enableAudio;
}

static int record_close_error;
static bool control_paused;
static int control_queue = -1;
static void live_run(RecordContext_t *recCtx);

static void record_closeFile(RecordContext_t *recCtx, const char *reason) {
    char filePath[256] = "";
    snprintf(filePath, sizeof(filePath), "%s", recCtx->ff->ofmtContext->url);
    uint64_t bytes = recCtx->ff->nbTotalSize;

    rec_dbg_log("record_close begin reason=%s file='%s' frames=%u bytes=%llu",
                reason, filePath, recCtx->nbFramesTotal,
                (unsigned long long)bytes);
    if (recCtx->preview) preview_stop(recCtx->preview); // queues the close; never waits
    FFPackCloseResult_t result = ffpack_close(recCtx->ff);
    if (result.flush < 0 || result.trailer < 0 || result.io < 0) record_close_error = EIO;
    recCtx->ff = NULL;
    rec_dbg_log("record_close end reason=%s file='%s' flush=%d trailer=%d io=%d",
                reason, filePath, result.flush, result.trailer, result.io);
}

/* Begin the preview of the clip just opened as sFile. Only queues; the writer
 * opens <base>.preview at the live encoder's next IDR, requested here. Audio
 * follows the main file's AAC parameters. */
static void record_previewStart(RecordContext_t *recCtx, const char *sFile,
                                bool aac, int sampleRate, int channels, int bitsPerSample) {
    if (!recCtx->preview) return;

    VencParams_t live;
    bool started = vi2live_started(recCtx->vvLive);
    if (started) {
        live = recCtx->vvLive->veParams; // what the running encoder really emits
    } else {
        ZeroMemory(&live, sizeof(live));
        conf_loadVencParamsForLive(recCtx->confFile, &live);
    }
    if (live.codecType != PT_H264) {
        rec_dbg_log("preview skipped: live encoder is not H.264");
        return;
    }

    preview_info_t info = {
        .width = live.width,
        .height = live.height,
        .fps = live.fps,
        .audio = aac,
        .sample_rate = sampleRate,
        .channels = channels,
        .bits_per_sample = bitsPerSample,
    };
    preview_start(recCtx->preview, sFile, &info);
    if (started) vi2venc_requestIFrame(recCtx->vvLive);
}

void record_stop(RecordContext_t *recCtx) {
    bool hadRecording = recCtx->ff != NULL;
    if (hadRecording) {
        rec_dbg_log("record_stop begin packType='%s'", recCtx->params.packType);
    }

    if (recCtx->params.enableAudio) {
        bool aoplay = ai2ao_playing(recCtx->ao);
        ai2aenc_stop(recCtx->aa, !aoplay);
    }

    vi2venc_stop(recCtx->vv, !record_isGoing(recCtx->vvLive));

    pthread_mutex_lock(&recCtx->mutex);
    if (recCtx->ff != NULL) {
        record_closeFile(recCtx, "stop");
    }
    recCtx->stateGoing = REC_statStop;
    pthread_mutex_unlock(&recCtx->mutex);

    int stopStatus = record_stopStatus(recCtx);
    record_saveStatus(recCtx, stopStatus);
    remove(NOW_RECORDING_FILE);
    if (hadRecording) {
        rec_dbg_log("record_stop end status=%d", stopStatus);
    }
}

int record_start(RecordContext_t *recCtx) {
    if (recCtx->ff != NULL) {
        LOGD("recording ...");
        return 0;
    }

    if (record_shouldStop(recCtx)) {
        // LOGD("sdcard error ...");
        return 0;
    }

    int ret;
    VencSpspps_t veHeader = {NULL, 0};
    int nbFileIndex = recCtx->nbFileIndex;

    ViParams_t viParams;
    VencParams_t veParams;
    AiParams_t aiParams;
    AencParams_t aeParams;

    ZeroMemory(&viParams, sizeof(viParams));
    ZeroMemory(&veParams, sizeof(veParams));
    ZeroMemory(&aiParams, sizeof(aiParams));
    ZeroMemory(&aeParams, sizeof(aeParams));

    conf_loadViParams(recCtx->confFile, &viParams);
    conf_loadVencParams(recCtx->confFile, &veParams);

    if (recCtx->params.enableAudio) {
        conf_loadAiParams(recCtx->confFile, &aiParams);
        conf_loadAencParams(recCtx->confFile, &aeParams);
    }

    if (veParams.maxKeyItl == 0) {
        veParams.maxKeyItl = veParams.fps;
    }
    veParams.picFormat = MM_PIXEL_FORMAT_YVU_SEMIPLANAR_420;

    // A thumbnail from the previous recording may still hold its VI/VENC
    // channel (stop -> start while it runs): give it a bounded moment, then
    // start the main encoder regardless -- never fail the recording over it.
    if (jpegenc_busy()) {
        int waitedMs = 0;
        while (jpegenc_busy() && waitedMs < 2000) {
            usleep(10 * 1000);
            waitedMs += 10;
        }
        if (jpegenc_busy()) {
            LOGW("thumbnail still busy after %d ms, starting main encoder anyway", waitedMs);
            rec_dbg_log("record_start: thumbnail still busy after %d ms, continuing", waitedMs);
        }
    }

    ret = vi2venc_prepare(recCtx->vv, &viParams, &veParams, NULL);
    if (ret != 0) {
        goto failed;
    }

    if (recCtx->params.enableAudio) {
        ret = ai2aenc_prepare(recCtx->aa, &aiParams, &aeParams);
        if (ret != 0) {
            goto failed;
        }
    }

    ret = vi2venc_getSpsPpsInfo(recCtx->vv, &veHeader, true);
    if (ret == SUCCESS) {
        // LOGD("dump spspps");
        // dump_bytes(veHeader.pBuffer, veHeader.nLength);
    } else {
        LOGE("get sps failed: %x", ret);
    }

    char dateString[16];
    char sFile[256];
    switch (recCtx->params.fileNaming) {
    case NAMING_CONTIGUOUS:
    case NAMING_ELRS:
        if (recCtx->params.fileNaming == NAMING_ELRS && recCtx->params.label[0]) {
            REC_labelPathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, recCtx->params.label, recCtx->params.packType);
        } else {
            REC_filePathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, recCtx->params.packType);
        }
        break;
    case NAMING_DATE: {
        const time_t t = time(0);
        const struct tm *date = localtime(&t);
        snprintf(dateString, sizeof(dateString), "%04d%02d%02d-%02d%02d%02d", date->tm_year + 1900, date->tm_mon + 1, date->tm_mday, date->tm_hour, date->tm_min, date->tm_sec);
        snprintf(sFile, sizeof(sFile), "%s%s.%s", recCtx->params.packPath, dateString, recCtx->params.packType);
        break;
    }
    }

    rec_dbg_log("record_start file='%s' packType='%s' conf='%s'",
                sFile, recCtx->params.packType, recCtx->confFile);

    FFPack_t *ff = ffpack_openFile(sFile, NULL);
    if (ff == NULL) {
        LOGE("open failed");
        ret = -1;
        record_saveStatus(recCtx, REC_statusFileError);
        goto failed;
    }
    recCtx->ff = ff;

    FFStreamParameters_t streamParam;
    ZeroMemory(&streamParam, sizeof(streamParam));
    streamParam.mediaType = AVMEDIA_TYPE_VIDEO;
    streamParam.codecId = (PT_H265 == veParams.codecType) ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    streamParam.video.width = veParams.width;   // VE_WIDTH;
    streamParam.video.height = veParams.height; // VE_HEIGHT;
    streamParam.video.fps = veParams.fps;       // VE_FPS;
    streamParam.spsData = veHeader.pBuffer;
    streamParam.spsLen = veHeader.nLength;
    int streamIndex = ffpack_newVideoStream(ff, -1, &streamParam);
    if (streamIndex < 0) {
        LOGE("create video stream failed");
        ret = -2;
        goto failed;
    }
    recCtx->nbVideoStreamIndex = streamIndex;

    if (recCtx->params.enableAudio) {
        ZeroMemory(&streamParam, sizeof(streamParam));
        streamParam.mediaType = AVMEDIA_TYPE_AUDIO;
        streamParam.codecId = (PT_AAC == aeParams.codecType) ? AV_CODEC_ID_AAC : AV_CODEC_ID_MP3;
        streamParam.audio.sample_rate = aiParams.sampleRate;
        streamParam.audio.channels = aiParams.channels;
        streamParam.audio.bits_per_sample = aiParams.bitsPerSample;
        streamIndex = ffpack_newAudioStream(ff, -1, &streamParam);
        if (streamIndex < 0) {
            LOGE("create audio stream failed");
            ret = -3;
            goto failed;
        }
        recCtx->nbAudioStreamIndex = streamIndex;
    }

    recCtx->tickBegin = get_tickCount();
    recCtx->nbFramesTotal = 0;
    recCtx->nbAudioFrames = 0;
    recCtx->ptsBase = 0;
    recCtx->ptsBaseAudio = 0;
    recCtx->ptsBaseDeltaA = 0;
    recCtx->ptsBaseDeltaV = 0;
    recCtx->fpsStatus.tickFps = recCtx->tickBegin;
    recCtx->fpsStatus.nbFrames = 0;

    // Add metadata to the program context
    // Note: ts container does not support date so this will only be visible when
    //       recording to mp4 container format
    {
        const time_t t = time(0);
        const struct tm *date = localtime(&t);
        char localDateString[20];
        char fileName[64];

        strcpy(fileName, strrchr(sFile, '/') + 1);
        av_dict_set(&ff->ofmtContext->metadata, "title", fileName, 0);

        snprintf(localDateString, sizeof(localDateString), "%04d-%02d-%02d %02d:%02d:%02d", date->tm_year + 1900, date->tm_mon + 1, date->tm_mday, date->tm_hour, date->tm_min, date->tm_sec);
        av_dict_set(&ff->ofmtContext->metadata, "date", localDateString, 0);
    }

    ret = ffpack_start(ff);
    if (ret != SUCCESS) {
        goto failed;
    }
    record_previewStart(recCtx, sFile,
                        recCtx->params.enableAudio && PT_AAC == aeParams.codecType,
                        aiParams.sampleRate, aiParams.channels, aiParams.bitsPerSample);

    ret = vi2venc_start(recCtx->vv, NULL);
    if (ret != SUCCESS) {
        goto failed;
    }

    if (recCtx->params.enableAudio) {
        ret = ai2aenc_start(recCtx->aa);
        if (ret != SUCCESS) {
            goto failed;
        }
    }

    recCtx->stateGoing = REC_statRun;
    record_saveStatus(recCtx, REC_statusRun);
    recCtx->nbFileIndex++;

    FILE *recording_file = fopen(NOW_RECORDING_FILE, "w");
    if (recording_file) {
        fprintf(recording_file, "%s", sFile);
        fclose(recording_file);
    }

    switch (recCtx->params.fileNaming) {
    case NAMING_CONTIGUOUS:
    case NAMING_ELRS:
        if (recCtx->params.fileNaming == NAMING_ELRS && recCtx->params.label[0]) {
            REC_labelPathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, recCtx->params.label, REC_packSnapTYPE);
        } else {
            REC_filePathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, REC_packSnapTYPE);
        }
        break;
    case NAMING_DATE:
        snprintf(sFile, sizeof(sFile), "%s%s.%s", recCtx->params.packPath, dateString, REC_packSnapTYPE);
        break;
    }
    // Live encoder before the thumbnail, never during it: both pick a free VI
    // channel by an unserialized search and can collide on the same one. A
    // failed start is only logged; live_run retries it with backoff.
    live_run(recCtx);
    ret = record_takePicture(recCtx, sFile);

    record_dumpViParams(&viParams);
    record_dumpVeParams(&veParams);

    if (recCtx->params.enableAudio) {
        record_dumpAiParams(&aiParams);
        record_dumpAeParams(&aeParams);
    }

    return SUCCESS;

failed:
    LOGE("start failed: %d", ret);
    record_stop(recCtx);
    return ret;
}

bool record_pack(RecordContext_t *recCtx) {
    uint32_t tickNow = get_tickCount();
    uint32_t tickDuration = tickNow - recCtx->tickBegin;

    if (recCtx->stateGo != REC_statRun) {
        return false;
    }
    if (recCtx->stateGoing != REC_statRun) {
        return false;
    }

    bool bPack = (tickDuration >= recCtx->params.packDuration);
    bPack |= (recCtx->ff->nbTotalSize >= recCtx->params.packSize);
    if (!bPack) {
        return false;
    }

    pthread_mutex_lock(&recCtx->mutex);
    record_closeFile(recCtx, "segment_rollover");
    recCtx->nbFramesTotal = 0;
    recCtx->nbAudioFrames = 0;
    recCtx->ptsBase = 0;
    recCtx->ptsBaseAudio = 0;
    recCtx->ptsBaseDeltaA = 0;
    recCtx->ptsBaseDeltaV = 0;
    recCtx->fpsStatus.tickFps = get_tickCount();
    recCtx->fpsStatus.nbFrames = 0;

    VencSpspps_t veHeader = {NULL, 0};
    int nbFileIndex = recCtx->nbFileIndex;
    char dateString[16];
    char sFile[256];
    switch (recCtx->params.fileNaming) {
    case NAMING_CONTIGUOUS:
    case NAMING_ELRS:
        if (recCtx->params.fileNaming == NAMING_ELRS && recCtx->params.label[0]) {
            REC_labelPathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, recCtx->params.label, recCtx->params.packType);
        } else {
            REC_filePathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, recCtx->params.packType);
        }
        break;
    case NAMING_DATE: {
        const time_t t = time(0);
        const struct tm *date = localtime(&t);
        snprintf(dateString, sizeof(dateString), "%04d%02d%02d-%02d%02d%02d", date->tm_year + 1900, date->tm_mon + 1, date->tm_mday, date->tm_hour, date->tm_min, date->tm_sec);
        snprintf(sFile, sizeof(sFile), "%s%s.%s", recCtx->params.packPath, dateString, recCtx->params.packType);
        break;
    }
    }

    FFPack_t *ff = ffpack_openFile(sFile, NULL);
    if (ff == NULL) {
        LOGE("open failed");
        goto failed;
    }
    recCtx->ff = ff;

    vi2venc_getSpsPpsInfo(recCtx->vv, &veHeader, true);
    // LOGD("dump spspps");
    // dump_bytes(veHeader.pBuffer, veHeader.nLength);

    VencParams_t *veParams = &recCtx->vv->veParams;

    FFStreamParameters_t streamParam;
    ZeroMemory(&streamParam, sizeof(streamParam));
    streamParam.mediaType = AVMEDIA_TYPE_VIDEO;
    streamParam.codecId = (PT_H265 == veParams->codecType) ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    streamParam.video.width = veParams->width;   // VE_WIDTH;
    streamParam.video.height = veParams->height; // VE_HEIGHT;
    streamParam.video.fps = veParams->fps;       // VE_FPS;
    streamParam.spsData = veHeader.pBuffer;
    streamParam.spsLen = veHeader.nLength;
    int streamIndex = ffpack_newVideoStream(ff, -1, &streamParam);
    if (streamIndex < 0) {
        LOGE("create video stream failed");
        goto failed;
    }
    recCtx->nbVideoStreamIndex = streamIndex;

    if (recCtx->params.enableAudio) {
        AencAttr_t *aeParams = &recCtx->aa->aeAttr;

        ZeroMemory(&streamParam, sizeof(streamParam));
        streamParam.mediaType = AVMEDIA_TYPE_AUDIO;
        streamParam.codecId = (PT_AAC == aeParams->Type) ? AV_CODEC_ID_AAC : AV_CODEC_ID_MP3;
        streamParam.audio.sample_rate = aeParams->sampleRate;
        streamParam.audio.channels = aeParams->channels;
        streamParam.audio.bits_per_sample = aeParams->bitsPerSample;
        streamIndex = ffpack_newAudioStream(ff, -1, &streamParam);
        if (streamIndex < 0) {
            LOGE("create audio stream failed");
            goto failed;
        }
        recCtx->nbAudioStreamIndex = streamIndex;
    }

    if (ffpack_start(ff) != 0) {
        goto failed;
    }
    if (recCtx->params.enableAudio) {
        AencAttr_t *aeParams = &recCtx->aa->aeAttr;
        record_previewStart(recCtx, sFile, PT_AAC == aeParams->Type,
                            aeParams->sampleRate, aeParams->channels, aeParams->bitsPerSample);
    } else {
        record_previewStart(recCtx, sFile, false, 0, 0, 0);
    }

    recCtx->tickBegin = get_tickCount();
    recCtx->nbFileIndex++;
    vi2venc_requestIFrame(recCtx->vv);

    pthread_mutex_unlock(&recCtx->mutex);

    switch (recCtx->params.fileNaming) {
    case NAMING_CONTIGUOUS:
    case NAMING_ELRS:
        if (recCtx->params.fileNaming == NAMING_ELRS && recCtx->params.label[0]) {
            REC_labelPathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, recCtx->params.label, REC_packSnapTYPE);
        } else {
            REC_filePathGet(sFile, sizeof(sFile), recCtx->params.packPath, REC_packPREFIX, nbFileIndex, REC_packSnapTYPE);
        }
        break;
    case NAMING_DATE:
        snprintf(sFile, sizeof(sFile), "%s%s.%s", recCtx->params.packPath, dateString, REC_packSnapTYPE);
        break;
    }
    live_run(recCtx); // before the thumbnail, as in record_start
    record_takePicture(recCtx, sFile);

    return true;

failed:
    LOGE("create %s failed", sFile);
    remove(sFile);
    if (recCtx->ff != NULL) {
        record_closeFile(recCtx, "segment_start_failed");
    }
    pthread_mutex_unlock(&recCtx->mutex);
    return true;
}

int vv_onFrame(void *vvPtr, uint8_t *frameData, int frameLen, VencFrameType_e frameType, uint64_t pts, void *context) {
    int ret = 0;
    RecordContext_t *recCtx = (RecordContext_t *)context;
    uint64_t pts2 = 0; // nbFrames * 90000;

    pthread_mutex_lock(&recCtx->mutex);

    FFPack_t *ff = (FFPack_t *)recCtx->ff;
    int streamIndex = recCtx->nbVideoStreamIndex;

    if (recCtx->nbFramesTotal == 0) {
        LOGD("first frame (type=%d, len=%d, pts=%llu)", frameType, frameLen, pts);

        if (frameType != FRAME_typeI) {
            pthread_mutex_unlock(&recCtx->mutex);
            vi2venc_requestIFrame(recCtx->vv);
            return 0;
        }
        recCtx->ptsBase = pts;

#if (0)
        VencSpspps_t veHeader = {NULL, 0, false};
        ret = vi2venc_getSpsPpsInfo(recCtx->vv, &veHeader, true);
        if (ret == SUCCESS) {
            LOGD("dump spspps on first frame");
            dump_bytes(veHeader.pBuffer, veHeader.nLength);
            vi2venc_freeSpsPpsInfo(&veHeader);
        }
#endif
    }

    if (recCtx->nbAudioFrames == 0) {
        recCtx->ptsBaseDeltaA = pts - recCtx->ptsBase;
    }

    pts2 = (pts - recCtx->ptsBase + recCtx->ptsBaseDeltaV) / 10; // unit us to 10us
    // LOGD("%llu, %llu", pts2, recCtx->ptsBase);

    ret = ffpack_input(ff, streamIndex, frameData, frameLen, frameType == FRAME_typeI, pts2);
    if (ret == -5) {
        /* I/O error, need to check disk immediately */
        // record_checkDiskImmediately(recCtx);
    }
    recCtx->nbFramesTotal++;
    recCtx->fpsStatus.nbFrames++;

    pthread_mutex_unlock(&recCtx->mutex);

    return 0;
}

int vvLive_onFrame(void *vvPtr, uint8_t *frameData, int frameLen, VencFrameType_e frameType, uint64_t pts, void *context) {
    RecordContext_t *recCtx = (RecordContext_t *)context;
    uint64_t pts2 = 0; // nbFrames * 90000;

    if (recCtx->nbFramesLive == 0) {
        LOGD("first frame (type=%d, len=%d, pts=%llu)", frameType, frameLen, pts);

        if (frameType != FRAME_typeI) {
            vi2venc_requestIFrame(recCtx->vvLive);
            return 0;
        }
        recCtx->ptsBaseLive = pts;

        int ret = vi2venc_getSpsPpsInfo(recCtx->vvLive, &recCtx->spspps, true);
        if (ret == SUCCESS) {
            // LOGD("dump spspps on first frame");
            // dump_bytes(recCtx->spspps.pBuffer, recCtx->spspps.nLength);
            // avshare_addvid(recCtx->spspps.pBuffer, recCtx->spspps.nLength, FRAME_SPS, pts2);
        } else {
            return 0;
        }
    }

    pts2 = (pts - recCtx->ptsBaseLive) / 1000; // unit us to ms
    // LOGD("%llu, %llu", pts2, recCtx->ptsBaseLive);

    // The encoder may already be running (for a recording's preview) when a
    // live consumer connects: hold avshare back until a key frame, so the
    // consumer starts on SPS/PPS + IDR. live_run requests that IDR.
    static bool avshareWaitKey = true;
    if (!avshare_connected(MEDIA_VIDEO)) {
        avshareWaitKey = true;
    } else if (avshareWaitKey && frameType == FRAME_typeI) {
        avshareWaitKey = false;
    }

    if (!avshareWaitKey) {
        if (frameType == FRAME_typeI) {
            avshare_addvid(recCtx->spspps.pBuffer, recCtx->spspps.nLength, FRAME_SPS, pts2);
        }
        avshare_addvid(frameData, frameLen, frameType, pts2);
    }
    recCtx->nbFramesLive++;

    if (recCtx->preview) {
        bool key = frameType == FRAME_typeI;
        preview_video(recCtx->preview, frameData, frameLen, key, pts,
                      key ? recCtx->spspps.pBuffer : NULL, key ? recCtx->spspps.nLength : 0);
    }

    return 0;
}

int aa_onFrame(void *aaPtr, uint8_t *frameData, int frameLen, uint64_t pts, void *context) {
    int ret = 0;
    RecordContext_t *recCtx = (RecordContext_t *)context;
    uint64_t pts2 = 0; // nbFrames * 90000;

    pthread_mutex_lock(&recCtx->mutex);

    FFPack_t *ff = (FFPack_t *)recCtx->ff;
    int streamIndex = recCtx->nbAudioStreamIndex;

    if (recCtx->nbAudioFrames == 0) {
        recCtx->ptsBaseAudio = pts;
        LOGD("first frame (len=%d, pts=%llu)", frameLen, pts);

#if (0)
        /* no need */
        if (recCtx->aa->aeAttr.Type == PT_AAC) {
            ffpack_setExtradata(ff, streamIndex, frameData, ADTS_HEADER__LEN);
        }
#endif
    }

    if (recCtx->nbFramesTotal == 0) {
        recCtx->ptsBaseDeltaV = pts - recCtx->ptsBaseAudio;
    }

    pts2 = (pts - recCtx->ptsBaseAudio + recCtx->ptsBaseDeltaA) / 10; // unit us to 10us
    // LOGD("len=%d, %llu, %llu", frameLen, pts2, recCtx->ptsBaseAudio);

    ret = ffpack_input(ff, streamIndex, frameData, frameLen, FRAME_typeI, pts2);
    if (ret == -5) {
        /* I/O error, need to check disk immediately */
        // record_checkDiskImmediately(recCtx);
    }

    recCtx->nbAudioFrames++;

    pthread_mutex_unlock(&recCtx->mutex);

    if (recCtx->preview) preview_audio(recCtx->preview, frameData, frameLen, pts);

    return 0;
}

int record_checkDisk(RecordContext_t *recCtx) {
    SdcardStatus_t *sds = &recCtx->sdstat;

    if (disk_sdstat(recCtx->params.minDiskSize, sds)) {
        if (!sds->inserted || !sds->mounted) {
            /* disk unmounted */
            LOGE("no sdcard, %d %d", sds->inserted, sds->mounted);
            record_saveStatus(recCtx, REC_statusDiskUmounted);
        } else if (sds->mounted) {
            if (!disk_checkPath(recCtx->params.packPath)) {
                /* record path check failed */
                // LOGE("no record path");
                record_saveStatus(recCtx, REC_statusDiskPathFailed);
            } else if (sds->full) {
                LOGE("sdcard full");
                record_saveStatus(recCtx, REC_statusDiskFull);
            } else {
                char *sTypes[] = REC_packEXTS;
                int nIndex = disk_countMovies(recCtx->params.packPath, REC_packPREFIX,
                                              sTypes, REC_packTypesNUM, REC_packIndexLEN);
                recCtx->nbFileIndex = nIndex + 1;
                LOGD("movies index: %d", recCtx->nbFileIndex);
            }
        }
    }

    return 0;
}

static uint32_t record_rollingLowMB(const RecordParams_t *params) {
    uint32_t const low = params->minDiskSize + REC_rollMARGIN;

    return (low > REC_rollLOWMB) ? low : REC_rollLOWMB;
}

static uint32_t record_rollingTargetMB(uint32_t lowMB) {
    uint32_t const target = lowMB + REC_rollHEADROOM;

    return (target > REC_rollTARGETMB) ? target : REC_rollTARGETMB;
}

/* Name of the clip the muxer currently has open, or "" when none is.
 *
 * Read from the muxer rather than from NOW_RECORDING_FILE: that file is written
 * once at record_start() and is not refreshed on a segment rollover, so after
 * the first rollover it names a clip that is finished and reclaimable. */
static void record_rollingCurrentClip(RecordContext_t *recCtx, char *out, size_t size) {
    out[0] = '\0';

    pthread_mutex_lock(&recCtx->mutex);
    if (recCtx->ff != NULL && recCtx->ff->ofmtContext != NULL &&
        recCtx->ff->ofmtContext->url != NULL) {
        const char *url = recCtx->ff->ofmtContext->url;
        const char *slash = strrchr(url, '/');
        snprintf(out, size, "%s", slash ? slash + 1 : url);
    }
    pthread_mutex_unlock(&recCtx->mutex);
}

/* Rolling recording: hold free space above the low-water mark by removing the
 * oldest clips, so the card never reaches the disk-full mark that stops a
 * recording.
 *
 * Only ever runs while a recording is wanted. A full card that is merely sitting
 * in the goggles -- being browsed in playback, say -- must not lose a single
 * file. When there is nothing left to reclaim (every clip is a favourite, or the
 * folder is empty) this does nothing and the recorder stops on a full card
 * exactly as it does with rolling switched off. */
static void record_rollingReclaim(RecordContext_t *recCtx) {
    static RollingCandidate_t candidates[REC_rollMAXscan];
    static bool reportedExhausted = false;

    if (!recCtx->params.rolling || recCtx->stateGo != REC_statRun || !recCtx->sdstat.mounted) {
        reportedExhausted = false;
        return;
    }

    uint32_t const lowMB = record_rollingLowMB(&recCtx->params);
    uint32_t availMB = disk_availableSize(recCtx->params.diskPath);
    if (availMB >= lowMB) {
        reportedExhausted = false;
        return;
    }

    char keepName[ROLLING_NAME_MAX];
    record_rollingCurrentClip(recCtx, keepName, sizeof(keepName));

    int const count = rolling_scan(recCtx->params.packPath, keepName,
                                   candidates, REC_rollMAXscan);
    if (count == 0) {
        if (!reportedExhausted) {
            LOGE("rolling: %u MB free, nothing left to reclaim", availMB);
            log_write(WARN, "rolling: %u MB free, nothing left to reclaim", availMB);
            reportedExhausted = true;
        }
        return;
    }
    reportedExhausted = false;

    uint32_t const targetMB = record_rollingTargetMB(lowMB);
    bool reportedFailure = false;
    int attempts = 0;
    int deleted = 0;

    /* Bounded by attempts rather than deletions so a card that has gone
     * read-only cannot spin through a thousand failing unlinks -- and its log
     * lines -- inside a single 500 ms tick while frames are being written. */
    for (int i = 0; i < count && attempts < REC_rollMAXdelete && availMB < targetMB; i++) {
        attempts++;
        if (rolling_delete_clip(recCtx->params.packPath, candidates[i].name) != 0) {
            if (!reportedFailure) {
                LOGE("rolling: could not remove %s", candidates[i].name);
                reportedFailure = true;
            }
            continue;
        }

        deleted++;
        availMB = disk_availableSize(recCtx->params.diskPath);
        LOGI("rolling: removed %s, %u MB free", candidates[i].name, availMB);
        log_write(INFO, "rolling: removed %s, %u MB free", candidates[i].name, availMB);
    }

    if (deleted > 0) {
        /* disk_sdstat() answers from a cache the poller thread refreshes only
         * every ~490 ms. Publish the figure we just measured so record_run()
         * cannot stop a recording over space that is already free again. */
        recCtx->sdstat.full = (availMB < recCtx->params.minDiskSize);
    }
}

void record_run(RecordContext_t *recCtx, RecordState_e stateGo) {
    if (recCtx->stateGo != stateGo) {
        recCtx->stateGo = stateGo;
    }

    if (recCtx->stateGo != recCtx->stateGoing) {
        /* redo */
        if (recCtx->stateGo == REC_statRun) {
            record_start(recCtx);
        } else if (recCtx->stateGo == REC_statStop) {
            record_stop(recCtx);
        }
    } else if (recCtx->stateGoing == REC_statRun) {
        if (record_shouldStop(recCtx)) {
            record_stop(recCtx);
        } else {
            uint32_t tickNow = get_tickCount();
            if ((tickNow - recCtx->fpsStatus.tickFps) >= 1000) {
                if (recCtx->fpsStatus.nbFrames < 10) {
                    record_saveStatus(recCtx, REC_statusFramesTimeout);
                }
                recCtx->fpsStatus.tickFps = tickNow;
                recCtx->fpsStatus.nbFrames = 0;
            } else if (recCtx->status == REC_statusFramesTimeout) {
                recCtx->fpsStatus.tickFps = tickNow;
                recCtx->fpsStatus.nbFrames = 0;
                record_saveStatus(recCtx, REC_statusRun);
            }
        }
    }
}

int live_start(RecordContext_t *recCtx) {
    int ret;

    ViParams_t viParams;
    VencParams_t veParams;

    ZeroMemory(&viParams, sizeof(viParams));
    ZeroMemory(&veParams, sizeof(veParams));

    conf_loadViParams(recCtx->confFile, &viParams);
    conf_loadVencParamsForLive(recCtx->confFile, &veParams);

    if (veParams.maxKeyItl == 0) {
        veParams.maxKeyItl = veParams.fps;
    }
    veParams.picFormat = MM_PIXEL_FORMAT_YVU_SEMIPLANAR_420;

    ret = vi2venc_prepare(recCtx->vvLive, &viParams, &veParams, NULL);
    if (ret != 0) {
        goto failed;
    }

    recCtx->nbFramesLive = 0;
    recCtx->ptsBaseLive = 0;

    ret = vi2venc_start(recCtx->vvLive, NULL);
    if (ret != SUCCESS) {
        goto failed;
    }

    record_dumpViParams(&viParams);
    record_dumpVeParams(&veParams);

    return SUCCESS;

failed:
    // Callers log: live_run retries with backoff and logs once per state.
    vi2venc_stop(recCtx->vvLive, !record_isGoing(recCtx->vv));
    return ret;
}

static inline void live_stop(RecordContext_t *recCtx) {
    if (vi2live_started(recCtx->vvLive)) {
        vi2venc_stop(recCtx->vvLive, !record_isGoing(recCtx->vv));
        avshare_reset();
    }
}

/* The live encoder runs while a live consumer is connected or a recording is
 * running (it feeds the clip's preview). avshare only takes frames while
 * rtspLive is connected, as before. */
#define LIVE_RETRY_FIRST_MS 1000
#define LIVE_RETRY_MAX_MS 10000

static void live_run(RecordContext_t *recCtx) {
    static bool consumerBefore, recordingBefore;
    // A failed start is retried with exponential backoff (each try creates and
    // destroys VI/VENC channels on the capture the main recording uses). The
    // backoff and the one failure log reset on success or a state change.
    static uint32_t retryAt, retryMs;
    static bool failLogged;
    bool consumer = avshare_connected(MEDIA_VIDEO);
    bool recording = recCtx->ff != NULL;
    if (consumer != consumerBefore || recording != recordingBefore) {
        retryMs = 0;
        failLogged = false;
    }
    if (preview_live_should_run(consumer, recording, control_paused, recCtx->enableLive)) {
        if (!vi2live_started(recCtx->vvLive)) {
            uint32_t now = get_tickCount();
            // Not while a thumbnail thread holds/allocates its VI channel (see
            // jpegenc_busy): wait for a later tick, backoff untouched.
            if (!jpegenc_busy() && (retryMs == 0 || (int32_t)(now - retryAt) >= 0)) {
                int ret = live_start(recCtx);
                if (ret == SUCCESS) {
                    retryMs = 0;
                    failLogged = false;
                } else {
                    if (!failLogged) {
                        LOGE("live start failed: %d (retrying with backoff)", ret);
                        failLogged = true;
                    }
                    retryMs = retryMs ? retryMs * 2 : LIVE_RETRY_FIRST_MS;
                    if (retryMs > LIVE_RETRY_MAX_MS) retryMs = LIVE_RETRY_MAX_MS;
                    retryAt = now + retryMs;
                }
            }
        } else if (consumer != consumerBefore) {
            // Encoder kept running for the preview across a consumer change.
            // Give the consumer what an encoder restart used to: a clean ring
            // on disconnect, an IDR (SPS/PPS first) on connect.
            if (consumer) vi2venc_requestIFrame(recCtx->vvLive);
            else avshare_reset();
        }
    } else {
        live_stop(recCtx);
        retryMs = 0; // next time it should run, try at once
    }
    consumerBefore = consumer;
    recordingBefore = recording;
}

void record_checkConf(RecordContext_t *recCtx, char *confSet) {
    if (disk_checkFile(confSet)) {
        strcpy(recCtx->confFile, confSet);
        return;
    }

    char exePath[MAX_pathLEN] = "";
    char appConf[MAX_pathLEN] = "";
    char exeConf[MAX_pathLEN] = "";
    ssize_t exeLen = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (exeLen > 0 && exeLen < (ssize_t)sizeof(exePath)) {
        exePath[exeLen] = '\0';
        char *p = strrchr(exePath, '/');
        if (p != NULL) {
            int appDirLen = p - exePath;
            int confLen = snprintf(appConf, sizeof(appConf), "%.*s%s",
                                   appDirLen, exePath, REC_confPathFILE);
            if (confLen < 0 || confLen >= (int)sizeof(appConf))
                appConf[0] = '\0';

            confLen = snprintf(exeConf, sizeof(exeConf), "%.*s/%s",
                               appDirLen, exePath, REC_confFILE);
            if (confLen < 0 || confLen >= (int)sizeof(exeConf))
                exeConf[0] = '\0';
        }
    }

    if (appConf[0] != '\0') {
        /* Prefer the app-owned config that the UI updates before every
         * recording. /data/confs/record.conf is a legacy installed copy and
         * can contain a stale container type. */
        if (disk_checkFile(appConf)) {
            strcpy(recCtx->confFile, appConf);
            return;
        }
    }

    /* Legacy fallback for installations without an app-relative config. */
    if (disk_checkFile(REC_confDEFAULT)) {
        strcpy(recCtx->confFile, REC_confDEFAULT);
        rec_dbg_log("config_select FALLBACK conf='%s' appConf='%s'",
                    REC_confDEFAULT, appConf);
        return;
    }

    if (exeConf[0] != '\0')
        strcpy(recCtx->confFile, exeConf);
}

static int record_control_config(RecordContext_t *ctx, const record_control_request_t *request) {
    char prefix[128];
    snprintf(prefix, sizeof(prefix), "/tmp/hdz-dvr-control/%u/", request->owner);
    size_t length = strlen(prefix);
    unsigned generation;
    int consumed = 0;
    if (strncmp(request->config, prefix, length) ||
        sscanf(request->config + length, "record-%u.conf%n", &generation, &consumed) != 1 ||
        !generation || request->config[length + consumed] != '\0') return EINVAL;
    prefix[length - 1] = '\0';
    struct stat st;
    if (lstat(prefix, &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077))
        return EACCES;
    int fd = open(request->config, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno;
    int error = fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
                st.st_size <= 0 || st.st_size > 65536 ? EINVAL : 0;
    close(fd);
    if (!error) snprintf(ctx->confFile, sizeof(ctx->confFile), "%s", request->config);
    return error;
}

static bool record_control_run(RecordContext_t *ctx) {
    record_control_request_t request;
    if (control_queue < 0) return false;
    int received = record_control_receive(control_queue, &request);
    if (received <= 0) return false;
    if (kill((pid_t)request.owner, 0) != 0) return true;
    dvr_trace_set_enabled(request.trace_enabled != 0);
    int error = 0;
    char accepted[sizeof(ctx->confFile)];
    snprintf(accepted, sizeof(accepted), "%s", ctx->confFile);
    if (request.command == RECORD_START || request.command == RECORD_CONFIG || request.command == RECORD_LIVE_STOP)
        error = record_control_config(ctx, &request);
    if (!error) switch (request.command) {
    case RECORD_START:
        if (ctx->ff) { error = EBUSY; break; }
        char container[8];
        ini_gets("record", "type", "", container, sizeof(container), ctx->confFile);
        if (strcmp(container, "ts") && strcmp(container, "mp4")) { error = EINVAL; break; }
        conf_loadRecordParams(ctx->confFile, &ctx->params);
        record_checkDisk(ctx);
        record_run(ctx, REC_statRun);
        if (!ctx->ff) error = EIO;
        else control_paused = false;
        break;
    case RECORD_STOP:
    case RECORD_PAUSE:
    case RECORD_LIVE_STOP:
        record_close_error = 0;
        record_run(ctx, REC_statStop);
        if (request.command != RECORD_STOP) {
            control_paused = request.command == RECORD_PAUSE;
            live_stop(ctx);
        }
        error = record_close_error;
        if (ctx->ff) error = EBUSY;
        break;
    default: break;
    }
    // A refused command leaves the recorder on the config it last accepted, so
    // the app can delete every other config file it wrote.
    if (error) snprintf(ctx->confFile, sizeof(ctx->confFile), "%s", accepted);
    // Completion is sent only after encoder stop and file/trailer/IO close return.
    if (record_control_reply(control_queue, &request, error, ctx->ff != NULL))
        LOGE("DVR completion reply failed: %d", errno);
    return true;
}

void main_loop(RecordContext_t *recCtx, bool retryLegacyConf) {
    bool isExit = false;
    uint32_t tkIdle = 0;
    uint32_t tkNow = 0;

    control_queue = record_control_open(true);
    if (control_queue < 0) LOGE("DVR control unavailable: %d", errno);

    gogglemsg_init(false, MTYPE_RECORD);
    gogglemsg_flush(MTYPE_RECORD);

    while (!isExit) {
        if (record_control_run(recCtx)) continue;
        int nMsg = gogglemsg_recv(MTYPE_RECORD);

        switch (nMsg) {
        case MSG_cmdQUIT:
            isExit = true;
            break;
        case MSG_cmdSTART:
            if (control_paused) break;
            if (!record_isGoing(recCtx->vv)) {
                if (retryLegacyConf &&
                    strcmp(recCtx->confFile, REC_confDEFAULT) == 0) {
                    char previousConf[MAX_pathLEN];
                    strcpy(previousConf, recCtx->confFile);
                    record_checkConf(recCtx, NULL);
                    if (strcmp(previousConf, recCtx->confFile) != 0) {
                        rec_dbg_log("config_select retry old='%s' new='%s'",
                                    previousConf, recCtx->confFile);
                    }
                }
                conf_loadRecordParams(recCtx->confFile, &recCtx->params);
            } else {
                rec_dbg_log("START while recording: skip reload, packType='%s'",
                            recCtx->params.packType);
            }
            record_run(recCtx, REC_statRun);
            tkIdle = tkNow;
            break;
        case MSG_cmdSTOP:
            record_run(recCtx, REC_statStop);
            tkIdle = tkNow;
            break;
        case REC_cmdSAVE:
            if (strncmp(recCtx->confFile, "/tmp/hdz-dvr-control/", 21) == 0) break;
            conf_saveRecordParams(recCtx->confFile, &recCtx->params);
            if (recCtx->vv != NULL) {
                conf_saveVencParams(recCtx->confFile, &recCtx->vv->veParams);
                conf_saveViParams(recCtx->confFile, &recCtx->vv->viParams);
            }
            break;
        case AIO_cmdSTART: {
            AiParams_t aiParams;
            ZeroMemory(&aiParams, sizeof(aiParams));
            conf_loadAiParams(recCtx->confFile, &aiParams);
            ai2ao_start(recCtx->ao, &aiParams);
            break;
        }
        case AIO_cmdSTOP:
            ai2ao_stop(recCtx->ao, !record_isArecording(recCtx));
            break;
        case LIVE_cmdSTART:
            if (control_paused) break;
            recCtx->enableLive = true;
            // for debug only
            if (!vi2live_started(recCtx->vvLive) && !jpegenc_busy()) {
                int ret = live_start(recCtx);
                if (ret != SUCCESS) LOGE("live start failed: %d", ret);
            }
            break;
        case LIVE_cmdSTOP:
            // recCtx->enableLive = false;

            // must stop record & live stream both while video input switched,
            // then restart them (vi & venc) if needed, to make sure the encoded video correct.
            // stop live stream encoding here
            // will restart automatically if any clients connected
            record_run(recCtx, REC_statStop);
            live_stop(recCtx);
            break;
        default:
            // start live stream encoding if any clients connected
            live_run(recCtx);
            usleep(100 * 1000);
            break;
        }

        tkNow = get_tickCount();
        if (tkNow - tkIdle >= 500) {
            record_checkDisk(recCtx);
            record_rollingReclaim(recCtx);
            record_saveStatus(recCtx, REC_statusSave);
            record_run(recCtx, recCtx->stateGo);
            record_pack(recCtx);
            tkIdle = tkNow;
        }
    }

    gogglemsg_uninit();
}

int main(int argc, char *argv[]) {
    show_version(argc, argv);

    LOGD("record start ...");

    signal(SIGPIPE, signal_pipe);
    signal(SIGSEGV, signal_segv);

    if (already_running()) {
        LOGE("already runing... exit!");
        exit(1);
    }
    log_open();
    dvr_trace_init();

    RecordContext_t recCtx;
    ZeroMemory(&recCtx, sizeof(recCtx));
    record_checkConf(&recCtx, (argc > 1) ? argv[1] : NULL);
    LOGD("record conf: %s", recCtx.confFile);

    recCtx.nbFileIndex = 0;
    recCtx.nbFramesTotal = 0;
    recCtx.nbVideoStreamIndex = 0;
    recCtx.ff = NULL;
    recCtx.vv = NULL;
    recCtx.aa = NULL;
    recCtx.ao = NULL;
    recCtx.stateGo = REC_statIdle;
    recCtx.stateGoing = REC_statIdle;
    recCtx.status = REC_statSave;
    recCtx.statusSaved = REC_statSave;
    recCtx.enableLive = true;
    pthread_mutex_init(&recCtx.mutex, NULL);
    record_saveStatus(&recCtx, REC_statusIdle);
    conf_loadRecordParams(recCtx.confFile, &recCtx.params);
    record_dumpParams(&recCtx.params);

    disk_sdstat_create(recCtx.params.diskPath, true);

    recCtx.vv = vi2venc_initSys(vv_onFrame, &recCtx);
    if (recCtx.vv == NULL) {
        goto failed;
    }

    recCtx.vvLive = vi2live_initSys(vvLive_onFrame, &recCtx);
    if (recCtx.vvLive == NULL) {
        goto failed;
    }

    recCtx.aa = ai2aenc_initSys(aa_onFrame, &recCtx);
    if (recCtx.aa == NULL) {
        goto failed;
    }

    recCtx.ao = ai2ao_initSys();
    avshare_init();

    {
        // minDiskSize is in MB (the main recording stops below it); the preview
        // stops at twice that, before the main recording's full check triggers.
        uint64_t const previewMinFree = 2ull * recCtx.params.minDiskSize * 1024 * 1024;
        recCtx.preview = preview_create(&preview_ffpack_ops, NULL, PREVIEW_QUEUE_BYTES, previewMinFree);
        if (recCtx.preview == NULL) LOGE("preview unavailable, recording without previews");
    }

    main_loop(&recCtx, argc <= 1);

failed:
    LOGD("exit ...");

    record_stop(&recCtx);
    // The live encoder feeds the preview: join its thread before freeing it.
    if (recCtx.vvLive != NULL) live_stop(&recCtx);
    // After the main file is closed: joins the writer, may wait on the card.
    preview_destroy(recCtx.preview);
    recCtx.preview = NULL;
    ai2ao_deinitSys(recCtx.ao);
    ai2aenc_deinitSys(recCtx.aa);
    vi2live_deinitSys(recCtx.vvLive);
    vi2venc_deinitSys(recCtx.vv);
    pthread_mutex_destroy(&recCtx.mutex);
    disk_sdstat_delete();
    avshare_uninit();
    // Only after the writer and capture are down: a request still waiting on
    // this queue then fails at once and the app reconnects to our successor.
    if (control_queue >= 0) msgctl(control_queue, IPC_RMID, NULL);

    LOGD("exit done");
    log_close();

    return 0;
}
