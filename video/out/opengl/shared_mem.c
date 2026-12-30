/*
 * This file is part of mpv.
 *
 * mpv is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * mpv is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with mpv.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <drm_fourcc.h>
#include <gbm.h>
#include <linux/dma-buf.h>

#include "common/common.h"
#include "common/msg.h"
#include "egl_helpers.h"
#include "shared_mem.h"
#include "utils.h"

#ifndef EGL_DEVICE_EXT
#define EGL_DEVICE_EXT 0x322C
#endif
#ifndef EGL_DRM_RENDER_NODE_FILE_EXT
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#endif

typedef void *GLeglImageOES;

struct gl_shared_ctx {
    struct mp_log *log;
    GL *gl;
    EGLDisplay display;
    int fd;
    struct gbm_device *gbm;

    EGLImageKHR (EGLAPIENTRY *CreateImageKHR)(EGLDisplay, EGLContext, EGLenum,
                                              EGLClientBuffer, const EGLint *);
    EGLBoolean (EGLAPIENTRY *DestroyImageKHR)(EGLDisplay, EGLImageKHR);
    void (EGLAPIENTRY *EGLImageTargetTexture2DOES)(GLenum, GLeglImageOES);
};

struct gl_shared_mem {
    struct gl_shared_ctx *ctx;
    struct gbm_bo *bo;
    int fd;
    void *data;
    size_t size;
    bool sync_unsupported;
};

static void destroy_ctx(void *ptr)
{
    struct gl_shared_ctx *ctx = ptr;
    if (ctx->gbm)
        gbm_device_destroy(ctx->gbm);
    if (ctx->fd >= 0)
        close(ctx->fd);
}

struct gl_shared_ctx *gl_shared_create(void *ta_parent, struct mp_log *log, GL *gl)
{
    // There is none if OpenGL is used with GLX
    EGLDisplay display = eglGetCurrentDisplay();
    if (display == EGL_NO_DISPLAY)
        return NULL;

    const char *exts = eglQueryString(display, EGL_EXTENSIONS);
    if (!gl_check_extension(exts, "EGL_EXT_image_dma_buf_import_modifiers"))
        return NULL;

    struct gl_shared_ctx *ctx = talloc_zero(ta_parent, struct gl_shared_ctx);
    talloc_set_destructor(ctx, destroy_ctx);
    ctx->log = log;
    ctx->gl = gl;
    ctx->display = display;
    ctx->fd = -1;
    ctx->CreateImageKHR = (void *)eglGetProcAddress("eglCreateImageKHR");
    ctx->DestroyImageKHR = (void *)eglGetProcAddress("eglDestroyImageKHR");
    ctx->EGLImageTargetTexture2DOES =
        (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");

    // The memory has to come from the GPU that draws, there can be several.
    EGLBoolean (EGLAPIENTRY *QueryDisplayAttribEXT)(EGLDisplay, EGLint, EGLAttrib *) =
        (void *)eglGetProcAddress("eglQueryDisplayAttribEXT");
    const char *(EGLAPIENTRY *QueryDeviceStringEXT)(void *, EGLint) =
        (void *)eglGetProcAddress("eglQueryDeviceStringEXT");
    EGLAttrib device = 0;
    if (!ctx->CreateImageKHR || !ctx->DestroyImageKHR ||
        !ctx->EGLImageTargetTexture2DOES || !QueryDisplayAttribEXT ||
        !QueryDeviceStringEXT ||
        !QueryDisplayAttribEXT(display, EGL_DEVICE_EXT, &device) || !device)
        goto error;
    const char *node = QueryDeviceStringEXT((void *)device, EGL_DRM_RENDER_NODE_FILE_EXT);
    if (!node)
        goto error;

    ctx->fd = open(node, O_RDWR | O_CLOEXEC);
    if (ctx->fd < 0)
        goto error;
    ctx->gbm = gbm_create_device(ctx->fd);
    if (!ctx->gbm)
        goto error;

    mp_verbose(log, "Memory shared with the GPU comes from %s.\n", node);
    return ctx;

error:
    mp_verbose(log, "Can't share memory with the GPU.\n");
    talloc_free(ctx);
    return NULL;
}

static void sync_mem(struct gl_shared_mem *mem, uint64_t flags)
{
    if (mem->sync_unsupported)
        return;

    struct dma_buf_sync sync = { .flags = flags | DMA_BUF_SYNC_RW };
    int r;
    do {
        r = ioctl(mem->fd, DMA_BUF_IOCTL_SYNC, &sync);
    } while (r < 0 && (errno == EINTR || errno == EAGAIN));

    if (r < 0 && errno == ENOTTY) {
        mem->sync_unsupported = true;
        mp_verbose(mem->ctx->log,
                   "DMA-BUF synchronization is unsupported; skipping future sync calls for this buffer.\n");
    }
}

void gl_shared_use_cpu(struct gl_shared_mem *mem)
{
    sync_mem(mem, DMA_BUF_SYNC_START);
}

void gl_shared_use_gpu(struct gl_shared_mem *mem)
{
    sync_mem(mem, DMA_BUF_SYNC_END);
}

struct gl_shared_mem *gl_shared_alloc(struct gl_shared_ctx *ctx, size_t size, void **data)
{
    // It's only a block of bytes here, but the allocator wants to know a width.
    const int width = 16384;
    if (!size || size > (size_t)width * 16384)
        return NULL;

    struct gl_shared_mem *mem = talloc_zero(NULL, struct gl_shared_mem);
    mem->ctx = ctx;
    mem->fd = -1;
    mem->data = MAP_FAILED;

    mem->bo = gbm_bo_create(ctx->gbm, width, (size + width - 1) / width,
                            GBM_FORMAT_R8, GBM_BO_USE_LINEAR);
    if (!mem->bo || gbm_bo_get_plane_count(mem->bo) != 1 ||
        gbm_bo_get_offset(mem->bo, 0) || gbm_bo_get_stride(mem->bo) != width)
        goto error;
    mem->fd = gbm_bo_get_fd(mem->bo);
    if (mem->fd < 0)
        goto error;
    off_t end = lseek(mem->fd, 0, SEEK_END);
    if (end < 0 || (size_t)end < size)
        goto error;
    mem->size = end;
    mem->data = mmap(NULL, mem->size, PROT_READ | PROT_WRITE, MAP_SHARED, mem->fd, 0);
    if (mem->data == MAP_FAILED)
        goto error;

    gl_shared_use_cpu(mem);
    *data = mem->data;
    return mem;

error:
    mp_verbose(ctx->log, "Allocating memory shared with the GPU failed.\n");
    gl_shared_free(mem);
    return NULL;
}

void gl_shared_free(struct gl_shared_mem *mem)
{
    if (!mem)
        return;
    if (mem->data != MAP_FAILED)
        munmap(mem->data, mem->size);
    if (mem->fd >= 0)
        close(mem->fd);
    if (mem->bo)
        gbm_bo_destroy(mem->bo);
    talloc_free(mem);
}

bool gl_shared_bind_texture(struct gl_shared_mem *mem, int bits, int components,
                            int w, int h, size_t offset, int stride)
{
    struct gl_shared_ctx *ctx = mem->ctx;
    static const uint32_t formats[2][2] = {
        {DRM_FORMAT_R8,  DRM_FORMAT_GR88},
        {DRM_FORMAT_R16, DRM_FORMAT_GR1616},
    };
    if ((bits != 8 && bits != 16) || components < 1 || components > 2 ||
        w < 1 || h < 1 || stride < w * components * (bits / 8) || offset > INT_MAX ||
        offset + (size_t)stride * (h - 1) + w * components * (bits / 8) > mem->size)
        return false;

    const EGLint attribs[] = {
        EGL_LINUX_DRM_FOURCC_EXT,           formats[bits == 16][components - 1],
        EGL_WIDTH,                          w,
        EGL_HEIGHT,                         h,
        EGL_DMA_BUF_PLANE0_FD_EXT,          mem->fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT,      offset,
        EGL_DMA_BUF_PLANE0_PITCH_EXT,       stride,
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, DRM_FORMAT_MOD_LINEAR & 0xffffffff,
        EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, DRM_FORMAT_MOD_LINEAR >> 32,
        EGL_NONE
    };
    EGLImageKHR image = ctx->CreateImageKHR(ctx->display, EGL_NO_CONTEXT,
                                            EGL_LINUX_DMA_BUF_EXT, NULL, attribs);
    if (!image) {
        mp_verbose(ctx->log, "The GPU can't use shared memory as a texture (0x%x).\n",
                   eglGetError());
        return false;
    }

    // Errors of earlier calls don't matter here
    GL *gl = ctx->gl;
    while (gl->GetError() != GL_NO_ERROR) {}
    ctx->EGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    bool ok = gl->GetError() == GL_NO_ERROR;
    // The texture keeps what it needs
    ctx->DestroyImageKHR(ctx->display, image);
    if (!ok)
        mp_verbose(ctx->log, "OpenGL can't use shared memory as a texture.\n");
    return ok;
}
