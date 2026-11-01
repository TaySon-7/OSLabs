#include <string.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
void *sort_worker(void* arg);
typedef struct SortArgs {
    int *array;
    size_t begin;
    size_t count;
    bool ascending;
    int thread_limit;
} SortArgs;
void compare_swap(int *array, size_t i, size_t j, bool ascending) {
    if (ascending) {
        if (array[i] > array[j]) {
            int temp = array[i];
            array[i] = array[j];
            array[j] = temp;
        }
    }
    else {
        if (array[i] < array[j]) {
            int temp = array[i];
            array[i] = array[j];
            array[j] = temp;
        }
    }
}

void bitonic_merge(int *array, size_t begin, size_t count, bool ascending) {
    if (count < 2) {
        return;
    }
    size_t half = count / 2;
    for (size_t i = begin; i < begin + half; i++) {
        compare_swap(array, i, i + half, ascending);
    }
    bitonic_merge(array, begin, half, ascending);
    bitonic_merge(array, begin + half, half, ascending);
}

void bitonic_sort(int *array, size_t begin, size_t count, bool ascending, int thread_limit) {
    if (count < 2) {
        return;
    }
    size_t half = count / 2;

    if (thread_limit <= 1) {
        bitonic_sort(array, begin, half, true, 1);
        bitonic_sort(array, begin + half, half, false, 1);
        bitonic_merge(array, begin, count, ascending);
        return;
    }

    int left_limit = thread_limit / 2;
    int right_limit = thread_limit - left_limit;

    SortArgs left_args = {
        .array = array,
        .begin = begin,
        .count = half,
        .ascending = true,
        .thread_limit = left_limit
    };

    pthread_t thread;
    int error = pthread_create(&thread, NULL, sort_worker, &left_args);

    if (error != 0) {
        fprintf(stderr, "pthread_create: %s\n", strerror(error));
        exit(EXIT_FAILURE);
    }
    bitonic_sort(array, begin + half, half, false, right_limit);

    error = pthread_join(thread, NULL);

    if (error != 0) {
        fprintf(stderr, "pthread_join: %s\n", strerror(error));
        exit(EXIT_FAILURE);
    }

    bitonic_merge(array, begin, count, ascending);
}



void *sort_worker(void* arg) {
    SortArgs *args = arg;
    bitonic_sort(args->array, args->begin, args->count, args->ascending, args->thread_limit);
    return NULL;
}


int main(int argc, char *argv[]) {
    if (argc != 3 || strcmp(argv[1], "--threads") != 0) {
        fprintf(stderr, "Usage: %s --threads N\n", argv[0]);
        return 1;
    }
    int thread_limit = atoi(argv[2]);
    int array[] = {3, 7, 4, 8, 6, 2, 1, 5};
    size_t count = sizeof(array) / sizeof(array[0]);

    bitonic_sort(array, 0, count, false, thread_limit);
    for (size_t i = 0; i < count; i++) {
        printf("%d ", array[i]);
    }
}