/* mf_decode.c: one stream of a video file, decoded: pictures as YUY2 (rows of align16(width) * 2 bytes), sound as 16 bit PCM. */
#ifndef MF_DECODE_H
#define MF_DECODE_H
#include <stdint.h>
#include <stddef.h>
typedef struct {
    int has_video, has_audio;
    int width, height, rate, channels;
    double fps;
    int64_t duration_us;
    int half;                 /* given out at half its width and height (more would not be seen on this screen) */
} mfd_info_t;
typedef struct mfd mfd_t;
int    mfd_probe(const char *path, mfd_info_t *info);                          /* 0: a file we can play */
mfd_t *mfd_open(const char *path, int video, const volatile int *stop);
void   mfd_seek(mfd_t *d, int64_t us);
int    mfd_next(mfd_t *d, int64_t *pts_us, int want, uint8_t **data, size_t *size);
                /* 1: a piece (data belongs to d, until the next call); 0: the end; -1: stopped or an error.
                 * want 0: only the time matters (a late picture that nobody will see) */
void   mfd_close(mfd_t *d);
#endif
