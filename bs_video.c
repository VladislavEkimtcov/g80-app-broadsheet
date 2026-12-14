/* bs_video.c — Non-blocking gst-launch-0.10 MP4 playback with mix -> xv -> x fallback ladder. */
#include "bs_video.h"
#include "g80app.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef G80_TARGET
#include <X11/Xlib.h>
#include <sys/prctl.h>
#endif

static const char *const RUNGS[3] = {"mix", "xv", "x"};
#define FAST_FAIL_MS 2500

struct bs_video {
    bs_vid_state state;
    char path[600];
    char error_msg[256];
    int headless;
    int width;
    int height;

    int first_rung;
    int cur_rung;
    int use_audio;
    int audio_tried;

    pid_t pid;
    uint64_t started_ms;
    uint64_t stop_req_ms;

#ifdef G80_TARGET
    Display *dpy;
    Window host_wid;
    Window child_wid;
    Window root;
    Window *base_wins;
    unsigned int nbase_wins;
#endif
};

static uint64_t mono_ms_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000);
}

#ifdef G80_TARGET
static int ignore_x_err(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

static void x_open_helper(bs_video *v)
{
    if (v->dpy) return;
    v->dpy = XOpenDisplay(NULL);
    if (v->dpy) {
        XSetErrorHandler(ignore_x_err);
        v->root = DefaultRootWindow(v->dpy);
    }
}

static void x_snapshot_base(bs_video *v)
{
    free(v->base_wins);
    v->base_wins = NULL;
    v->nbase_wins = 0;
    if (!v->dpy) return;
    Window r, p;
    Window *kids = NULL;
    unsigned int n = 0;
    if (XQueryTree(v->dpy, v->root, &r, &p, &kids, &n) && kids) {
        if (n > 0) {
            v->base_wins = malloc(n * sizeof(Window));
            if (v->base_wins) {
                memcpy(v->base_wins, kids, n * sizeof(Window));
                v->nbase_wins = n;
            }
        }
        XFree(kids);
    }
}

static int in_base_wins(const bs_video *v, Window w)
{
    for (unsigned int i = 0; i < v->nbase_wins; i++) {
        if (v->base_wins[i] == w) return 1;
    }
    return 0;
}

static void x_ensure_child(bs_video *v, unsigned long host_wid)
{
    if (!v->dpy || !host_wid) return;
    if (v->child_wid && v->host_wid == (Window)host_wid) return;
    if (v->child_wid) {
        XDestroyWindow(v->dpy, v->child_wid);
        v->child_wid = 0;
    }
    v->host_wid = (Window)host_wid;
    v->child_wid = XCreateSimpleWindow(v->dpy, v->host_wid, 0, 0,
                                       (unsigned)v->width, (unsigned)v->height, 0, 0, 0);
    XMapWindow(v->dpy, v->child_wid);
    XFlush(v->dpy);
}

static void x_destroy_child(bs_video *v)
{
    if (v->dpy && v->child_wid) {
        XDestroyWindow(v->dpy, v->child_wid);
        XFlush(v->dpy);
        v->child_wid = 0;
    }
}

static void x_raise_sinks(bs_video *v)
{
    if (!v->dpy || strcmp(RUNGS[v->cur_rung], "mix") == 0) return;
    Window r, p;
    Window *kids = NULL;
    unsigned int n = 0;
    if (!XQueryTree(v->dpy, v->root, &r, &p, &kids, &n) || !kids) return;
    for (unsigned int i = 0; i < n; i++) {
        Window w = kids[i];
        if (w == v->host_wid || w == v->child_wid || in_base_wins(v, w)) continue;
        XWindowAttributes wa;
        if (!XGetWindowAttributes(v->dpy, w, &wa)) continue;
        if (wa.map_state != IsViewable) continue;
        /* Place below launcher's 93 px header */
        XMoveResizeWindow(v->dpy, w, 0, 93, (unsigned)v->width, (unsigned)v->height);
        XRaiseWindow(v->dpy, w);
    }
    XFree(kids);
    XFlush(v->dpy);
}
#endif

bs_video *bs_video_new(void)
{
    bs_video *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->state = BS_VID_IDLE;
    v->use_audio = 1;
    const char *pref = getenv("BROADSHEET_DECODER");
    if (pref) {
        for (int i = 0; i < 3; i++) {
            if (strcmp(pref, RUNGS[i]) == 0) { v->first_rung = i; break; }
        }
    }
    return v;
}

void bs_video_free(bs_video *v)
{
    if (!v) return;
    bs_video_stop_now(v);
#ifdef G80_TARGET
    free(v->base_wins);
    if (v->dpy) XCloseDisplay(v->dpy);
#endif
    free(v);
}

int bs_video_build_cmd(const char *rung, const char *path, unsigned long wid, int width, int height,
                       int audio, char **argv, int cap, char *buf, size_t bufcap)
{
    if (!rung || !path || !argv || cap < 24 || !buf || bufcap < 256) return -1;
    int argc = 0;
    size_t boff = 0;
#define PUSH(s) do { if (argc + 1 >= cap) return -1; argv[argc++] = (char *)(s); } while (0)
#define PUSHF(...) do { \
    if (argc + 1 >= cap || boff >= bufcap) return -1; \
    int _n = snprintf(buf + boff, bufcap - boff, __VA_ARGS__); \
    if (_n < 0 || (size_t)_n >= bufcap - boff) return -1; \
    argv[argc++] = buf + boff; \
    boff += (size_t)_n + 1; \
} while (0)

    PUSH("gst-launch-0.10");
    PUSH("filesrc");
    PUSHF("location=%s", path);
    PUSH("!");
    PUSH("qtdemux");
    PUSH("name=d");

    if (strcmp(rung, "mix") == 0) {
        PUSH("d.video_00"); PUSH("!"); PUSH("queue"); PUSH("!");
        PUSH("h264parse"); PUSH("!"); PUSH("MixVideoDecoderH264"); PUSH("!");
        PUSH("MixVideoSink"); PUSH("sync=true");
        if (wid) PUSHF("WID=%lu", wid);
    } else if (strcmp(rung, "xv") == 0) {
        PUSH("d.video_00"); PUSH("!"); PUSH("queue"); PUSH("!");
        PUSH("ffdec_h264"); PUSH("!"); PUSH("videoscale"); PUSH("!");
        PUSHF("video/x-raw-yuv,width=%d,height=%d", width, height);
        PUSH("!"); PUSH("xvimagesink"); PUSH("sync=true");
    } else {
        PUSH("d.video_00"); PUSH("!"); PUSH("queue"); PUSH("!");
        PUSH("ffdec_h264"); PUSH("!"); PUSH("videoscale"); PUSH("!");
        PUSH("ffmpegcolorspace"); PUSH("!");
        PUSHF("video/x-raw-rgb,width=%d,height=%d", width, height);
        PUSH("!"); PUSH("ximagesink"); PUSH("sync=true");
    }

    if (audio) {
        PUSH("d.audio_00"); PUSH("!"); PUSH("queue"); PUSH("!");
        PUSH("faad"); PUSH("!"); PUSH("audioconvert"); PUSH("!");
        PUSH("audioresample"); PUSH("!"); PUSH("alsasink"); PUSH("sync=true");
    }
    argv[argc] = NULL;
#undef PUSH
#undef PUSHF
    return argc;
}

static int spawn_current(bs_video *v)
{
    if (v->cur_rung >= 3) {
        v->state = BS_VID_ERROR;
        snprintf(v->error_msg, sizeof v->error_msg, "No working video decoder on this unit.");
        return -1;
    }
    if (v->headless) {
        v->state = BS_VID_PLAYING;
        v->started_ms = mono_ms_now();
        return 0;
    }

    const char *rung = RUNGS[v->cur_rung];
    const char *env_a = getenv("BROADSHEET_AUDIO");
    int use_a = v->audio_tried && (strcmp(rung, "mix") == 0 || (env_a && strcmp(env_a, "1") == 0));

    unsigned long wid = 0;
#ifdef G80_TARGET
    wid = (unsigned long)(v->child_wid ? v->child_wid : v->host_wid);
#endif
    char *argv[48];
    char buf[1024];
    if (bs_video_build_cmd(rung, v->path, wid, v->width, v->height, use_a, argv, 48, buf, sizeof buf) < 0) {
        v->state = BS_VID_ERROR;
        snprintf(v->error_msg, sizeof v->error_msg, "Video command too long.");
        return -1;
    }

    g80_log("video: starting rung=%s audio=%d path=%s", rung, use_a, v->path);
    pid_t pid = fork();
    if (pid < 0) {
        g80_log("video: fork failed: %s", strerror(errno));
        v->cur_rung++;
        return spawn_current(v);
    }
    if (pid == 0) {
#ifdef G80_TARGET
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }
        execvp("gst-launch-0.10", argv);
        _exit(127);
    }
    v->pid = pid;
    v->started_ms = mono_ms_now();
    v->state = BS_VID_PLAYING;
    return 0;
}

int bs_video_start(bs_video *v, const char *path, unsigned long host_wid, int width, int height,
                   int headless)
{
    if (!v) return -1;
    bs_video_stop_now(v);
    struct stat sb;
    if (!path || !*path || stat(path, &sb) != 0 || !S_ISREG(sb.st_mode)) {
        v->state = BS_VID_ERROR;
        snprintf(v->error_msg, sizeof v->error_msg, "Video file not found on card.");
        return -1;
    }
    snprintf(v->path, sizeof v->path, "%s", path);
    v->headless = headless;
    v->width = width > 0 ? width : 1280;
    v->height = height > 0 ? height : 563;
    v->cur_rung = v->first_rung;
    v->audio_tried = v->use_audio;
    v->error_msg[0] = 0;

#ifdef G80_TARGET
    if (!headless) {
        x_open_helper(v);
        x_ensure_child(v, host_wid);
        x_snapshot_base(v);
    }
#else
    (void)host_wid;
#endif
    return spawn_current(v);
}

bs_vid_state bs_video_tick(bs_video *v)
{
    if (!v) return BS_VID_IDLE;
    if (v->state != BS_VID_PLAYING && v->state != BS_VID_STOPPING) return v->state;
    if (v->headless) return v->state;

    if (v->pid > 0) {
        int status = 0;
        pid_t r = waitpid(v->pid, &status, WNOHANG);
        if (r == v->pid || (r < 0 && errno == ECHILD)) {
            uint64_t elapsed = mono_ms_now() - v->started_ms;
            int rc = (r == v->pid && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
            g80_log("video: rung=%s exited rc=%d in %llu ms",
                    RUNGS[v->cur_rung < 3 ? v->cur_rung : 2], rc, (unsigned long long)elapsed);
            v->pid = 0;
            if (v->state == BS_VID_STOPPING) {
#ifdef G80_TARGET
                x_destroy_child(v);
#endif
                v->state = BS_VID_IDLE;
                return v->state;
            }
            if (rc == 0 && elapsed >= 2000) {
#ifdef G80_TARGET
                x_destroy_child(v);
#endif
                v->state = BS_VID_FINISHED;
                return v->state;
            }
            /* Fast fail -> retry without audio, then next rung */
            const char *env_a = getenv("BROADSHEET_AUDIO");
            const char *rung = RUNGS[v->cur_rung];
            if (v->audio_tried && (strcmp(rung, "mix") == 0 || (env_a && strcmp(env_a, "1") == 0))) {
                v->audio_tried = 0;
                spawn_current(v);
                return v->state;
            }
            v->cur_rung++;
            v->audio_tried = v->use_audio;
            if (v->cur_rung < 3) {
                spawn_current(v);
                return v->state;
            }
#ifdef G80_TARGET
            x_destroy_child(v);
#endif
            v->state = BS_VID_ERROR;
            snprintf(v->error_msg, sizeof v->error_msg, "Video playback failed (rc %d).", rc);
            return v->state;
        }
        if (v->state == BS_VID_STOPPING) {
            if (mono_ms_now() - v->stop_req_ms >= 1500) {
                kill(v->pid, SIGKILL);
            }
            return v->state;
        }
#ifdef G80_TARGET
        x_raise_sinks(v);
#endif
    }
    return v->state;
}

void bs_video_stop_async(bs_video *v)
{
    if (!v) return;
    if (v->headless) {
        v->state = BS_VID_IDLE;
        return;
    }
    if (v->pid > 0) {
        v->state = BS_VID_STOPPING;
        v->stop_req_ms = mono_ms_now();
        kill(v->pid, SIGINT);
    } else {
#ifdef G80_TARGET
        x_destroy_child(v);
#endif
        v->state = BS_VID_IDLE;
    }
}

void bs_video_stop_now(bs_video *v)
{
    if (!v) return;
    if (v->pid > 0) {
        kill(v->pid, SIGKILL);
        for (int i = 0; i < 10; i++) {
            int st = 0;
            pid_t r = waitpid(v->pid, &st, WNOHANG);
            if (r == v->pid || (r < 0 && errno == ECHILD)) { v->pid = 0; break; }
            usleep(10000);
        }
        v->pid = 0;
    }
#ifdef G80_TARGET
    x_destroy_child(v);
#endif
    if (v->state == BS_VID_PLAYING || v->state == BS_VID_STOPPING) v->state = BS_VID_IDLE;
}

bs_vid_state bs_video_state(const bs_video *v) { return v ? v->state : BS_VID_IDLE; }
const char *bs_video_error(const bs_video *v) { return v ? v->error_msg : ""; }
const char *bs_video_rung(const bs_video *v) { return (v && v->cur_rung < 3) ? RUNGS[v->cur_rung] : ""; }
