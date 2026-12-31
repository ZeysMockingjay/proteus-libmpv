// Plays a file through the libmpv render API, the way an app with an OpenGL window does,
// and prints what it cost as one line of JSON. There is no window: it draws into a texture.
//
//   renderbench [options] file [mpv-option=value ...]
//     --seconds N   stop after N seconds of measuring (default 6)
//     --warmup N    seconds before the measuring starts (default 1)
//     --wait N      seconds from the first picture to the first jump (default 0.3)
//     --prefetch N  open the file N seconds earlier, with the prefetch command
//     --pause N     seconds between two jumps (default 0.7)
//     --skip N      jump N seconds ahead each time, instead of all over the film
//     --size WxH    size of the picture that is drawn into (default 1920x1080)
//     --fast        play as fast as possible instead of in real time
//     --seeks N     measure N seeks instead of playing
//     --hash N      print a fingerprint of each of the first N pictures instead of measuring
//     --race N      the same for N pictures at full speed, while the graphics chip is far behind.
//                   Shows if a picture is overwritten while it is still being read.
//     --advanced    use MPV_RENDER_PARAM_ADVANCED_CONTROL (allows direct rendering)
//     --noblock     don't let mpv_render_context_render() wait for the time of the frame
//     --then FILE   play another file for two seconds afterwards, to test the change
//     --shot FILE   write a screenshot at the end, and close everything meanwhile
//     --renderer X  gpu or gpu-next (default: what mpv takes by itself)
//     --refresh N   draw at most N times a second, like a screen does (default: no limit)
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <gbm.h>
#include <math.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static double cpu(void)
{
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    return u.ru_utime.tv_sec + u.ru_stime.tv_sec + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) * 1e-6;
}
static double thread_cpu(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static void die(const char *what) { fprintf(stderr, "%s\n", what); exit(1); }
static int by_size(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return (d > 0) - (d < 0);
}
static double part(double *v, int n, double p)
{
    if (!n)
        return 0;
    qsort(v, n, sizeof(*v), by_size);
    return v[(int)lrint((n - 1) * p)];
}

static uint64_t fingerprint(const uint8_t *pixels, size_t n)
{
    uint64_t f = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) f = (f ^ ((const uint64_t *)pixels)[i]) * 1099511628211ull;
    return f;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake_up;
static bool redraw, events;
static void on_redraw(void *p) { pthread_mutex_lock(&lock); redraw = true; pthread_cond_signal(&wake_up); pthread_mutex_unlock(&lock); }
static void on_event(void *p) { pthread_mutex_lock(&lock); events = true; pthread_cond_signal(&wake_up); pthread_mutex_unlock(&lock); }
static void *proc(void *ctx, const char *name) { return (void *)eglGetProcAddress(name); }

int main(int argc, char **argv)
{
    double seconds = 6, warmup = 1, refresh = 0, pause_s = 0.7, wait_s = 0.3, skip = 0, ahead = -1, t_last = 0, t_hold = 0;
    int w = 1920, h = 1080, seeks = 0, hashes = 0, race = 0, advanced = 0, block = 1, fast = 0, a = 1;
    const char *renderer = NULL, *then = NULL, *shot = NULL;
    for (; a < argc && !strncmp(argv[a], "--", 2); a++) {
        const char *o = argv[a] + 2;
        if (!strcmp(o, "fast")) fast = 1;
        else if (!strcmp(o, "advanced")) advanced = 1;
        else if (!strcmp(o, "noblock")) block = 0;
        else if (a + 1 >= argc) die("missing value");
        else if (!strcmp(o, "seconds")) seconds = atof(argv[++a]);
        else if (!strcmp(o, "warmup")) warmup = atof(argv[++a]);
        else if (!strcmp(o, "pause")) pause_s = atof(argv[++a]);
        else if (!strcmp(o, "prefetch")) ahead = atof(argv[++a]);
        else if (!strcmp(o, "wait")) wait_s = atof(argv[++a]);
        else if (!strcmp(o, "skip")) skip = atof(argv[++a]);
        else if (!strcmp(o, "refresh")) refresh = atof(argv[++a]);
        else if (!strcmp(o, "renderer")) renderer = argv[++a];
        else if (!strcmp(o, "then")) then = argv[++a];
        else if (!strcmp(o, "shot")) shot = argv[++a];
        else if (!strcmp(o, "size")) sscanf(argv[++a], "%dx%d", &w, &h);
        else if (!strcmp(o, "seeks")) seeks = atoi(argv[++a]);
        else if (!strcmp(o, "hash")) hashes = atoi(argv[++a]);
        else if (!strcmp(o, "race")) race = atoi(argv[++a]), fast = 1;
        else die("unknown option");
    }
    if (a >= argc)
        die("no file");
    // The list of drawing steps is only available in this mode
    bool steps = getenv("BENCH_STEPS") && *getenv("BENCH_STEPS");
    bool passes = getenv("BENCH_PASSES") && *getenv("BENCH_PASSES");
    if (passes) advanced = 1;
    const char *file = argv[a++];
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&wake_up, &attr);

    const char *node = getenv("RENDER_NODE") ? getenv("RENDER_NODE") : "/dev/dri/renderD128";
    int card = open(node, O_RDWR | O_CLOEXEC);
    // A second one for the decoder. With a shared one, OpenGL would free buffers that VA-API still uses.
    int decoder_card = open(node, O_RDWR | O_CLOEXEC);
    struct gbm_device *gbm = card >= 0 ? gbm_create_device(card) : NULL;
    EGLDisplay dpy = gbm ? eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL) : EGL_NO_DISPLAY;
    if (!eglInitialize(dpy, NULL, NULL)) die("no EGL");
    eglBindAPI(EGL_OPENGL_API);
    EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL);
    if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) die("no OpenGL");
    GLuint tex, fbo;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    // One texture for each picture, and two big ones to keep the graphics chip busy
    GLuint *race_fbo = calloc(race + 2, sizeof(*race_fbo));
    for (int n = 0; race && n < race + 2; n++) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, n < race ? w : 4096, n < race ? h : 4096, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glGenFramebuffers(1, &race_fbo[n]);
        glBindFramebuffer(GL_FRAMEBUFFER, race_fbo[n]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    int raced = 0;

    double t0 = now();
    mpv_handle *mpv = mpv_create();
    if (!mpv) die("no mpv");
    const char *defaults[][2] = {
        {"vo", "libmpv"}, {"ao", "null"}, {"config", "no"}, {"osd-level", "0"}, {"ytdl", "no"},
        {"video-timing-offset", "0"}, {"hwdec-codecs", "all"}, {"demuxer-mkv-probe-start-time", "no"},
        {"keep-open", "yes"}, {"hr-seek", "no"},
    };
    for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++)
        mpv_set_option_string(mpv, defaults[i][0], defaults[i][1]);
    if (fast) {
        mpv_set_option_string(mpv, "untimed", "yes");
        mpv_set_option_string(mpv, "audio", "no");
        mpv_set_option_string(mpv, "framedrop", "no");
        mpv_set_option_string(mpv, "loop-file", "inf");
    }
    if (race)
        mpv_set_option_string(mpv, "dither", "no");
    if (hashes) {
        mpv_set_option_string(mpv, "pause", "yes");
        mpv_set_option_string(mpv, "audio", "no");
        mpv_set_option_string(mpv, "framedrop", "no");
        mpv_set_option_string(mpv, "dither", "no");
    }
    for (; a < argc; a++) {
        char *eq = strchr(argv[a], '=');
        if (!eq) die("options look like name=value");
        *eq = 0;
        if (mpv_set_option_string(mpv, argv[a], eq + 1) < 0) die(argv[a]);
    }
    if (getenv("BENCH_LOG") && *getenv("BENCH_LOG"))
        mpv_request_log_messages(mpv, getenv("BENCH_LOG"));
    if (mpv_initialize(mpv) < 0) die("mpv did not start");
    mpv_set_wakeup_callback(mpv, on_event, NULL);
    double t_init = now() - t0;

    mpv_opengl_init_params gl = {proc, NULL};
    mpv_opengl_drm_params_v2 drm = {.fd = -1, .crtc_id = -1, .connector_id = -1, .render_fd = decoder_card};
    mpv_render_param create[] = {
        {MPV_RENDER_PARAM_API_TYPE, MPV_RENDER_API_TYPE_OPENGL},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl},
        {MPV_RENDER_PARAM_DRM_DISPLAY_V2, &drm},
        {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced},
        // mpv before 2.7 doesn't know it and would refuse to start
        {renderer ? 23 /* MPV_RENDER_PARAM_RENDERER */ : 0, (void *)renderer},
        {0}};
    mpv_render_context *rc;
    double t1 = now();
    if (mpv_render_context_create(&rc, mpv, create) < 0) die("no render context");
    mpv_render_context_set_update_callback(rc, on_redraw, NULL);
    double t_context = now() - t1;

    if (ahead >= 0) {
        const char *start = NULL;
        for (int n = 1; n < argc; n++) if (!strcmp(argv[n], "start")) start = argv[n] + 6;  // "=" was replaced above
        if (mpv_command(mpv, (const char *[]){"prefetch", file, "4MiB", start, NULL}) < 0) die("prefetch failed");
        usleep(ahead * 1e6);
    }
    double t_load = now(), t_sound = 0, t_first = 0, t_start = 0, c_start = 0, r_start = 0, t_seek = 0, last = 0;
    const char *cmd[] = {"loadfile", file, NULL};
    mpv_command_async(mpv, 0, cmd);

    enum { MAX = 100000 };
    static double render_ms[MAX], gpu_ms[MAX], gaps[MAX], seek_ms[1000];
    // Two time stamps for each picture. mpv has its own GL_TIME_ELAPSED queries, and those can't be nested.
    static GLuint queries[128];
    glGenQueries(128, queries);
    int frames = 0, gpu_n = 0, q_in = 0, q_out = 0, seek_n = 0, gaps_n = 0, done = 0, hashed = 0;
    bool seeking = false, sought = false, held = false, playing = false, failed = false, stepping = false;
    double duration = 0, t_hash = 0;
    uint8_t *pixels = hashes ? malloc(w * h * 4) : NULL;
    int64_t drops0 = 0, late0 = 0, dec0 = 0;

    while (!done) {
        pthread_mutex_lock(&lock);
        struct timespec until;
        clock_gettime(CLOCK_MONOTONIC, &until);
        until.tv_nsec += seeks || hashes ? 20000000 : 200000000;
        if (until.tv_nsec >= 1000000000) until.tv_sec++, until.tv_nsec -= 1000000000;
        while (!redraw && !events)
            if (pthread_cond_timedwait(&wake_up, &lock, &until)) break;
        bool draw = redraw, ev = events;
        redraw = events = false;
        pthread_mutex_unlock(&lock);

        if (ev) {
            for (mpv_event *e; (e = mpv_wait_event(mpv, 0))->event_id;) {
                // Both sound and picture are ready, and the sound output was told to begin
                if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && !t_sound) t_sound = now() - t_load;
                if (steps && (!t_first || seeking)) fprintf(stderr, "%6.1f  %s\n", (now() - (seeking ? t_seek : t_load)) * 1e3, mpv_event_name(e->event_id));
                if (e->event_id == MPV_EVENT_PLAYBACK_RESTART) {
                    playing = true;
                    t_hash = now() + 0.2;
                }
                if (e->event_id == MPV_EVENT_SEEK && seeking) sought = true;
                if (e->event_id == MPV_EVENT_GET_PROPERTY_REPLY && !e->error)
                    fprintf(stderr, "%s\n", *(char **)((mpv_event_property *)e->data)->data);
                if (e->event_id == MPV_EVENT_LOG_MESSAGE) {
                    mpv_event_log_message *m = e->data;
                    fprintf(stderr, "[%s] %s", m->prefix, m->text);
                }
                if (e->event_id == MPV_EVENT_END_FILE) {
                    mpv_event_end_file *f = e->data;
                    if (f->reason == MPV_END_FILE_REASON_ERROR) failed = true;
                    done = 1;
                }
            }
        }
        if (draw) {
            uint64_t flags = mpv_render_context_update(rc);
            if (!advanced) flags = MPV_RENDER_UPDATE_FRAME;
            if (flags & MPV_RENDER_UPDATE_FRAME) {
                mpv_opengl_fbo target = {fbo, w, h, 0};
                int flip = 0;
                mpv_render_param params[] = {
                    {MPV_RENDER_PARAM_OPENGL_FBO, &target}, {MPV_RENDER_PARAM_FLIP_Y, &flip},
                    {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block}, {0}};
                mpv_render_frame_info info = {0};
                mpv_render_context_get_info(rc, (mpv_render_param){MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});
                bool picture = (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) && !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW);
                bool ask = q_in - q_out < 60;
                if (race && picture && raced < race) {
                    target.fbo = race_fbo[raced++];
                    for (int n = 0; n < 4; n++) {
                        glBindFramebuffer(GL_READ_FRAMEBUFFER, race_fbo[race + n % 2]);
                        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, race_fbo[race + !(n % 2)]);
                        glBlitFramebuffer(0, 0, 4096, 4096, 1, 1, 4095, 4095, GL_COLOR_BUFFER_BIT, GL_LINEAR);
                    }
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                }
                if (ask) glQueryCounter(queries[q_in % 64 * 2], GL_TIMESTAMP);
                double before = now();
                mpv_render_context_render(rc, params);
                double after = now();
                if (ask) glQueryCounter(queries[q_in++ % 64 * 2 + 1], GL_TIMESTAMP);
                glFlush();
                if (steps && (!t_first || seeking)) fprintf(stderr, "%6.1f  drawing took %.1f, picture: %d, flags %d\n", (after - (seeking ? t_seek : t_load)) * 1e3, (after - before) * 1e3, picture, (int)info.flags);
                if (picture && !race && (!t_first || sought)) {
                    glFinish();     // the picture is only there once the graphics chip is done
                    if (!t_first) {
                        t_first = now() - t_load;
                        if (steps) fprintf(stderr, "%6.1f  the graphics chip is done\n", t_first * 1e3);
                    } else {
                        seeking = sought = false;
                        t_last = now();
                        held = false;
                        mpv_set_property_async(mpv, 0, "pause", MPV_FORMAT_FLAG, &(int){0});
                        seek_ms[seek_n++] = (t_last - t_seek) * 1e3;
                    }
                }
                if (t_start && frames < MAX) {
                    render_ms[frames++] = (after - before) * 1e3;
                    if (last) gaps[gaps_n++] = (after - last) * 1e3;
                }
                last = after;
                while (q_out < q_in) {
                    GLint ready = 0;
                    glGetQueryObjectiv(queries[q_out % 64 * 2 + 1], GL_QUERY_RESULT_AVAILABLE, &ready);
                    if (!ready) break;
                    GLuint64 from = 0, to = 0;
                    glGetQueryObjectui64v(queries[q_out % 64 * 2], GL_QUERY_RESULT, &from);
                    glGetQueryObjectui64v(queries[q_out++ % 64 * 2 + 1], GL_QUERY_RESULT, &to);
                    if (t_start && gpu_n < MAX) gpu_ms[gpu_n++] = (to - from) * 1e-6;
                }
                if (picture && playing && stepping) stepping = false, t_hash = now() + 0.03;
                if (refresh) {
                    static double next;
                    double t = now();
                    next = fmax(next + 1 / refresh, t);
                    if (next - t > 0) usleep((next - t) * 1e6);
                }
            }
        }
        double t = now();
        if (t - t_load > 20 && !t_first && !raced) failed = true, done = 1;
        if (race && raced == race) {
            double behind = now();
            glFinish();
            behind = now() - behind;
            pixels = malloc(w * h * 4);
            for (int n = 0; n < race; n++) {
                glBindFramebuffer(GL_FRAMEBUFFER, race_fbo[n]);
                glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
                printf("%03d %016llx\n", n, (unsigned long long)fingerprint(pixels, (size_t)w * h / 2));
            }
            printf("{\"ok\":true,\"behind_ms\":%.0f,\"took_ms\":%.0f}\n", behind * 1e3, (now() - t_load) * 1e3);
            break;
        }
        if (hashes && playing && !stepping && t > t_hash) {
            // One step at a time, and only once its picture was drawn, or the time doesn't fit the picture
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            double pos = 0;
            mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &pos);
            printf("%.3f %016llx\n", pos, (unsigned long long)fingerprint(pixels, (size_t)w * h / 2));
            if (getenv("BENCH_DUMP") && *getenv("BENCH_DUMP")) {
                char name[512];
                snprintf(name, sizeof(name), "%s-%03d.rgba", getenv("BENCH_DUMP"), hashed);
                FILE *o = fopen(name, "wb");
                fwrite(pixels, 4, (size_t)w * h, o);
                fclose(o);
            }
            if (++hashed >= hashes) done = 1;
            const char *step[] = {"frame-step", NULL};
            stepping = true;
            mpv_command_async(mpv, 0, step);
        }
        if (!t_first || hashes) continue;
        if (seeks) {
            if (!duration) mpv_get_property(mpv, "duration", MPV_FORMAT_DOUBLE, &duration);
            if (seek_n >= seeks) done = 1;
            else if (!seeking && !held && t - t_load > t_first + wait_s && t - t_last > pause_s) {
                // Hold the film first, or a picture from before the jump could be taken for the new one
                mpv_set_property_async(mpv, 0, "pause", MPV_FORMAT_FLAG, &(int){1});
                held = true, t_hold = t;
            } else if (!seeking && held && t - t_hold > 0.15) {
                char to[32];
                snprintf(to, sizeof(to), "%.3f", skip ? skip : duration * (0.05 + 0.85 * fmod(seek_n * 0.618034 + 0.3, 1)));
                const char *seek[] = {"seek", to, skip ? "relative" : "absolute", NULL};
                seeking = true;
                t_seek = now();
                mpv_command_async(mpv, 0, seek);
            }
            if (seeking && t - t_seek > 10) failed = true, done = 1;
        } else if (!t_start && t - t_load > t_first + warmup) {
            void (*sample)(void) = dlsym(RTLD_DEFAULT, "sampler_begin");
            if (sample) sample();
            t_start = t, c_start = cpu(), r_start = thread_cpu();
            mpv_get_property(mpv, "frame-drop-count", MPV_FORMAT_INT64, &drops0);
            mpv_get_property(mpv, "decoder-frame-drop-count", MPV_FORMAT_INT64, &dec0);
            mpv_get_property(mpv, "vo-delayed-frame-count", MPV_FORMAT_INT64, &late0);
        } else if (passes && t_start && t - t_start > seconds - 0.5) {
            passes = false;
            mpv_get_property_async(mpv, 0, "vo-passes", MPV_FORMAT_OSD_STRING);
        } else if (t_start && t - t_start > seconds) {
            done = 1;
        }
    }
    double took = now() - t_start, used = cpu() - c_start, drew = thread_cpu() - r_start;
    if (!hashes && !race) {
        int64_t drops = 0, late = 0, dec = 0;
        mpv_get_property(mpv, "frame-drop-count", MPV_FORMAT_INT64, &drops);
        mpv_get_property(mpv, "decoder-frame-drop-count", MPV_FORMAT_INT64, &dec);
        mpv_get_property(mpv, "vo-delayed-frame-count", MPV_FORMAT_INT64, &late);
        char *hw = mpv_get_property_string(mpv, "hwdec-current");
        struct rusage u;
        getrusage(RUSAGE_SELF, &u);
        printf("{\"ok\":%s,\"hwdec\":\"%s\",\"init_ms\":%.1f,\"context_ms\":%.1f,\"first_ms\":%.1f", failed ? "false" : "true",
               hw ? hw : "", t_init * 1e3, t_context * 1e3, t_first * 1e3);
        if (seeks) {
            printf(",\"seek_ms\":%.1f,\"seek_p90_ms\":%.1f", part(seek_ms, seek_n, .5), part(seek_ms, seek_n, .9));
        } else if (t_start) {
            printf(",\"fps\":%.2f,\"cpu_percent\":%.1f,\"cpu_ms_per_frame\":%.2f,\"draw_thread_ms\":%.2f,\"gpu_ms\":%.2f,\"render_ms\":%.2f,\"render_p99_ms\":%.2f"
                   ",\"gap_p50_ms\":%.2f,\"gap_p99_ms\":%.2f,\"dropped\":%lld,\"late\":%lld",
                   frames / took, used / took * 100, used / (frames ? frames : 1) * 1e3, drew / (frames ? frames : 1) * 1e3,
                   part(gpu_ms, gpu_n, .5), part(render_ms, frames, .5), part(render_ms, frames, .99),
                   part(gaps, gaps_n, .5), part(gaps, gaps_n, .99), (long long)(drops - drops0 + dec - dec0), (long long)(late - late0));
        }
        if (t_sound) printf(",\"sound_ms\":%.1f", t_sound * 1e3);
        printf(",\"memory_mb\":%.0f}\n", u.ru_maxrss / 1024.0);
    }
    if (then) {     // another film with the same render context
        mpv_command(mpv, (const char *[]){"loadfile", then, NULL});
        for (double end = now() + 2; now() < end;) {
            mpv_render_context_update(rc);
            mpv_render_context_render(rc, (mpv_render_param[]){
                {MPV_RENDER_PARAM_OPENGL_FBO, &(mpv_opengl_fbo){fbo, w, h, 0}}, {0}});
            glFinish();
            for (mpv_event *e; (e = mpv_wait_event(mpv, 0))->event_id;)
                if (e->event_id == MPV_EVENT_LOG_MESSAGE)
                    fprintf(stderr, "[%s] %s", ((mpv_event_log_message *)e->data)->prefix, ((mpv_event_log_message *)e->data)->text);
        }
    }
    if (shot) {     // is still being written while everything is closed
        mpv_command_async(mpv, 0, (const char *[]){"screenshot-to-file", shot, "video", NULL});
        usleep(30000);
    }
    mpv_render_context_free(rc);
    mpv_terminate_destroy(mpv);
    return failed;
}
