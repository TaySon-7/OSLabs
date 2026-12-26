#include "internal.h"

// Номер списка равен показателю степени двойки. Аргумент всегда положителен.
static size_t order_of(size_t size) {
    size_t order = 0;
    while (size > 1) {
        size >>= 1;
        ++order;
    }
    return order;
}

void buddy_init(Allocator *a) {
    // Если арена не равна 2^k, разложим её на выровненные блоки по убыванию.
    size_t offset = 0;
    while (offset < a->capacity) {
        size_t order = order_of(a->capacity - offset);
        size_t size = (size_t) 1 << order;
        list_insert(&a->heads[order], NULL, (FreeBlock *) (a->base + offset), size);
        offset += size;
    }
}

FreeBlock *buddy_take(Allocator *a, size_t needed) {
    size_t target = order_of(needed - 1) + 1;
    size_t order = target;
    while (order < ORDERS && !a->heads[order]) {
        ++order;
    }
    if (order == ORDERS) {
        return NULL;
    }
    FreeBlock *block = a->heads[order];
    list_remove(&a->heads[order], block);
    while (order > target) {
        --order;
        size_t half = (size_t) 1 << order;
        FreeBlock *right = (FreeBlock *) ((unsigned char *) block + half);
        list_insert(&a->heads[order], NULL, right, half);
        block->header.size = half;
    }
    return block;
}

void buddy_return(Allocator *a, FreeBlock *block) {
    size_t size = block->header.size;
    size_t order = order_of(size);
    size_t offset = (size_t) ((unsigned char *) block - a->base);
    while (size < a->capacity) {
        // XOR применяем к смещению, поскольку адрес mmap не обязан быть кратен размеру арены.
        size_t other = offset ^ size;
        if (other > a->capacity - size) {
            break;
        }
        FreeBlock *buddy = (FreeBlock *) (a->base + other);
        if (buddy->header.requested != 0 || buddy->header.size != size) {
            break;
        }
        list_remove(&a->heads[order], buddy);
        if (other < offset) {
            offset = other;
        }
        size *= 2;
        ++order;
    }
    list_insert(&a->heads[order], NULL, (FreeBlock *) (a->base + offset), size);
}
