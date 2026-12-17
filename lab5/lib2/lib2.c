#include "lib2.h"
#include <stdlib.h>

int PrimeCount(int A, int B) {
    if (A > B) { int t = A; A = B; B = t; }
    if (B < 2) return 0;


    unsigned char* is_prime = (unsigned char*)malloc((size_t)(B + 1));
    if (!is_prime) return -1;

    for (int i = 0; i <= B; ++i) is_prime[i] = 1;
    is_prime[0] = 0;
    is_prime[1] = 0;

    for (int p = 2; (long long)p * p <= B; ++p) {
        if (is_prime[p]) {
            for (long long m = (long long)p * p; m <= B; m += p)
                is_prime[m] = 0;
        }
    }

    int count = 0;
    int start = (A < 2 ? 2 : A);
    for (int x = start; x <= B; ++x)
        if (is_prime[x]) ++count;

    free(is_prime);
    return count;
}

static void quick_sort(int* a, int left, int right) {
    int i = left, j = right;
    int pivot = a[(left + right) / 2];

    while (i <= j) {
        while (a[i] < pivot) ++i;
        while (a[j] > pivot) --j;
        if (i <= j) {
            int tmp = a[i]; a[i] = a[j]; a[j] = tmp;
            ++i; --j;
        }
    }
    if (left < j)  quick_sort(a, left, j);
    if (i < right) quick_sort(a, i, right);
}

int* Sort(int* array, int n) {
    if (array == NULL || n <= 1) return array;
    quick_sort(array, 0, n - 1);
    return array;
}