#ifndef LAB4_SHARED_H
#define LAB4_SHARED_H

#include <stddef.h>

#define TEXT_CAPACITY 1024

typedef struct {
    size_t length;
    int stop;
    int last_chunk;
    char text[TEXT_CAPACITY];
} SharedData;

#endif