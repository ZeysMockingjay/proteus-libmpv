#pragma once

#include "common.h"

// Memory that the processor writes and the GPU samples as textures, without any copy
// in between. This is possible if both use the same RAM, and the driver can share it as
// a dma-buf.

struct gl_shared_ctx;
struct gl_shared_mem;

// Returns NULL if it's not supported. The OpenGL context has to be the same for all
// other functions. Freed with talloc_free(), after all of its memory.
struct gl_shared_ctx *gl_shared_create(void *ta_parent, struct mp_log *log, GL *gl);

// Returns NULL on failure. The memory is mapped until gl_shared_free().
struct gl_shared_mem *gl_shared_alloc(struct gl_shared_ctx *ctx, size_t size, void **data);
void gl_shared_free(struct gl_shared_mem *mem);

// Make the bound 2D texture show a part of the memory. bits is the size of a component
// (8 or 16), and components 1 or 2.
bool gl_shared_bind_texture(struct gl_shared_mem *mem, int bits, int components,
                            int w, int h, size_t offset, int stride);

// Tell the system who uses the memory next. Only needed (and slow) for hardware that
// doesn't keep the caches of the processor and the GPU in sync by itself.
void gl_shared_use_cpu(struct gl_shared_mem *mem);
void gl_shared_use_gpu(struct gl_shared_mem *mem);
