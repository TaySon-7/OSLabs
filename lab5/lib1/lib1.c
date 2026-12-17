#include "lib1.h"
#include <stdlib.h>
#include <math.h>

int PrimeCount(int A, int B) {
    if (A > B) {
        int tmp = A; A = B; B = tmp;
    }
    if (B < 2) return 0;

    int count = 0;
    for (int x = (A < 2 ? 2 : A); x <= B; ++x) {
        int isPrime = 1;
        for (int d = 2; d < x; ++d) {
            if (x % d == 0) {
                isPrime = 0;
                break;
            }
        }
        if (isPrime) ++count;
    }
    return count;
}

int* Sort(int* array, int n) {
    if (array == NULL || n <= 1) return array;

    for (int i = 0; i < n - 1; ++i) {
        int swapped = 0;
        for (int j = 0; j < n - 1 - i; ++j) {
            if (array[j] > array[j + 1]) {
                int tmp = array[j];
                array[j] = array[j + 1];
                array[j + 1] = tmp;
                swapped = 1;
            }
        }
        if (!swapped) break;
    }
    return array;
}