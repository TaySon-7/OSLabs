#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

// В отличие от assert, проверки работают и при сборке с -DNDEBUG.
#define CHECK(expr) check_result((expr), #expr, __LINE__)

static void check_result(bool ok, const char *expression, int line) {
    if (!ok) {
        fprintf(stderr, "test_allocator.c:%d: %s\n", line, expression);
        exit(EXIT_FAILURE);
    }
}

static AllocatorStats inspect(const Allocator *a) {
    AllocatorStats stats;
    CHECK(allocator_inspect(a, &stats));
    return stats;
}

static void check_empty(Allocator *a, size_t capacity) {
    AllocatorStats stats = inspect(a);
    CHECK(stats.requested == 0);
    CHECK(stats.free_bytes == capacity && stats.largest_free == capacity && stats.free_blocks == 1);
}

static void test_bounds(unsigned char *memory, Algorithm kind) {
    const size_t limit = allocator_overhead() + 4096;
    CHECK(!createMemoryAllocator(NULL, limit, kind));
    CHECK(!createMemoryAllocator(memory + 1, limit - 1, kind));
    CHECK(!createMemoryAllocator(memory, allocator_overhead() + MIN_BLOCK - 1, kind));
    CHECK(!createMemoryAllocator(memory, SIZE_MAX, kind));
    CHECK(!createMemoryAllocator(memory, limit, (Algorithm) 42));
    CHECK(!alloc(NULL, 12));
    CHECK(!allocator_free(NULL, NULL));

    memory[limit] = 0x5a;
    Allocator *a = createMemoryAllocator(memory, limit, kind);
    CHECK(a != NULL && allocator_free(a, NULL));
    CHECK(!alloc(a, 0) && !alloc(a, SIZE_MAX) && !alloc(a, 4096 - sizeof(Header) + 1));
    CHECK(!allocator_free(a, memory));
    check_empty(a, 4096);
    unsigned char *p = alloc(a, 4096 - sizeof(Header));
    CHECK(p && !alloc(a, 1));
    memset(p, 0x7f, 4096 - sizeof(Header));
    CHECK(inspect(a).free_blocks == 0);
    CHECK(!allocator_free(a, p + 1));
    CHECK(allocator_free(a, p));
    CHECK(!allocator_free(a, p));
    CHECK(memory[limit] == 0x5a);
    check_empty(a, 4096);

    a = createMemoryAllocator(memory, allocator_overhead() + MIN_BLOCK, kind);
    p = alloc(a, 1);
    CHECK(p && !alloc(a, 1) && allocator_free(a, p));
    check_empty(a, MIN_BLOCK);
}

static void test_best_fit(void *memory) {
    Allocator *a = createMemoryAllocator(memory, allocator_overhead() + 4096, BEST_FIT);
    void *big = alloc(a, 512);
    void *first = alloc(a, 16);
    void *small = alloc(a, 256);
    void *second = alloc(a, 16);
    CHECK(big && first && small && second);
    CHECK(allocator_free(a, big) && allocator_free(a, small));
    CHECK(inspect(a).free_blocks == 3);
    // Первый подходящий блок больше. В меньшем остатка не хватит на новый заголовок со связями.
    void *chosen = alloc(a, 256 - ALIGNMENT);
    CHECK(chosen == small && inspect(a).free_blocks == 2);
    CHECK(allocator_free(a, chosen));
    CHECK(allocator_free(a, first)); // Слияние сразу с двух сторон.
    CHECK(inspect(a).free_blocks == 2);
    CHECK(alloc(a, 768) == big);
    CHECK(allocator_free(a, big) && allocator_free(a, second));
    check_empty(a, 4096);
}

static void test_adjacent(void *memory, Algorithm kind) {
    Allocator *a = createMemoryAllocator(memory, allocator_overhead() + 1024, kind);
    void *blocks[4];
    for (size_t i = 0; i < 4; ++i) {
        blocks[i] = alloc(a, 256 - sizeof(Header));
        CHECK(blocks[i] != NULL);
    }
    CHECK(!alloc(a, 1));
    // Средние два блока смежные, но принадлежат разным родителям.
    CHECK(allocator_free(a, blocks[1]) && allocator_free(a, blocks[2]));
    AllocatorStats stats = inspect(a);
    CHECK(stats.free_bytes == 512);
    CHECK(stats.largest_free == (kind == BUDDY ? 256 : 512));
    void *combined = alloc(a, 300);
    CHECK((combined != NULL) == (kind == BEST_FIT));
    printf("%-8s  free=%zu B  largest=%zu B  alloc(300)=%s\n", kind == BEST_FIT ? "Best Fit" : "Buddy",
           stats.free_bytes, stats.largest_free, combined ? "OK" : "NULL");
    if (combined) {
        CHECK(allocator_free(a, combined));
    }
    CHECK(allocator_free(a, blocks[0]));
    CHECK(inspect(a).largest_free == (kind == BUDDY ? 512 : 768));
    CHECK(allocator_free(a, blocks[3]));
    check_empty(a, 1024);
}

static void test_buddy(void *memory) {
    Allocator *a = createMemoryAllocator(memory, allocator_overhead() + 1537, BUDDY);
    CHECK(inspect(a).capacity == 1536 && inspect(a).free_blocks == 2);
    void *p = alloc(a, 512 - sizeof(Header) + 1);
    void *q = alloc(a, 480);
    CHECK(p && q && !alloc(a, 1));
    CHECK(allocator_free(a, q) && allocator_free(a, p));
    CHECK(inspect(a).free_bytes == 1536 && inspect(a).largest_free == 1024);
}

typedef struct {
    unsigned char *ptr;
    size_t size;
    unsigned char pattern;
} Slot;

static void check_data(Slot slot) {
    for (size_t i = 0; i < slot.size; ++i) {
        CHECK(slot.ptr[i] == slot.pattern);
    }
}

static uint32_t next_random(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

static void test_random(unsigned char *memory, Algorithm kind, uint32_t seed) {
    enum { SLOTS = 192, CAPACITY = 65536, STEPS = 30000 };
    Allocator *a = createMemoryAllocator(memory, allocator_overhead() + CAPACITY, kind);
    Slot slots[SLOTS] = {0};
    size_t live_bytes = 0;
    size_t refused = 0;
    for (size_t step = 0; step < STEPS; ++step) {
        Slot *slot = &slots[(next_random(&seed) >> 8) % SLOTS];
        if (slot->ptr) {
            check_data(*slot);
            CHECK(allocator_free(a, slot->ptr));
            live_bytes -= slot->size;
            *slot = (Slot){0};
        } else {
            size_t size = 1 + (next_random(&seed) >> 16) % 2048;
            unsigned char *p = alloc(a, size);
            if (p) {
                CHECK((uintptr_t) p % ALIGNMENT == 0);
                CHECK(p >= memory + allocator_overhead() && p <= memory + allocator_overhead() + CAPACITY - size);
                for (size_t j = 0; j < SLOTS; ++j) {
                    Slot other = slots[j];
                    CHECK(!other.ptr || p + size <= other.ptr || other.ptr + other.size <= p);
                }
                *slot = (Slot){p, size, (unsigned char) (step % 251 + 1)};
                memset(p, slot->pattern, size);
                live_bytes += size;
            } else {
                ++refused;
            }
        }
        if (step % 97 == 0) {
            CHECK(inspect(a).requested == live_bytes);
            for (size_t j = 0; j < SLOTS; ++j) {
                check_data(slots[j]);
            }
        }
    }
    CHECK(refused > 0);
    for (size_t j = 0; j < SLOTS; ++j) {
        check_data(slots[j]);
        CHECK(allocator_free(a, slots[j].ptr));
    }
    check_empty(a, CAPACITY);
}

int main(void) {
    printf("alignment=%zu B  header=%zu B  min_block=%zu B  descriptor=%zu B\n",
           (size_t) ALIGNMENT, sizeof(Header), MIN_BLOCK, allocator_overhead());
    size_t size = allocator_overhead() + 65536;
    unsigned char *memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(memory != MAP_FAILED);
    test_bounds(memory, BEST_FIT);
    test_bounds(memory, BUDDY);
    test_best_fit(memory);
    test_adjacent(memory, BEST_FIT);
    test_adjacent(memory, BUDDY);
    test_buddy(memory);
    for (uint32_t seed = 21; seed <= 23; ++seed) {
        test_random(memory, BEST_FIT, seed);
        test_random(memory, BUDDY, seed);
    }
    CHECK(munmap(memory, size) == 0);
    puts("PASS: bounds, best fit, buddy, coalescing, data integrity, 180000 random operations");
    return EXIT_SUCCESS;
}
