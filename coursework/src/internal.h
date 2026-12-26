#ifndef COURSEWORK_INTERNAL_H
#define COURSEWORK_INTERNAL_H

#include "allocator.h"

#include <limits.h>
#include <stdint.h>

typedef struct {
    _Alignas(max_align_t) size_t size; // Полный размер блока, включая заголовок.
    size_t requested;                 // Ноль только у свободных блоков.
} Header;

// Пока блок свободен, первые байты его данных служат связями списка.
typedef struct FreeBlock {
    Header header;
    struct FreeBlock *prev;
    struct FreeBlock *next;
} FreeBlock;

#define ALIGNMENT _Alignof(max_align_t)
#define MIN_BLOCK sizeof(FreeBlock)
#define ORDERS (sizeof(size_t) * CHAR_BIT)

_Static_assert((MIN_BLOCK & (MIN_BLOCK - 1)) == 0, "Buddy requires a power-of-two minimum block");

struct Allocator {
    _Alignas(max_align_t) unsigned char *base;
    size_t capacity;
    Algorithm algorithm;
    FreeBlock *heads[ORDERS]; // Best Fit использует только список 0.
};

static inline void list_remove(FreeBlock **head, FreeBlock *block) {
    if (block->prev) {
        block->prev->next = block->next;
    } else {
        *head = block->next;
    }
    if (block->next) {
        block->next->prev = block->prev;
    }
}

static inline void list_insert(FreeBlock **head, FreeBlock *prev, FreeBlock *block, size_t size) {
    FreeBlock **position = prev ? &prev->next : head;
    *block = (FreeBlock){{size, 0}, prev, *position};
    if (block->next) {
        block->next->prev = block;
    }
    *position = block;
}

FreeBlock *best_fit_take(Allocator *a, size_t needed);
void best_fit_return(Allocator *a, FreeBlock *block);
void buddy_init(Allocator *a);
FreeBlock *buddy_take(Allocator *a, size_t needed);
void buddy_return(Allocator *a, FreeBlock *block);

#endif
