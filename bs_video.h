/* bs_video.h — Non-blocking gst-launch-0.10 MP4 player (mix -> xv -> x rung ladder). */
#ifndef BS_VIDEO_H
#define BS_VIDEO_H

#include <sys/types.h>

typedef enum {
    BS_VID_IDLE = 0,
    BS_VID_PLAYING,
    BS_VID_STOPPING,
    BS_VID_FINISHED,
    BS_VID_ERROR
} bs_vid_state;

typedef struct bs_video bs_video;

bs_video *bs_video_new(void);
void bs_video_free(bs_video *v);

/* Build gst-launch-0.10 argv into argv[0..cap-1] (NUL-terminated); returns argc, or -1 if cap too small.
 * Note: caller owns nothing; strings in argv point into buf[bufcap] or static literals. */
int bs_video_build_cmd(const char *rung, const char *path, unsigned long wid, int width, int height,
                       int audio, char **argv, int cap, char *buf, size_t bufcap);

/* Start non-blocking playback of path inside host_wid (0 in headless). Returns 0 on launch, -1 on error. */
int bs_video_start(bs_video *v, const char *path, unsigned long host_wid, int width, int height,
                   int headless);

/* Non-blocking poll: reaps finished process, handles fast-fail fallback, repositions xv/x sink windows. */
bs_vid_state bs_video_tick(bs_video *v);

/* Request non-blocking stop (SIGINT -> SIGKILL after 1.5 s in tick). */
void bs_video_stop_async(bs_video *v);

/* Immediate stop for on_quit (SIGKILL + short reap <= 100 ms + destroy X child). */
void bs_video_stop_now(bs_video *v);

bs_vid_state bs_video_state(const bs_video *v);
const char *bs_video_error(const bs_video *v);
const char *bs_video_rung(const bs_video *v);

#endif
