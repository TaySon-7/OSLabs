#include "internal.h"

FreeBlock *best_fit_take(Allocator *a, size_t needed) {
    FreeBlock *best = NULL;
    for (FreeBlock *it = a->heads[0]; it; it = it->next) {
        if (it->header.size >= needed && (!best || it->header.size < best->header.size)) {
            best = it;
            if (best->header.size == needed) {
                break;
            }
        }
    }
    if (!best) {
        return NULL;
    }

    FreeBlock *prev = best->prev;
    list_remove(&a->heads[0], best);
    size_t remaining = best->header.size - needed;
    if (remaining >= MIN_BLOCK) {
        FreeBlock *tail = (FreeBlock *) ((unsigned char *) best + needed);
        list_insert(&a->heads[0], prev, tail, remaining);
        best->header.size = needed;
    }
    return best;
}

static bool adjacent(const FreeBlock *left, const FreeBlock *right) {
    return (const unsigned char *) left + left->header.size == (const unsigned char *) right;
}

void best_fit_return(Allocator *a, FreeBlock *block) {
    FreeBlock *prev = NULL;
    for (FreeBlock *it = a->heads[0]; it && (uintptr_t) it < (uintptr_t) block; it = it->next) {
        prev = it;
    }
    // В списке по возрастанию адресов только эти два соседа могут примыкать к блоку.
    if (prev && adjacent(prev, block)) {
        prev->header.size += block->header.size;
        block = prev;
    } else {
        list_insert(&a->heads[0], prev, block, block->header.size);
    }
    if (block->next && adjacent(block, block->next)) {
        block->header.size += block->next->header.size;
        list_remove(&a->heads[0], block->next);
    }
}
