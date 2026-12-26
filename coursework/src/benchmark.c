#include "allocator.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

enum { ARENA = 1024 * 1024, SLOTS = 1024, ROUNDS = 64, REPEATS = 9, ATTEMPTS = 12288 };
typedef enum { EXACT, OVER, MIXED, CHURN } Profile;

typedef struct {
    size_t index[SLOTS];
    size_t size[SLOTS];
} Batch;

typedef struct {
    double allocation;
    double release;
} Timing;

static const char *const profiles[] = {"112", "113", "mixed", "churn"};
static const char *const names[] = {"Best Fit", "Buddy"};
static Batch trace[ROUNDS + 1];

static void fail(const char *message) {
    fprintf(stderr, "%s\n", message);
    exit(EXIT_FAILURE);
}

static uint32_t random_value(uint32_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static size_t request_size(Profile profile, uint32_t *seed) {
    if (profile == EXACT || profile == OVER) {
        return profile == EXACT ? 112 : 113;
    }
    return 16 + random_value(seed) % 993;
}

static void prepare_trace(Profile profile, size_t rounds) {
    uint32_t seed = 21;
    for (size_t r = 0; r <= rounds; ++r) {
        Batch *batch = &trace[r];
        for (size_t i = 0; i < SLOTS; ++i) {
            batch->size[i] = request_size(profile, &seed);
            batch->index[i] = i;
        }
        for (size_t i = SLOTS - 1; i > 0; --i) {
            size_t j = random_value(&seed) % (i + 1);
            size_t tmp = batch->index[i];
            batch->index[i] = batch->index[j];
            batch->index[j] = tmp;
        }
    }
}

static uint64_t now_ns(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (uint64_t) time.tv_sec * UINT64_C(1000000000) + (uint64_t) time.tv_nsec;
}

static Allocator *reset(void *memory, Algorithm kind) {
    Allocator *a = createMemoryAllocator(memory, allocator_overhead() + ARENA, kind);
    if (!a) {
        fail("Ошибка инициализации аллокатора");
    }
    return a;
}

static void check_empty(const Allocator *a) {
    AllocatorStats stats;
    if (!allocator_inspect(a, &stats) || stats.requested != 0 || stats.largest_free != ARENA) {
        fail("После освобождения арена не восстановлена");
    }
}

static void allocate_batch(Allocator *a, void **slots, const Batch *batch, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        void *block = alloc(a, batch->size[i]);
        if (!block) {
            fail("Отказ в серии замеров скорости");
        }
        slots[batch->index[i]] = block;
    }
}

static void free_batch(Allocator *a, void **slots, const Batch *batch, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (!allocator_free(a, slots[batch->index[i]])) {
            fail("Ошибка освобождения");
        }
    }
}

static Timing measure(void *memory, Algorithm kind, size_t count, size_t rounds) {
    void *slots[SLOTS];
    Allocator *a = reset(memory, kind);
    allocate_batch(a, slots, &trace[0], SLOTS);

    uint64_t alloc_time = 0;
    uint64_t free_time = 0;
    for (size_t r = 1; r <= rounds; ++r) {
        // Перестановка не содержит повторов. В режиме churn половина блоков остаётся жить.
        uint64_t start = now_ns();
        free_batch(a, slots, &trace[r], count);
        uint64_t middle = now_ns();
        allocate_batch(a, slots, &trace[r], count);
        uint64_t end = now_ns();
        free_time += middle - start;
        alloc_time += end - middle;
    }

    free_batch(a, slots, &trace[0], SLOTS);
    check_empty(a);
    double operations = (double) (rounds * count);
    return (Timing){(double) alloc_time / operations, (double) free_time / operations};
}

static int compare_double(const void *x, const void *y) {
    double left = *(const double *) x;
    double right = *(const double *) y;
    return (left > right) - (left < right);
}

static double median(double *times, size_t n) {
    qsort(times, n, sizeof(*times), compare_double);
    return times[n / 2]; // Для обоих режимов число повторов нечётное.
}

static void run_timings(void *memory, bool csv, bool quick) {
    const size_t rounds = quick ? 2 : ROUNDS;
    const size_t repeats = quick ? 1 : REPEATS;
    puts(csv ? "profile,algorithm,trial,operations_per_kind,alloc_ns,free_ns"
             : "Медиана времени (нс/операцию)\nprofile  algorithm    operations     alloc       free");
    for (Profile profile = EXACT; profile <= CHURN; ++profile) {
        size_t count = profile == CHURN ? SLOTS / 2 : SLOTS;
        prepare_trace(profile, rounds);
        double allocations[2][REPEATS];
        double releases[2][REPEATS];
        // Нулевой прогон разогревает обе реализации. Порядок в каждой паре меняется.
        for (size_t trial = 0; trial <= repeats; ++trial) {
            for (size_t i = 0; i < 2; ++i) {
                Algorithm kind = (trial + i) % 2 == 0 ? BEST_FIT : BUDDY;
                Timing result = measure(memory, kind, count, rounds);
                if (trial == 0) {
                    continue;
                }
                allocations[kind][trial - 1] = result.allocation;
                releases[kind][trial - 1] = result.release;
                if (csv) {
                    printf("%s,%s,%zu,%zu,%.4f,%.4f\n", profiles[profile], names[kind], trial, count * rounds,
                           result.allocation, result.release);
                }
            }
        }
        if (!csv) {
            for (Algorithm kind = BEST_FIT; kind <= BUDDY; ++kind) {
                printf("%-8s %-10s %11zu %10.2f %10.2f\n", profiles[profile], names[kind], count * rounds,
                       median(allocations[kind], repeats), median(releases[kind], repeats));
            }
        }
    }
}

static void run_capacity(void *memory, bool csv) {
    // Буфер стенда занимает 96 КиБ на 64-битной системе. Храним его вне стека и измеряемой арены.
    static void *blocks[ATTEMPTS];
    const size_t region_size = allocator_overhead() + ARENA;
    puts(csv ? "profile,algorithm,attempts,accepted,requested_bytes,free_bytes,region_bytes,utilization_pct"
             : "\nЗаполнение памяти\nprofile  algorithm     attempts    accepted   payload (B)  utilization");
    for (Profile profile = EXACT; profile <= MIXED; ++profile) {
        for (Algorithm kind = BEST_FIT; kind <= BUDDY; ++kind) {
            Allocator *a = reset(memory, kind);
            uint32_t seed = 21;
            size_t accepted = 0;
            size_t payload = 0;
            for (size_t i = 0; i < ATTEMPTS; ++i) {
                size_t size = request_size(profile, &seed);
                void *p = alloc(a, size);
                if (p) {
                    blocks[accepted++] = p;
                    payload += size;
                }
            }
            AllocatorStats stats;
            if (!allocator_inspect(a, &stats) || !accepted || accepted == ATTEMPTS || payload != stats.requested) {
                fail("Некорректный результат заполнения");
            }
            double utilization = 100.0 * (double) payload / (double) region_size;
            if (csv) {
                printf("%s,%s,%d,%zu,%zu,%zu,%zu,%.4f\n", profiles[profile], names[kind], ATTEMPTS, accepted,
                       payload, stats.free_bytes, region_size, utilization);
            } else {
                printf("%-8s %-10s %10d %11zu %13zu %11.2f%%\n", profiles[profile], names[kind], ATTEMPTS,
                       accepted, payload, utilization);
            }
            while (accepted > 0) {
                if (!allocator_free(a, blocks[--accepted])) {
                    fail("Ошибка возврата блока при очистке");
                }
            }
            check_empty(a);
        }
    }
}

int main(int argc, char **argv) {
    bool quick = argc == 2 && strcmp(argv[1], "--quick") == 0;
    bool timings = argc == 2 && strcmp(argv[1], "--timings") == 0;
    bool capacity = argc == 2 && strcmp(argv[1], "--capacity") == 0;
    if (argc != 1 && !quick && !timings && !capacity) {
        fprintf(stderr, "Usage: %s [--quick | --timings | --capacity]\n", argv[0]);
        return EXIT_FAILURE;
    }
    size_t size = allocator_overhead() + ARENA;
    void *memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        perror("mmap");
        return EXIT_FAILURE;
    }
    memset(memory, 0, size); // Первое обращение к страницам происходит до запуска таймера.
    if (!capacity) {
        run_timings(memory, timings, quick);
    }
    if (!timings) {
        run_capacity(memory, capacity);
    }
    if (munmap(memory, size) != 0) {
        perror("munmap");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
