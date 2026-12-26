#ifndef COURSEWORK_ALLOCATOR_H
#define COURSEWORK_ALLOCATOR_H

#include <stdbool.h>
#include <stddef.h>

typedef enum { BEST_FIT, BUDDY } Algorithm;
typedef struct Allocator Allocator;

typedef struct {
    size_t capacity;       // Объём арены без управляющей структуры.
    size_t requested;      // Сумма размеров живых запросов.
    size_t free_bytes;     // Свободные блоки вместе с их заголовками.
    size_t largest_free;
    size_t free_blocks;
} AllocatorStats;

// Дескриптор размещается в начале переданной области. Памятью владеет вызывающий код.
size_t allocator_overhead(void);
Allocator *createMemoryAllocator(void *realMemory, size_t memory_size, Algorithm algorithm);

// Нулевой размер или недостаток места дают NULL. Выравнивание как для max_align_t.
void *alloc(Allocator *allocator, size_t block_size);
// Принимает NULL или начало живого блока этого аллокатора.
bool allocator_free(Allocator *allocator, void *block);

// Проверка структуры арены и сбор статистики вне измеряемого участка.
bool allocator_inspect(const Allocator *allocator, AllocatorStats *stats);

#endif
