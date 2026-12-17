#include <stdio.h>
#include "lib1/lib1.h"
#include <stdlib.h>


int main(void) {

    int command;
    int exit_code = EXIT_SUCCESS;
    while (scanf("%d", &command) == 1) {
        if (command == 1) {
            int a, b;

            if (scanf("%d %d", &a, &b) != 2) {
                fprintf(stderr, "Expected two integers\n");
                exit_code = EXIT_FAILURE;
                break;
            }

            int result = PrimeCount(a, b);
            printf("PrimeCount(%d, %d) = %d\n", a, b, result);

        } else if (command == 2) {
            int n;

            if (scanf("%d", &n) != 1 || n <= 0) {
                fprintf(stderr, "Expected a positive array length\n");
                exit_code = EXIT_FAILURE;
                break;
            }

            int *array = (int*)malloc((size_t)n * sizeof(int));
            if (array == NULL) {
                perror("malloc");
                exit_code = EXIT_FAILURE;
                break;
            }

            int read_count = 0;
            while (read_count < n &&
                   scanf("%d", &array[read_count]) == 1) {
                ++read_count;
                   }

            if (read_count != n) {
                fprintf(stderr, "Expected %d array elements\n", n);
                free(array);
                exit_code = EXIT_FAILURE;
                break;
            }

            Sort(array, n);

            for (int i = 0; i < n; ++i) {
                printf("%d ", array[i]);
            }
            printf("\n");

            free(array);
        } else {
            printf("Unknown command\n");
        }
    }
    return exit_code;
}
