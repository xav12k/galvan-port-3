/*
 * mf_decode.c - the decoder behind mf_player.c (Media Foundation for Unreal's WmfMedia plugin).
 * Android: the phone's own decoders (AMediaExtractor + AMediaCodec). Elsewhere (tests on a PC): the ffmpeg program.
 */
#define _GNU_SOURCE
#include "mf_decode.h"
#include "w64.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* One picture to YUY2. uv_step 2: u and v are interleaved (NV12: v = u + 1). The chroma rows are used twice. */
static void to_yuy2(uint8_t *out, int w, int h, const uint8_t *y, int ys, const uint8_t *u, const uint8_t *v, int uvs, int uv_step)
{
    int aw = (w + 15) & ~15, pairs = w / 2;
    for (int r = 0; r < h; r++) {
        uint8_t *restrict o = out + (size_t)r * (size_t)aw * 2;
        const uint8_t *restrict yy = y + (size_t)r * (size_t)ys;
        const uint8_t *restrict uu = u + (size_t)(r / 2) * (size_t)uvs, *restrict vv = v + (size_t)(r / 2) * (size_t)uvs;
        if (uv_step == 2)
            for (int i = 0; i < pairs; i++) { o[4 * i] = yy[2 * i]; o[4 * i + 1] = uu[2 * i]; o[4 * i + 2] = yy[2 * i + 1]; o[4 * i + 3] = vv[2 * i]; }
        else
            for (int i = 0; i < pairs; i++) { o[4 * i] = yy[2 * i]; o[4 * i + 1] = uu[i]; o[4 * i + 2] = yy[2 * i + 1]; o[4 * i + 3] = vv[i]; }
        for (int i = pairs * 2; i < aw; i += 2) { o[2 * i] = 16; o[2 * i + 1] = 128; o[2 * i + 2] = 16; o[2 * i + 3] = 128; }
    }
}

/* The same at half the width and height (out: w x h, in: twice that). A film of 2040x1152 on a picture of 1280x576 is four times the
 * bytes to copy, to hand to the game and to give to the graphics chip, 30 times a second, for nothing. */
static void to_yuy2_half(uint8_t *out, int w, int h, const uint8_t *y, int ys, const uint8_t *u, const uint8_t *v, int uvs, int uv_step)
{
    int aw = (w + 15) & ~15, pairs = w / 2;
    for (int r = 0; r < h; r++) {
        uint8_t *restrict o = out + (size_t)r * (size_t)aw * 2;
        const uint8_t *restrict a = y + (size_t)(2 * r) * (size_t)ys, *restrict b = a + ys;
        const uint8_t *restrict uu = u + (size_t)r * (size_t)uvs, *restrict vv = v + (size_t)r * (size_t)uvs;
        for (int i = 0; i < pairs; i++) {
            o[4 * i] = (uint8_t)((a[4 * i] + a[4 * i + 1] + b[4 * i] + b[4 * i + 1] + 2) >> 2);
            o[4 * i + 2] = (uint8_t)((a[4 * i + 2] + a[4 * i + 3] + b[4 * i + 2] + b[4 * i + 3] + 2) >> 2);
        }
        if (uv_step == 2) for (int i = 0; i < pairs; i++) { o[4 * i + 1] = (uint8_t)((uu[4 * i] + uu[4 * i + 2] + 1) >> 1); o[4 * i + 3] = (uint8_t)((vv[4 * i] + vv[4 * i + 2] + 1) >> 1); }
        else for (int i = 0; i < pairs; i++) { o[4 * i + 1] = (uint8_t)((uu[2 * i] + uu[2 * i + 1] + 1) >> 1); o[4 * i + 3] = (uint8_t)((vv[2 * i] + vv[2 * i + 1] + 1) >> 1); }
        for (int i = pairs * 2; i < aw; i += 2) { o[2 * i] = 16; o[2 * i + 1] = 128; o[2 * i + 2] = 16; o[2 * i + 3] = 128; }
    }
}
static void picture(int half, uint8_t *out, int w, int h, const uint8_t *y, int ys, const uint8_t *u, const uint8_t *v, int uvs, int uv_step)
{
    if (half) to_yuy2_half(out, w / 4 * 2, h / 2, y, ys, u, v, uvs, uv_step);
    else to_yuy2(out, w, h, y, ys, u, v, uvs, uv_step);
}
static int want_half(int w, int h)
{
    int sw = 0, sh = 0;
    const char *e = getenv("W64_RENDER_SIZE");
    if (!e || sscanf(e, "%dx%d", &sw, &sh) != 2) return 0;
    if (sh > sw) { int t = sw; sw = sh; sh = t; }
    return w >= 640 && h % 4 == 0 && sh > 0 && h / 2 >= sh * 9 / 10;
}

/* The game opens each film twice, one after the other: what is in it is looked up once. */
static int probe_file(const char *path, mfd_info_t *in);
int mfd_probe(const char *path, mfd_info_t *in)
{
    static struct { char path[300]; mfd_info_t in; } seen[16];
    static int n;
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    int r = -1, found = 0;
    pthread_mutex_lock(&m);
    for (int i = 0; i < 16 && !found; i++) if (seen[i].path[0] && !strcmp(seen[i].path, path) && !strstr(path, "/Temp/film")) { *in = seen[i].in; found = 1; }
    pthread_mutex_unlock(&m);
    if (found) return 0;
    r = probe_file(path, in);
    if (r) return r;
    if (in->has_video && want_half(in->width, in->height)) { in->half = 1; in->width = in->width / 4 * 2; in->height /= 2; }
    pthread_mutex_lock(&m);
    if (strlen(path) < sizeof seen[0].path) { int i = n++ & 15; strcpy(seen[i].path, path); seen[i].in = *in; }
    pthread_mutex_unlock(&m);
    return 0;
}

#ifdef __ANDROID__
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaCodec.h>
#include <fcntl.h>
#include <sys/stat.h>

struct mfd {
    AMediaExtractor *ex;
    AMediaCodec *co;
    int half;
    int fd, video, in_end, out_end, w, h, cw, ch, stride, slice, color, bad;
    const volatile int *stop;
    ssize_t held;                       /* the output buffer that `data` points into (sound) */
    int64_t skip_to;                    /* after a seek: what lies before is decoded but not given out */
    uint8_t *pic; size_t pic_n;
    int plan;                           /* 1: off/col/row are known from the decoder's own description, -1: it has none */
    uint32_t off[3]; int32_t col[3], row[3];
};

/* "image-data" of a buffer's format (MediaImage2): where the three planes lie. Colour format 0x7F420888 alone does not say. */
static void plan_of(mfd_t *d, size_t idx, size_t cap)
{
    struct { uint32_t type, planes, w, h, bits, bits_alloc; struct { uint32_t off; int32_t col, row; uint32_t hs, vs; } p[4]; } im;
    AMediaFormat *f = AMediaCodec_getBufferFormat(d->co, idx);
    void *p = NULL; size_t n = 0;
    d->plan = -1;
    if (f && AMediaFormat_getBuffer(f, "image-data", &p, &n) && p && n >= sizeof im) {
        memcpy(&im, p, sizeof im);
        int ok = im.type == 1 && im.planes == 3 && im.bits_alloc == 8 && im.p[0].col == 1 && im.p[1].col == im.p[2].col && (im.p[1].col == 1 || im.p[1].col == 2)
              && im.p[1].row == im.p[2].row && im.p[1].hs == 2 && im.p[1].vs == 2;
        for (int i = 0; ok && i < 3; i++) {
            size_t rows = (size_t)(i ? d->h / 2 : d->h);
            ok = im.p[i].row > 0 && im.p[i].off + (rows - 1) * (size_t)im.p[i].row + (size_t)(i ? d->w / 2 * im.p[i].col - 1 : d->w) <= cap;
            d->off[i] = im.p[i].off; d->col[i] = im.p[i].col; d->row[i] = im.p[i].row;
        }
        if (ok) d->plan = 1;
        w64_log("[mf] planes at %u %u %u, rows %d %d, step %d%s", im.p[0].off, im.p[1].off, im.p[2].off, im.p[0].row, im.p[1].row, im.p[1].col, ok ? "" : " (not used)");
    }
    if (f) AMediaFormat_delete(f);
}

static AMediaExtractor *open_file(const char *path, int *fd)
{
    struct stat st;
    *fd = open(path, O_RDONLY | O_CLOEXEC);
    if (*fd < 0 || fstat(*fd, &st) != 0) return NULL;
    AMediaExtractor *ex = AMediaExtractor_new();
    if (ex && AMediaExtractor_setDataSourceFd(ex, *fd, 0, (off64_t)st.st_size) != AMEDIA_OK) { AMediaExtractor_delete(ex); ex = NULL; }
    return ex;
}

static int probe_file(const char *path, mfd_info_t *in)
{
    memset(in, 0, sizeof *in);
    int fd;
    AMediaExtractor *ex = open_file(path, &fd);
    if (!ex) { if (fd >= 0) close(fd); return -1; }
    size_t n = AMediaExtractor_getTrackCount(ex);
    for (size_t i = 0; i < n; i++) {
        AMediaFormat *f = AMediaExtractor_getTrackFormat(ex, i);
        const char *mime = NULL;
        int64_t dur = 0;
        if (f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime) {
            if (AMediaFormat_getInt64(f, AMEDIAFORMAT_KEY_DURATION, &dur) && dur > in->duration_us) in->duration_us = dur;
            if (!strncmp(mime, "video/", 6) && !in->has_video) {
                int32_t w = 0, h = 0, r = 0;
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &w);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &h);
                if (!AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, &r) || r <= 0) r = 30;
                in->width = w; in->height = h; in->fps = r;
                in->has_video = w > 0 && h > 0;
                w64_log("[mf]   video %s %dx%d %d fps", mime, w, h, r);
            } else if (!strncmp(mime, "audio/", 6) && !in->has_audio) {
                int32_t sr = 0, ch = 0;
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &sr);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch);
                in->rate = sr; in->channels = ch;
                in->has_audio = sr > 0 && ch > 0;
                w64_log("[mf]   sound %s %d Hz %d ch", mime, sr, ch);
            }
        }
        if (f) AMediaFormat_delete(f);
    }
    AMediaExtractor_delete(ex);
    close(fd);
    return in->has_video || in->has_audio ? 0 : -1;
}

mfd_t *mfd_open(const char *path, int video, const volatile int *stop)
{
    mfd_t *d = calloc(1, sizeof *d);
    d->video = video; d->stop = stop; d->held = -1; d->color = 21;
    d->ex = open_file(path, &d->fd);
    size_t n = d->ex ? AMediaExtractor_getTrackCount(d->ex) : 0;
    for (size_t i = 0; i < n && !d->co; i++) {
        AMediaFormat *f = AMediaExtractor_getTrackFormat(d->ex, i);
        const char *mime = NULL;
        if (f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime && !strncmp(mime, video ? "video/" : "audio/", 6)) {
            AMediaExtractor_selectTrack(d->ex, i);
            if (video) {
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &d->w);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &d->h);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x7F420888);      /* COLOR_FormatYUV420Flexible */
            }
            d->co = AMediaCodec_createDecoderByType(mime);
            if (d->co && (AMediaCodec_configure(d->co, f, NULL, NULL, 0) != AMEDIA_OK || AMediaCodec_start(d->co) != AMEDIA_OK)) {
                w64_log("[mf] the decoder for %s does not start", mime);
                AMediaCodec_delete(d->co); d->co = NULL;
            }
        }
        if (f) AMediaFormat_delete(f);
    }
    if (!d->co) { mfd_close(d); return NULL; }
    d->stride = d->cw = d->w; d->slice = d->ch = d->h;
    d->half = video && want_half(d->w, d->h);
    if (video) { int pw = d->half ? d->w / 4 * 2 : d->w, ph = d->half ? d->h / 2 : d->h; d->pic_n = (size_t)((pw + 15) & ~15) * 2 * (size_t)ph; d->pic = malloc(d->pic_n); }
    return d;
}

static void drop_held(mfd_t *d) { if (d->held >= 0) { AMediaCodec_releaseOutputBuffer(d->co, (size_t)d->held, false); d->held = -1; } }

void mfd_seek(mfd_t *d, int64_t us)
{
    drop_held(d);
    AMediaCodec_flush(d->co);
    AMediaExtractor_seekTo(d->ex, us, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
    d->in_end = d->out_end = 0;
    d->skip_to = us;
}

static void new_format(mfd_t *d)
{
    AMediaFormat *f = AMediaCodec_getOutputFormat(d->co);
    if (!f) return;
    if (d->video) {
        int32_t w = d->w, h = d->h, s = 0, sl = 0, c = 0;
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &w);
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &h);
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_STRIDE, &s);
        AMediaFormat_getInt32(f, "slice-height", &sl);
        if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, &c)) d->color = c;
        d->cw = w; d->ch = h;
        d->stride = s >= w ? s : w; d->slice = sl >= h ? sl : h; d->plan = 0;
        w64_log("[mf] pictures %dx%d, stride %d, rows %d, colour format %#x", w, h, d->stride, d->slice, (unsigned)d->color);
    }
    AMediaFormat_delete(f);
}

int mfd_next(mfd_t *d, int64_t *pts, int want, uint8_t **data, size_t *size)
{
    drop_held(d);
    int idle = 0;
    while (!d->out_end) {
        if (*d->stop) return -1;
        while (!d->in_end) {
            ssize_t i = AMediaCodec_dequeueInputBuffer(d->co, 0);
            if (i < 0) break;
            size_t cap = 0;
            uint8_t *b = AMediaCodec_getInputBuffer(d->co, (size_t)i, &cap);
            ssize_t n = b ? AMediaExtractor_readSampleData(d->ex, b, cap) : -1;
            if (n < 0) {
                AMediaCodec_queueInputBuffer(d->co, (size_t)i, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                d->in_end = 1;
            } else {
                AMediaCodec_queueInputBuffer(d->co, (size_t)i, 0, (size_t)n, (uint64_t)AMediaExtractor_getSampleTime(d->ex), 0);
                AMediaExtractor_advance(d->ex);
            }
        }
        AMediaCodecBufferInfo bi;
        ssize_t o = AMediaCodec_dequeueOutputBuffer(d->co, &bi, 10000);
        if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) { new_format(d); continue; }
        if (o < 0) {
            if (o != AMEDIACODEC_INFO_TRY_AGAIN_LATER && o != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) { w64_log("[mf] decoder error %d", (int)o); return -1; }
            if (++idle > 500) { w64_log("[mf] the decoder gives nothing"); return -1; }
            continue;
        }
        idle = 0;
        if (bi.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) d->out_end = 1;
        size_t cap = 0;
        uint8_t *b = bi.size > 0 ? AMediaCodec_getOutputBuffer(d->co, (size_t)o, &cap) : NULL;
        if (!b || bi.presentationTimeUs < d->skip_to - (d->video ? 0 : 5000)) { AMediaCodec_releaseOutputBuffer(d->co, (size_t)o, false); continue; }
        *pts = bi.presentationTimeUs;
        uint8_t *whole = b;
        b += bi.offset;
        if (!d->video) { d->held = o; *data = b; *size = (size_t)bi.size; return 1; }
        *data = d->pic; *size = d->pic_n;
        if (want && !d->plan) plan_of(d, (size_t)o, cap);
        if (want && d->plan == 1)
            picture(d->half, d->pic, d->w, d->h, whole + d->off[0], d->row[0], whole + d->off[1], whole + d->off[2], d->row[1], d->col[1]);
        else if (want) {
            int planar = d->color == 19;                    /* COLOR_FormatYUV420Planar; all others here are NV12 */
            size_t ylen = (size_t)d->stride * (size_t)d->slice;
            int cs = planar ? d->stride / 2 : d->stride, w = d->cw < d->w ? d->cw : d->w, h = d->ch < d->h ? d->ch : d->h;
            size_t need = ylen + (size_t)cs * (size_t)(h / 2) + (planar ? (size_t)cs * (size_t)(d->slice / 2) : 0);
            if (need > cap - (size_t)bi.offset + (size_t)d->stride) { if (!d->bad++) w64_log("[mf] a picture is smaller than its format says: %zu < %zu", cap, need); }
            else if (planar) picture(d->half, d->pic, w, h, b, d->stride, b + ylen, b + ylen + (size_t)cs * (size_t)(d->slice / 2), cs, 1);
            else picture(d->half, d->pic, w, h, b, d->stride, b + ylen, b + ylen + 1, cs, 2);
        }
        AMediaCodec_releaseOutputBuffer(d->co, (size_t)o, false);
        return 1;
    }
    return 0;
}

void mfd_close(mfd_t *d)
{
    if (!d) return;
    if (d->co) { drop_held(d); AMediaCodec_stop(d->co); AMediaCodec_delete(d->co); }
    if (d->ex) AMediaExtractor_delete(d->ex);
    if (d->fd >= 0) close(d->fd);
    free(d->pic);
    free(d);
}

#else   /* ---- a PC: ffmpeg ---- */

struct mfd { FILE *p; int fw, fh; char path[1024]; int video; mfd_info_t in; uint8_t *raw, *pic; size_t raw_n, pic_n; int64_t pos, base; const volatile int *stop; };

static int probe_file(const char *path, mfd_info_t *in)
{
    memset(in, 0, sizeof *in);
    char cmd[2300], l[512];
    snprintf(cmd, sizeof cmd, "ffprobe -v error -show_entries stream=codec_type,width,height,r_frame_rate,sample_rate,channels:format=duration -of default=nw=1 '%s' 2>/dev/null", path);
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    int a, b; double f;
    while (fgets(l, sizeof l, p)) {
        if (!strncmp(l, "codec_type=video", 16)) in->has_video = 1;
        else if (!strncmp(l, "codec_type=audio", 16)) in->has_audio = 1;
        else if (sscanf(l, "width=%d", &a) == 1) in->width = a;
        else if (sscanf(l, "height=%d", &a) == 1) in->height = a;
        else if (sscanf(l, "r_frame_rate=%d/%d", &a, &b) == 2 && a && b) in->fps = (double)a / b;
        else if (sscanf(l, "sample_rate=%d", &a) == 1) in->rate = a;
        else if (sscanf(l, "channels=%d", &a) == 1) in->channels = a;
        else if (sscanf(l, "duration=%lf", &f) == 1) in->duration_us = (int64_t)(f * 1e6);
    }
    pclose(p);
    return in->has_video || in->has_audio ? 0 : -1;
}
static void start(mfd_t *d, int64_t us)
{
    char cmd[2300];
    if (d->p) pclose(d->p);
    d->base = us; d->pos = 0;
    if (d->video) snprintf(cmd, sizeof cmd, "ffmpeg -v error -ss %f -i '%s' -an -f rawvideo -pix_fmt nv12 - 2>/dev/null", us / 1e6, d->path);
    else snprintf(cmd, sizeof cmd, "ffmpeg -v error -ss %f -i '%s' -vn -f s16le - 2>/dev/null", us / 1e6, d->path);
    d->p = popen(cmd, "r");
}
mfd_t *mfd_open(const char *path, int video, const volatile int *stop)
{
    mfd_t *d = calloc(1, sizeof *d);
    snprintf(d->path, sizeof d->path, "%s", path); d->video = video; d->stop = stop;
    if (mfd_probe(path, &d->in)) { free(d); return NULL; }
    d->fw = d->in.half ? d->in.width * 2 : d->in.width; d->fh = d->in.half ? d->in.height * 2 : d->in.height;
    d->raw_n = video ? (size_t)d->fw * (size_t)d->fh * 3 / 2 : (size_t)d->in.channels * 2 * 1024;
    d->pic_n = (size_t)((d->in.width + 15) & ~15) * 2 * (size_t)d->in.height;
    d->raw = malloc(d->raw_n); d->pic = malloc(d->pic_n + 1);
    start(d, 0);
    return d;
}
void mfd_seek(mfd_t *d, int64_t us) { start(d, us); }
int mfd_next(mfd_t *d, int64_t *pts, int want, uint8_t **data, size_t *size)
{
    if (*d->stop) return -1;
    size_t n = fread(d->raw, 1, d->raw_n, d->p);
    if (d->video ? n < d->raw_n : n == 0) return 0;
    if (d->video) {
        *pts = d->base + (int64_t)((double)d->pos++ * 1e6 / d->in.fps);
        if (want) picture(d->in.half, d->pic, d->fw, d->fh, d->raw, d->fw, d->raw + (size_t)d->fw * (size_t)d->fh, d->raw + (size_t)d->fw * (size_t)d->fh + 1, d->fw, 2);
        *data = d->pic; *size = d->pic_n;
    } else {
        *pts = d->base + d->pos * 1000000 / d->in.rate;
        d->pos += (int64_t)(n / (size_t)d->in.channels / 2);
        *data = d->raw; *size = n;
    }
    return 1;
}
void mfd_close(mfd_t *d) { if (d) { if (d->p) pclose(d->p); free(d->raw); free(d->pic); free(d); } }
#endif
