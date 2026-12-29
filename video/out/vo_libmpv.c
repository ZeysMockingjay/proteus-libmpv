#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavutil/buffer.h>

#include "mpv_talloc.h"
#include "common/common.h"
#include "misc/bstr.h"
#include "misc/dispatch.h"
#include "common/msg.h"
#include "options/m_config.h"
#include "options/options.h"
#include "aspect.h"
#include "dr_helper.h"
#include "vo.h"
#include "video/mp_image.h"
#include "sub/osd.h"
#include "osdep/threads.h"
#include "osdep/timer.h"

#include "common/global.h"
#include "player/client.h"

#include "libmpv.h"

#if HAVE_MACOS_COCOA_CB
#include "osdep/mac/app_bridge.h"
#endif

/*
 * mpv_render_context is managed by the host application - the host application
 * can access it any time, even if the VO is destroyed (or not created yet).
 *
 * - the libmpv user can mix render API and normal API; thus render API
 *   functions can wait on the core, but not the reverse
 * - the core does blocking calls into the VO thread, thus the VO functions
 *   can't wait on the user calling the API functions
 * - to make video timing work like it should, the VO thread waits on the
 *   render API user anyway, and the (unlikely) deadlock is avoided with
 *   a timeout
 *
 *  Locking:  mpv core > VO > mpv_render_context.lock > mp_client_api.lock
 *              > mpv_render_context.update_lock
 *  And: render thread > VO (wait for present)
 *       VO > render thread (wait for present done, via timeout)
 *
 *  Locking gets more complex with advanced_control enabled. Use
 *  mpv_render_context.dispatch with care; synchronous calls can add lock
 *  dependencies.
 */

struct vo_priv {
    struct mpv_render_context *ctx; // immutable after init
};

// Images in memory of the GPU for software decoders, if MPV_RENDER_PARAM_ADVANCED_CONTROL
// is not used. Only the render thread can allocate and free them, and nothing may wait for
// it in this mode. So it allocates them when it is called anyway, the decoder takes one if
// there is one, and uses normal memory otherwise. No thread ever waits for another one.
struct image_request {
    int imgfmt, w, h, stride_align, flags;
};

struct image_stock {
    mp_mutex lock;
    // --- Protected by lock
    struct image_request req;   // what the decoder asked for the last time
    struct mp_image **ready;    // can be taken by the decoder
    int num_ready;
    int wanted;                 // how many are missing
    bool failed;                // can't be allocated, or would be slow
    bool direct_free;           // the render context is being destroyed
    AVBufferRef **unused;       // to be freed by the render thread
    int num_unused;
    int in_flight;              // taken, and not freed yet
};

struct mpv_render_context {
    struct mp_log *log;
    struct mpv_global *global;
    struct mp_client_api *client_api;

    atomic_bool in_use;

    // --- Immutable after init
    struct mp_dispatch_queue *dispatch;
    bool advanced_control;
    struct dr_helper *dr;           // NULL if advanced_control disabled
    struct image_stock *stock;      // NULL if advanced_control enabled

    mp_mutex control_lock;
    // --- Protected by control_lock
    mp_render_cb_control_fn control_cb;
    void *control_cb_ctx;

    mp_mutex update_lock;
    mp_cond update_cond;     // paired with update_lock

    // --- Protected by update_lock
    mpv_render_update_fn update_cb;
    void *update_cb_ctx;

    mp_mutex lock;
    mp_cond video_wait;      // paired with lock

    // --- Protected by lock
    struct vo_frame *next_frame;    // next frame to draw
    int64_t present_count;          // incremented when next frame can be shown
    int64_t expected_flip_count;    // next vsync event for next_frame
    bool redrawing;                 // next_frame was a redraw request
    int64_t flip_count;
    struct vo_frame *cur_frame;
    struct mp_image_params img_params;
    int vp_w, vp_h;
    bool flip;
    bool imgfmt_supported[IMGFMT_END - IMGFMT_START];
    bool need_reconfig;
    bool need_resize;
    bool need_reset;
    bool need_update_external;
    struct mp_image_params prepare[2]; // probable videos, VOCTRL_PREPARE
    int num_prepare;
    bool paused;
    struct vo *vo;
    uint64_t frame_id_offset;       // added to the frame IDs of the VO
    uint64_t last_frame_id;         // highest ID a frame was passed on with

    // --- Mostly immutable after init.
    struct mp_hwdec_devices *hwdec_devs;

    // --- All of these can only be accessed from mpv_render_*() API, for
    //     which the user makes sure they're called synchronized.
    struct render_backend *renderer;
    struct m_config_cache *vo_opts_cache;
    struct mp_vo_opts *vo_opts;
};

// The first one that works is used, unless MPV_RENDER_PARAM_RENDERER asks for a
// certain one. gpu-next needs up to twice the time of the GPU for the same video,
// and gpu can do the same here where it matters, including Dolby Vision.
const struct render_backend_fns *render_backends[] = {
    &render_backend_gpu,
    &render_backend_gpu_next,
    &render_backend_sw,
    NULL
};

static void update(struct mpv_render_context *ctx)
{
    mp_mutex_lock(&ctx->update_lock);
    if (ctx->update_cb)
        ctx->update_cb(ctx->update_cb_ctx);

    mp_cond_broadcast(&ctx->update_cond);
    mp_mutex_unlock(&ctx->update_lock);
}

void *get_mpv_render_param(mpv_render_param *params, mpv_render_param_type type,
                           void *def)
{
    for (int n = 0; params && params[n].type; n++) {
        if (params[n].type == type)
            return params[n].data;
    }
    return def;
}

static void forget_frames(struct mpv_render_context *ctx, bool all)
{
    mp_cond_broadcast(&ctx->video_wait);
    if (all) {
        talloc_free(ctx->cur_frame);
        ctx->cur_frame = NULL;
    }
}

static void dispatch_wakeup(void *ptr)
{
    struct mpv_render_context *ctx = ptr;

    update(ctx);
}

static struct mp_image *render_get_image(void *ptr, int imgfmt, int w, int h,
                                         int stride_align, int flags)
{
    struct mpv_render_context *ctx = ptr;

    return ctx->renderer->fns->get_image(ctx->renderer, imgfmt, w, h, stride_align, flags);
}

struct stock_image {
    struct mpv_render_context *ctx;
    AVBufferRef *ref;
};

// Called by any thread as soon as nothing uses the image anymore.
static void stock_free_image(void *opaque, uint8_t *data)
{
    struct stock_image *img = opaque;
    struct mpv_render_context *ctx = img->ctx;
    struct image_stock *st = ctx->stock;

    mp_mutex_lock(&st->lock);
    mp_assert(st->in_flight > 0);
    st->in_flight--;
    bool direct = st->direct_free;
    if (!direct)
        MP_TARRAY_APPEND(st, st->unused, st->num_unused, img->ref);
    mp_mutex_unlock(&st->lock);

    if (direct) {
        av_buffer_unref(&img->ref);
    } else {
        update(ctx);
    }
    talloc_free(img);
}

static bool same_request(const struct image_request *a, const struct image_request *b)
{
    return a->imgfmt == b->imgfmt && a->w == b->w && a->h == b->h &&
           a->stride_align == b->stride_align && a->flags == b->flags;
}

// Called by the decoder threads.
static struct mp_image *stock_get_image(struct mpv_render_context *ctx,
                                        struct image_request req)
{
    struct image_stock *st = ctx->stock;
    struct mp_image *res = NULL;

    mp_mutex_lock(&st->lock);
    if (!same_request(&st->req, &req)) {
        // The render thread frees the images that don't fit anymore.
        st->req = req;
        st->wanted = 0;
        st->failed = false;
        for (int n = 0; n < st->num_ready; n++) {
            MP_TARRAY_APPEND(st, st->unused, st->num_unused, st->ready[n]->bufs[0]);
            st->ready[n]->bufs[0] = NULL;
            talloc_free(st->ready[n]);
        }
        st->num_ready = 0;
    }
    if (st->num_ready) {
        res = st->ready[--st->num_ready];
        struct stock_image *img = talloc_ptrtype(NULL, img);
        *img = (struct stock_image){ .ctx = ctx, .ref = res->bufs[0] };
        res->bufs[0] = av_buffer_create(img->ref->data, img->ref->size,
                                        stock_free_image, img, 0);
        MP_HANDLE_OOM(res->bufs[0]);
        st->in_flight++;
    } else if (req.imgfmt && !st->failed) {
        st->wanted = MPMIN(st->wanted + 1, 4);
    }
    bool missing = st->wanted;
    mp_mutex_unlock(&st->lock);

    if (missing)
        update(ctx);
    return res;
}

// Called by the render thread. Returns true if there is more to do.
static bool stock_update(struct mpv_render_context *ctx, bool allocate)
{
    struct image_stock *st = ctx->stock;
    if (!st)
        return false;

    mp_mutex_lock(&st->lock);
    AVBufferRef **unused = talloc_steal(NULL, st->unused);
    int num_unused = st->num_unused;
    st->unused = NULL;
    st->num_unused = 0;
    struct image_request req = st->req;
    bool wanted = st->wanted;
    mp_mutex_unlock(&st->lock);

    for (int n = 0; n < num_unused; n++)
        av_buffer_unref(&unused[n]);
    talloc_free(unused);

    if (!allocate || !wanted)
        return false;

    // One at a time, because the kernel has to clear the memory first.
    struct mp_image *img = render_get_image(ctx, req.imgfmt, req.w, req.h,
                                            req.stride_align, req.flags);
    // There is exactly one buffer.
    mp_assert(!img || (img->bufs[0] && !img->bufs[1]));

    mp_mutex_lock(&st->lock);
    if (same_request(&st->req, &req)) {
        if (img) {
            st->wanted = MPMAX(st->wanted - 1, 0);
            MP_TARRAY_APPEND(st, st->ready, st->num_ready, img);
            img = NULL;
        } else {
            st->failed = true;
            st->wanted = 0;
        }
    }
    bool more = st->wanted;
    mp_mutex_unlock(&st->lock);
    talloc_free(img);
    return more;
}

// The decoder is gone, so nothing needs the images anymore. Can be called by any thread.
static void stock_clear(struct mpv_render_context *ctx)
{
    if (ctx->stock) {
        stock_get_image(ctx, (struct image_request){0});
        update(ctx);
    }
}

int mpv_render_context_create(mpv_render_context **res, mpv_handle *mpv,
                              mpv_render_param *params)
{
    mpv_render_context *ctx = talloc_zero(NULL, mpv_render_context);
    mp_mutex_init(&ctx->control_lock);
    mp_mutex_init(&ctx->lock);
    mp_mutex_init(&ctx->update_lock);
    mp_cond_init(&ctx->update_cond);
    mp_cond_init(&ctx->video_wait);

    ctx->global = mp_client_get_global(mpv);
    ctx->client_api = ctx->global->client_api;
    ctx->log = mp_log_new(ctx, ctx->global->log, "libmpv_render");

    ctx->vo_opts_cache = m_config_cache_alloc(ctx, ctx->global, &vo_sub_opts);
    ctx->vo_opts = ctx->vo_opts_cache->opts;

    ctx->dispatch = mp_dispatch_create(ctx);
    mp_dispatch_set_wakeup_fn(ctx->dispatch, dispatch_wakeup, ctx);

    if (GET_MPV_RENDER_PARAM(params, MPV_RENDER_PARAM_ADVANCED_CONTROL, int, 0))
        ctx->advanced_control = true;

    char *renderer = get_mpv_render_param(params, MPV_RENDER_PARAM_RENDERER, NULL);

    int err = MPV_ERROR_NOT_IMPLEMENTED;
    for (int n = 0; render_backends[n]; n++) {
        const char *name = render_backends[n]->renderer;
        if (name && renderer && strcmp(name, renderer) != 0)
            continue;
        ctx->renderer = talloc_zero(NULL, struct render_backend);
        *ctx->renderer = (struct render_backend){
            .global = ctx->global,
            .log = ctx->log,
            .fns = render_backends[n],
        };
        err = ctx->renderer->fns->init(ctx->renderer, params);
        if (err >= 0)
            break;
        ctx->renderer->fns->destroy(ctx->renderer);
        talloc_free(ctx->renderer->priv);
        TA_FREEP(&ctx->renderer);
        if (err != MPV_ERROR_NOT_IMPLEMENTED)
            break;
    }

    if (err < 0) {
        mpv_render_context_free(ctx);
        return err;
    }

    if (ctx->renderer->fns->renderer)
        MP_VERBOSE(ctx, "Using the %s renderer.\n", ctx->renderer->fns->renderer);

    ctx->hwdec_devs = ctx->renderer->hwdec_devs;

    for (int n = IMGFMT_START; n < IMGFMT_END; n++) {
        ctx->imgfmt_supported[n - IMGFMT_START] =
            ctx->renderer->fns->check_format(ctx->renderer, n);
    }

    if (ctx->renderer->fns->get_image && ctx->advanced_control)
        ctx->dr = dr_helper_create(ctx->dispatch, render_get_image, ctx);

    if (ctx->renderer->fns->get_image && !ctx->advanced_control) {
        ctx->stock = talloc_zero(ctx, struct image_stock);
        mp_mutex_init(&ctx->stock->lock);
    }

    if (!mp_set_main_render_context(ctx->client_api, ctx, true)) {
        MP_ERR(ctx, "There is already a mpv_render_context set.\n");
        mpv_render_context_free(ctx);
        return MPV_ERROR_GENERIC;
    }

    *res = ctx;
    return 0;
}

void mpv_render_context_set_update_callback(mpv_render_context *ctx,
                                            mpv_render_update_fn callback,
                                            void *callback_ctx)
{
    mp_mutex_lock(&ctx->update_lock);
    ctx->update_cb = callback;
    ctx->update_cb_ctx = callback_ctx;
    if (ctx->update_cb)
        ctx->update_cb(ctx->update_cb_ctx);
    mp_mutex_unlock(&ctx->update_lock);
}

void mp_render_context_set_control_callback(mpv_render_context *ctx,
                                            mp_render_cb_control_fn callback,
                                            void *callback_ctx)
{
    mp_mutex_lock(&ctx->control_lock);
    ctx->control_cb = callback;
    ctx->control_cb_ctx = callback_ctx;
    mp_mutex_unlock(&ctx->control_lock);
}

void mpv_render_context_free(mpv_render_context *ctx)
{
    if (!ctx)
        return;

    // Images that are freed below would call it, and the user doesn't expect that.
    mp_mutex_lock(&ctx->update_lock);
    ctx->update_cb = NULL;
    mp_mutex_unlock(&ctx->update_lock);

    // From here on, ctx becomes invisible and cannot be newly acquired. Only
    // a VO could still hold a reference.
    mp_set_main_render_context(ctx->client_api, ctx, false);

    if (atomic_load(&ctx->in_use)) {
        // Start destroy the VO, and also bring down the decoder etc., which
        // still might be using the hwdec context or use DR images. The above
        // mp_set_main_render_context() call guarantees it can't come back (so
        // ctx->vo can't change to non-NULL).
        // In theory, this races with vo_libmpv exiting and another VO being
        // used, which is a harmless grotesque corner case.
        kill_video_async(ctx->client_api);

        while (atomic_load(&ctx->in_use)) {
            // As a nasty detail, we need to wait until the VO is released, but
            // also need to react to update() calls during it (the update calls
            // are supposed to trigger processing ctx->dispatch). We solve this
            // by making the VO uninit function call mp_dispatch_interrupt().
            //
            // Other than that, processing ctx->dispatch is needed to serve the
            // video decoder, which might still not be fully destroyed, and e.g.
            // performs calls to release DR images (or, as a grotesque corner
            // case may even try to allocate new ones).
            //
            // Once the VO is released, ctx->dispatch becomes truly inactive.
            // (The libmpv API user could call mpv_render_context_update() while
            // mpv_render_context_free() is being called, but of course this is
            // invalid.)
            mp_dispatch_queue_process(ctx->dispatch, INFINITY);
        }
    }

    mp_mutex_lock(&ctx->lock);
    // Barrier - guarantee uninit() has left the lock region. It will access ctx
    // until the lock has been released, so we must not proceed with destruction
    // before we can acquire the lock. (The opposite, uninit() acquiring the
    // lock, can not happen anymore at this point - we've waited for VO uninit,
    // and prevented that new VOs can be created.)
    mp_mutex_unlock(&ctx->lock);

    mp_assert(!atomic_load(&ctx->in_use));
    mp_assert(!ctx->vo);

    // With the dispatch queue not being served anymore, allow frame free
    // requests from this thread to be served directly.
    if (ctx->dr)
        dr_helper_acquire_thread(ctx->dr);

    // Possibly remaining outstanding work.
    mp_dispatch_queue_process(ctx->dispatch, 0);

    if (ctx->stock) {
        stock_clear(ctx);
        mp_mutex_lock(&ctx->stock->lock);
        ctx->stock->direct_free = true;
        mp_mutex_unlock(&ctx->stock->lock);
        stock_update(ctx, false);
    }

    forget_frames(ctx, true);

    if (ctx->renderer) {
        ctx->renderer->fns->destroy(ctx->renderer);
        talloc_free(ctx->renderer->priv);
        talloc_free(ctx->renderer);
    }
    talloc_free(ctx->dr);
    if (ctx->stock) {
        mp_assert(!ctx->stock->in_flight);
        mp_mutex_destroy(&ctx->stock->lock);
    }
    talloc_free(ctx->dispatch);

    mp_cond_destroy(&ctx->update_cond);
    mp_cond_destroy(&ctx->video_wait);
    mp_mutex_destroy(&ctx->update_lock);
    mp_mutex_destroy(&ctx->lock);
    mp_mutex_destroy(&ctx->control_lock);

    talloc_free(ctx);
}

// Try to mark the context as "in exclusive use" (e.g. by a VO).
// Note: the function must not acquire any locks, because it's called with an
// external leaf lock held.
bool mp_render_context_acquire(mpv_render_context *ctx)
{
    bool prev = false;
    return atomic_compare_exchange_strong(&ctx->in_use, &prev, true);
}

// Called with ctx->lock held. Unlocks it while drawing, because the decoder must
// be able to pass on the first picture meanwhile.
static void prepare(struct mpv_render_context *ctx, mpv_render_param *params)
{
    struct mp_image_params next = ctx->prepare[0];
    ctx->num_prepare--;
    ctx->prepare[0] = ctx->prepare[1];

    int w, h;
    if (ctx->renderer->fns->get_target_size(ctx->renderer, params, &w, &h) < 0)
        return;

    m_config_cache_update(ctx->vo_opts_cache);

    struct mp_rect src, dst;
    struct mp_osd_res osd;
    mp_get_src_dst_rects(ctx->log, ctx->vo_opts, ctx->renderer->driver_caps,
                         &next, w, abs(h), 1.0, &src, &dst, &osd);

    mp_mutex_unlock(&ctx->lock);
    ctx->renderer->fns->prepare(ctx->renderer, params, &next, &src, &dst, &osd);
    mp_mutex_lock(&ctx->lock);

    ctx->need_resize = true;
}

int mpv_render_context_render(mpv_render_context *ctx, mpv_render_param *params)
{
    bool more = false;

    mp_mutex_lock(&ctx->lock);

    int do_render =
        !GET_MPV_RENDER_PARAM(params, MPV_RENDER_PARAM_SKIP_RENDERING, int, 0);

    // Get ready for a video that is being opened. One step per call, so that this
    // doesn't hold up the first picture for long if it is there already.
    if (ctx->next_frame || ctx->cur_frame || ctx->img_params.imgfmt)
        ctx->num_prepare = 0;
    if (do_render && ctx->num_prepare) {
        if (ctx->need_reconfig)
            ctx->renderer->fns->reconfig(ctx->renderer, &ctx->img_params);
        ctx->need_reconfig = false;
        prepare(ctx, params);
        more = ctx->num_prepare;
    }

    if (do_render) {
        int vp_w, vp_h;
        int err = ctx->renderer->fns->get_target_size(ctx->renderer, params,
                                                    &vp_w, &vp_h);
        if (err < 0) {
            mp_mutex_unlock(&ctx->lock);
            return err;
        }

        if (ctx->vo && (ctx->vp_w != vp_w || ctx->vp_h != vp_h ||
                        ctx->need_resize))
        {
            ctx->vp_w = vp_w;
            ctx->vp_h = vp_h;

            m_config_cache_update(ctx->vo_opts_cache);

            struct mp_rect src, dst;
            struct mp_osd_res osd;
            mp_get_src_dst_rects(ctx->log, ctx->vo_opts, ctx->renderer->driver_caps,
                                &ctx->img_params, vp_w, abs(vp_h),
                                1.0, &src, &dst, &osd);

            ctx->renderer->fns->resize(ctx->renderer, &src, &dst, &osd);
        }
        ctx->need_resize = false;
    }

    if (ctx->need_reconfig)
        ctx->renderer->fns->reconfig(ctx->renderer, &ctx->img_params);
    ctx->need_reconfig = false;

    if (ctx->renderer->fns->set_paused)
        ctx->renderer->fns->set_paused(ctx->renderer, ctx->paused);

    if (ctx->need_update_external)
        ctx->renderer->fns->update_external(ctx->renderer, ctx->vo);
    ctx->need_update_external = false;

    if (ctx->need_reset) {
        ctx->renderer->fns->reset(ctx->renderer);
        if (ctx->cur_frame)
            ctx->cur_frame->still = true;
    }
    ctx->need_reset = false;

    struct vo_frame *frame = ctx->next_frame;
    int64_t wait_present_count = ctx->present_count;
    if (frame) {
        ctx->next_frame = NULL;
        if (!(frame->redraw || !frame->current))
            wait_present_count += 1;
        mp_cond_broadcast(&ctx->video_wait);
        talloc_free(ctx->cur_frame);
        ctx->cur_frame = vo_frame_ref(frame);
    } else {
        frame = vo_frame_ref(ctx->cur_frame);
        if (frame)
            frame->redraw = true;
        MP_STATS(ctx, "glcb-noframe");
    }
    struct vo_frame dummy = {0};
    if (!frame)
        frame = &dummy;

    mp_mutex_unlock(&ctx->lock);

    MP_STATS(ctx, "glcb-render");

    int err = 0;

    if (do_render)
        err = ctx->renderer->fns->render(ctx->renderer, params, frame);

    if (frame != &dummy)
        talloc_free(frame);

    // After the picture, so that it doesn't have to wait for this.
    if (stock_update(ctx, do_render))
        more = true;

    if (more)
        update(ctx);

    if (GET_MPV_RENDER_PARAM(params, MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME,
                             int, 1))
    {
        mp_mutex_lock(&ctx->lock);
        while (wait_present_count > ctx->present_count)
            mp_cond_wait(&ctx->video_wait, &ctx->lock);
        mp_mutex_unlock(&ctx->lock);
    }

    return err;
}

void mpv_render_context_report_swap(mpv_render_context *ctx)
{
    MP_STATS(ctx, "glcb-reportflip");

    mp_mutex_lock(&ctx->lock);
    ctx->flip_count += 1;
    mp_cond_broadcast(&ctx->video_wait);
    mp_mutex_unlock(&ctx->lock);
}

uint64_t mpv_render_context_update(mpv_render_context *ctx)
{
    uint64_t res = 0;

    mp_dispatch_queue_process(ctx->dispatch, 0);

    mp_mutex_lock(&ctx->lock);
    if (ctx->next_frame || ctx->num_prepare)
        res |= MPV_RENDER_UPDATE_FRAME;
    mp_mutex_unlock(&ctx->lock);

    // A waiting picture is more important. The render call does this after it.
    if (stock_update(ctx, !res))
        update(ctx);
    return res;
}

int mpv_render_context_set_parameter(mpv_render_context *ctx,
                                     mpv_render_param param)
{
    return ctx->renderer->fns->set_parameter(ctx->renderer, param);
}

int mpv_render_context_get_info(mpv_render_context *ctx,
                                mpv_render_param param)
{
    int res = MPV_ERROR_NOT_IMPLEMENTED;
    mp_mutex_lock(&ctx->lock);

    switch (param.type) {
    case MPV_RENDER_PARAM_NEXT_FRAME_INFO: {
        mpv_render_frame_info *info = param.data;
        *info = (mpv_render_frame_info){0};
        struct vo_frame *frame = ctx->next_frame;
        if (frame) {
            info->flags =
                MPV_RENDER_FRAME_INFO_PRESENT |
                (frame->redraw ? MPV_RENDER_FRAME_INFO_REDRAW : 0) |
                (frame->repeat ? MPV_RENDER_FRAME_INFO_REPEAT : 0) |
                (frame->display_synced && !frame->redraw ?
                    MPV_RENDER_FRAME_INFO_BLOCK_VSYNC : 0);
            info->target_time = frame->pts;
        }
        res = 0;
        break;
    }
    default:;
    }

    mp_mutex_unlock(&ctx->lock);
    return res;
}

static bool draw_frame(struct vo *vo, struct vo_frame *frame)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;

    mp_mutex_lock(&ctx->lock);
    mp_assert(!ctx->next_frame);
    ctx->next_frame = vo_frame_ref(frame);
    if (frame->num_frames) {
        ctx->next_frame->frame_id += ctx->frame_id_offset;
        ctx->last_frame_id = ctx->next_frame->frame_id + frame->num_frames - 1;
    }
    ctx->expected_flip_count = ctx->flip_count + 1;
    ctx->redrawing = frame->redraw || !frame->current;
    mp_mutex_unlock(&ctx->lock);

    update(ctx);
    return VO_TRUE;
}

static void flip_page(struct vo *vo)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;
    int64_t until = mp_time_ns() + MP_TIME_MS_TO_NS(200);

    mp_mutex_lock(&ctx->lock);

    // Wait until frame was rendered
    while (ctx->next_frame) {
        if (mp_cond_timedwait_until(&ctx->video_wait, &ctx->lock, until)) {
            if (ctx->next_frame) {
                MP_VERBOSE(vo, "mpv_render_context_render() not being called "
                           "or stuck.\n");
                goto done;
            }
        }
    }

    // Unblock mpv_render_context_render().
    ctx->present_count += 1;
    mp_cond_broadcast(&ctx->video_wait);

    if (ctx->redrawing)
        goto done; // do not block for redrawing

    // Wait until frame was presented
    while (ctx->expected_flip_count > ctx->flip_count) {
        // mpv_render_report_swap() is declared as optional API.
        // Assume the user calls it consistently _if_ it's called at all.
        if (!ctx->flip_count)
            break;
        if (mp_cond_timedwait_until(&ctx->video_wait, &ctx->lock, until)) {
            MP_VERBOSE(vo, "mpv_render_report_swap() not being called.\n");
            goto done;
        }
    }

done:

    // Cleanup after the API user is not reacting, or is being unusually slow.
    if (ctx->next_frame) {
        talloc_free(ctx->cur_frame);
        ctx->cur_frame = ctx->next_frame;
        ctx->next_frame = NULL;
        ctx->present_count += 2;
        mp_cond_signal(&ctx->video_wait);
        vo_increment_drop_count(vo, 1);
    }

    mp_mutex_unlock(&ctx->lock);
}

static int query_format(struct vo *vo, int format)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;

    bool ok = false;
    mp_mutex_lock(&ctx->lock);
    if (format >= IMGFMT_START && format < IMGFMT_END)
        ok = ctx->imgfmt_supported[format - IMGFMT_START];
    mp_mutex_unlock(&ctx->lock);
    return ok;
}

static void run_control_on_render_thread(void *p)
{
    void **args = p;
    struct mpv_render_context *ctx = args[0];
    int request = (intptr_t)args[1];
    void *data = args[2];
    int ret = VO_NOTIMPL;

    switch (request) {
    case VOCTRL_SCREENSHOT: {
        mp_mutex_lock(&ctx->lock);
        struct vo_frame *frame = vo_frame_ref(ctx->cur_frame);
        mp_mutex_unlock(&ctx->lock);
        if (frame && ctx->renderer->fns->screenshot)
            ctx->renderer->fns->screenshot(ctx->renderer, frame, data);
        talloc_free(frame);
        break;
    }
    case VOCTRL_PERFORMANCE_DATA: {
        if (ctx->renderer->fns->perfdata) {
            ctx->renderer->fns->perfdata(ctx->renderer, data);
            ret = VO_TRUE;
        }
        break;
    }
    }

    *(int *)args[3] = ret;
}

static int control(struct vo *vo, uint32_t request, void *data)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;

    switch (request) {
    case VOCTRL_RESET:
        mp_mutex_lock(&ctx->lock);
        forget_frames(ctx, false);
        ctx->need_reset = true;
        mp_mutex_unlock(&ctx->lock);
        vo->want_redraw = true;
        return VO_TRUE;
    case VOCTRL_PREPARE: {
        struct mp_image_params *params = data;
        mp_mutex_lock(&ctx->lock);
        bool ok = ctx->renderer->fns->prepare && !ctx->img_params.imgfmt &&
                  ctx->num_prepare < MP_ARRAY_SIZE(ctx->prepare) &&
                  ctx->imgfmt_supported[params->imgfmt - IMGFMT_START];
        if (ok)
            ctx->prepare[ctx->num_prepare++] = *params;
        mp_mutex_unlock(&ctx->lock);
        if (ok)
            update(ctx);
        return ok;
    }
    case VOCTRL_PAUSE:
        mp_mutex_lock(&ctx->lock);
        ctx->paused = true;
        mp_mutex_unlock(&ctx->lock);
        vo->want_redraw = true;
        return VO_TRUE;
    case VOCTRL_RESUME:
        mp_mutex_lock(&ctx->lock);
        ctx->paused = false;
        mp_mutex_unlock(&ctx->lock);
        return VO_TRUE;
    case VOCTRL_SET_PANSCAN:
        mp_mutex_lock(&ctx->lock);
        ctx->need_resize = true;
        mp_mutex_unlock(&ctx->lock);
        vo->want_redraw = true;
        return VO_TRUE;
    case VOCTRL_UPDATE_RENDER_OPTS:
        mp_mutex_lock(&ctx->lock);
        ctx->need_update_external = true;
        mp_mutex_unlock(&ctx->lock);
        vo->want_redraw = true;
        return VO_TRUE;
    }

    // VOCTRLs to be run on the renderer thread (if possible at all).
    if (ctx->advanced_control) {
        switch (request) {
        case VOCTRL_SCREENSHOT:
        case VOCTRL_PERFORMANCE_DATA: {
            int ret;
            void *args[] = {ctx, (void *)(intptr_t)request, data, &ret};
            mp_dispatch_run(ctx->dispatch, run_control_on_render_thread, args);
            return ret;
        }
        }
    }

    int r = VO_NOTIMPL;
    mp_mutex_lock(&ctx->control_lock);
    if (ctx->control_cb) {
        int events = 0;
        r = p->ctx->control_cb(vo, p->ctx->control_cb_ctx,
                               &events, request, data);
        vo_event(vo, events);
    }
    mp_mutex_unlock(&ctx->control_lock);

    return r;
}

static struct mp_image *get_image(struct vo *vo, int imgfmt, int w, int h,
                                  int stride_align, int flags)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;

    if (ctx->dr)
        return dr_helper_get_image(ctx->dr, imgfmt, w, h, stride_align, flags);
    if (ctx->stock)
        return stock_get_image(ctx, (struct image_request){
            .imgfmt = imgfmt, .w = w, .h = h,
            .stride_align = stride_align, .flags = flags,
        });

    return NULL;
}

static bool get_image_later(struct vo *vo)
{
    struct vo_priv *p = vo->priv;
    struct image_stock *st = p->ctx->stock;

    if (!st)
        return false;
    mp_mutex_lock(&st->lock);
    bool later = !st->failed;
    mp_mutex_unlock(&st->lock);
    return later;
}

static int reconfig(struct vo *vo, struct mp_image_params *params)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;

    mp_mutex_lock(&ctx->lock);
    forget_frames(ctx, true);
    ctx->img_params = *params;
    ctx->need_reconfig = true;
    ctx->need_resize = true;
    mp_mutex_unlock(&ctx->lock);

    control(vo, VOCTRL_RECONFIG, NULL);

    return 0;
}

static void uninit(struct vo *vo)
{
    struct vo_priv *p = vo->priv;
    struct mpv_render_context *ctx = p->ctx;

    control(vo, VOCTRL_UNINIT, NULL);
    stock_clear(ctx);

    mp_mutex_lock(&ctx->lock);

    forget_frames(ctx, true);
    ctx->img_params = (struct mp_image_params){0};
    ctx->need_reconfig = true;
    ctx->need_resize = true;
    ctx->need_update_external = true;
    ctx->need_reset = true;
    ctx->num_prepare = 0;
    ctx->paused = false;
    ctx->vo = NULL;
    ctx->frame_id_offset = ctx->last_frame_id;

    // The following do not normally need ctx->lock, however, ctx itself may
    // become invalid once we release ctx->lock.
    bool prev_in_use = atomic_exchange(&ctx->in_use, false);
    mp_assert(prev_in_use); // obviously must have been set
    mp_dispatch_interrupt(ctx->dispatch);

    mp_mutex_unlock(&ctx->lock);
}

static int preinit(struct vo *vo)
{
#if HAVE_MACOS_COCOA_CB
    cocoa_init_cocoa_cb();
#else
    if (vo->probing)
        return -1;
#endif

    struct vo_priv *p = vo->priv;

    struct mpv_render_context *ctx =
        mp_client_api_acquire_render_context(vo->global->client_api);
    p->ctx = ctx;

    if (!ctx) {
        if (!vo->probing)
            MP_FATAL(vo, "No render context set.\n");
        return -1;
    }

    mp_mutex_lock(&ctx->lock);
    ctx->vo = vo;
    ctx->need_resize = true;
    ctx->need_update_external = true;
    mp_mutex_unlock(&ctx->lock);

    vo->hwdec_devs = ctx->hwdec_devs;
    control(vo, VOCTRL_PREINIT, NULL);

    return 0;
}

const struct vo_driver video_out_libmpv = {
    .description = "render API for libmpv",
    .name = "libmpv",
    .caps = VO_CAP_ROTATE90 | VO_CAP_VFLIP,
    .preinit = preinit,
    .query_format = query_format,
    .reconfig = reconfig,
    .control = control,
    .get_image_ts = get_image,
    .get_image_later_ts = get_image_later,
    .draw_frame = draw_frame,
    .flip_page = flip_page,
    .uninit = uninit,
    .priv_size = sizeof(struct vo_priv),
};
