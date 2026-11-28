#include "ec_internal.h"

static void *ec_libc_alloc(void *ctx, size_t size) {
    (void)ctx;
    return malloc(size);
}

static void *ec_libc_realloc(void *ctx, void *ptr, size_t old_size,
                             size_t new_size) {
    (void)ctx;
    (void)old_size;
    return realloc(ptr, new_size);
}

static void ec_libc_free(void *ctx, void *ptr, size_t size) {
    (void)ctx;
    (void)size;
    free(ptr);
}

ec_allocator ec_default_allocator(void) {
    ec_allocator a;
    a.alloc = ec_libc_alloc;
    a.realloc = ec_libc_realloc;
    a.free = ec_libc_free;
    a.ctx = NULL;
    return a;
}

ec_allocator ec_alloc_resolve(const ec_allocator *alloc) {
    if (alloc == NULL || alloc->alloc == NULL || alloc->realloc == NULL ||
        alloc->free == NULL) {
        return ec_default_allocator();
    }
    return *alloc;
}

void *ec_alloc_mem(const ec_allocator *alloc, size_t size) {
    if (size == 0) {
        return NULL;
    }
    return alloc->alloc(alloc->ctx, size);
}

void *ec_realloc_mem(const ec_allocator *alloc, void *ptr, size_t old_size,
                     size_t new_size) {
    if (new_size == 0) {
        if (ptr != NULL) {
            alloc->free(alloc->ctx, ptr, old_size);
        }
        return NULL;
    }
    if (ptr == NULL) {
        return alloc->alloc(alloc->ctx, new_size);
    }
    return alloc->realloc(alloc->ctx, ptr, old_size, new_size);
}

void ec_free_mem(const ec_allocator *alloc, void *ptr, size_t size) {
    if (ptr != NULL) {
        alloc->free(alloc->ctx, ptr, size);
    }
}
