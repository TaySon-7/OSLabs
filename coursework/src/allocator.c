#include "internal.h"

size_t allocator_overhead(void) {
    return sizeof(Allocator);
}

Allocator *createMemoryAllocator(void *realMemory, size_t memory_size, Algorithm algorithm) {
    if (!realMemory || (uintptr_t) realMemory % ALIGNMENT != 0 || memory_size > PTRDIFF_MAX ||
        memory_size < sizeof(Allocator) + MIN_BLOCK || (algorithm != BEST_FIT && algorithm != BUDDY)) {
        return NULL;
    }

    size_t available = memory_size - sizeof(Allocator);
    size_t unit = algorithm == BUDDY ? MIN_BLOCK : ALIGNMENT;
    Allocator *a = realMemory;
    *a = (Allocator){.base = (unsigned char *) realMemory + sizeof(Allocator),
                     .capacity = available - available % unit,
                     .algorithm = algorithm};
    if (algorithm == BEST_FIT) {
        list_insert(&a->heads[0], NULL, (FreeBlock *) a->base, a->capacity);
    } else {
        buddy_init(a);
    }
    return a;
}

void *alloc(Allocator *a, size_t block_size) {
    // Проверяем до сложения и округления, в том числе для запроса SIZE_MAX.
    if (!a || block_size == 0 || block_size > a->capacity - sizeof(Header)) {
        return NULL;
    }
    size_t needed = block_size + sizeof(Header);
    needed = (needed + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    if (needed < MIN_BLOCK) {
        needed = MIN_BLOCK;
    }

    FreeBlock *block = a->algorithm == BEST_FIT ? best_fit_take(a, needed) : buddy_take(a, needed);
    if (!block) {
        return NULL;
    }
    block->header.requested = block_size;
    return (unsigned char *) block + sizeof(Header);
}

static bool in_arena(const Allocator *a, uintptr_t address) {
    uintptr_t base = (uintptr_t) a->base;
    return address >= base && address - base <= a->capacity - MIN_BLOCK && address % ALIGNMENT == 0;
}

static bool valid_header(const Allocator *a, const Header *header, size_t offset) {
    size_t size = header->size;
    if (size < MIN_BLOCK || size > a->capacity - offset || size % ALIGNMENT ||
        header->requested > size - sizeof(Header)) {
        return false;
    }
    return a->algorithm != BUDDY || ((size & (size - 1)) == 0 && offset % size == 0);
}

bool allocator_free(Allocator *a, void *ptr) {
    if (!a) {
        return false;
    }
    if (!ptr) {
        return true;
    }
    uintptr_t address = (uintptr_t) ptr - sizeof(Header);
    if (!in_arena(a, address)) {
        return false;
    }
    FreeBlock *block = (FreeBlock *) address;
    if (block->header.requested == 0 || !valid_header(a, &block->header, address - (uintptr_t) a->base)) {
        return false;
    }
    block->header.requested = 0;
    if (a->algorithm == BEST_FIT) {
        best_fit_return(a, block);
    } else {
        buddy_return(a, block);
    }
    return true;
}

static bool check_lists(const Allocator *a, size_t remaining) {
    size_t count = a->algorithm == BUDDY ? ORDERS : 1;
    for (size_t order = 0; order < count; ++order) {
        const FreeBlock *prev = NULL;
        for (const FreeBlock *it = a->heads[order]; it; it = it->next) {
            if (!remaining || !in_arena(a, (uintptr_t) it) || it->header.requested || it->prev != prev) {
                return false;
            }
            if (a->algorithm == BUDDY) {
                if (it->header.size != ((size_t) 1 << order)) {
                    return false;
                }
            } else if (prev && (uintptr_t) prev >= (uintptr_t) it) {
                return false;
            }
            --remaining;
            prev = it;
        }
    }
    return remaining == 0;
}

bool allocator_inspect(const Allocator *a, AllocatorStats *stats) {
    if (!a || !stats) {
        return false;
    }
    *stats = (AllocatorStats){.capacity = a->capacity};
    bool previous_free = false;
    for (size_t offset = 0; offset < a->capacity;) {
        if (a->capacity - offset < MIN_BLOCK) {
            return false;
        }
        const Header *h = (const Header *) (a->base + offset);
        size_t size = h->size;
        if (!valid_header(a, h, offset)) {
            return false;
        }
        if (h->requested) {
            stats->requested += h->requested;
        } else {
            // Две свободные половины одного родителя должны были слиться.
            if (a->algorithm == BUDDY && (offset & size)) {
                const Header *left = (const Header *) (a->base + (offset ^ size));
                if (!left->requested && left->size == size) {
                    return false;
                }
            } else if (a->algorithm == BEST_FIT && previous_free) {
                return false;
            }
            ++stats->free_blocks;
            stats->free_bytes += size;
            if (size > stats->largest_free) {
                stats->largest_free = size;
            }
        }
        previous_free = h->requested == 0;
        offset += size;
    }
    return check_lists(a, stats->free_blocks);
}
