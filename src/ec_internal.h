#ifndef EDITCORE_INTERNAL_H
#define EDITCORE_INTERNAL_H

#include "editcore.h"

#include <stdlib.h>
#include <string.h>

ec_allocator ec_alloc_resolve(const ec_allocator *alloc);
void *ec_alloc_mem(const ec_allocator *alloc, size_t size);
void *ec_realloc_mem(const ec_allocator *alloc, void *ptr, size_t old_size,
                     size_t new_size);
void ec_free_mem(const ec_allocator *alloc, void *ptr, size_t size);

static inline size_t ec_min_size(size_t a, size_t b) {
    return a < b ? a : b;
}

static inline size_t ec_max_size(size_t a, size_t b) {
    return a > b ? a : b;
}

#endif /* EDITCORE_INTERNAL_H */
