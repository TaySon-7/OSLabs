#include <stdio.h>
#include "lib1.h"

int main(void) {
    printf("PrimeCount(1, 10) = %d (ожидается 4)\n", PrimeCount(1, 10));
    printf("PrimeCount(10, 30) = %d (ожидается 6)\n", PrimeCount(10, 30));

    int arr[] = {5, 2, 9, 1, 5, 6};
    int n = sizeof(arr) / sizeof(arr[0]);
    Sort(arr, n);
    printf("Sort: ");
    for (int i = 0; i < n; ++i) printf("%d ", arr[i]);
    printf("\n(ожидается: 1 2 5 5 6 9)\n");
    return 0;
}
