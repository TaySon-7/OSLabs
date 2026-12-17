
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
typedef int (*PrimeCountFunction)(int, int);
typedef int *(*SortFunction)(int *, int);
int main(void) {


    const char *library_paths[] = {
        "./lib1/lib1.dylib",
        "./lib2/lib2.dylib"
    };

    int current_library = 0;


    void *handle = dlopen(library_paths[current_library],
                       RTLD_NOW | RTLD_LOCAL);

    if (handle == NULL) {
        fprintf(stderr, "dlopen: %s\n", dlerror());
        return 1;
    }

    printf("Library loaded\n");

    dlerror();

    PrimeCountFunction prime_count = (PrimeCountFunction)dlsym(handle, "PrimeCount");

    const char *error = dlerror();
    if (error != NULL) {
        fprintf(stderr, "dlsym: %s\n", error);

        if (dlclose(handle) != 0) {
            fprintf(stderr, "dlclose: %s\n", dlerror());
        }
        return 1;
    }

    SortFunction sort =
    (SortFunction)dlsym(handle, "Sort");
    error = dlerror();
    if (error != NULL) {
        fprintf(stderr, "dlsym: %s\n", error);

        if (dlclose(handle) != 0) {
            fprintf(stderr, "dlclose: %s\n", dlerror());
        }
        return 1;
    }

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

            int result = prime_count(a, b);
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

            sort(array, n);

            for (int i = 0; i < n; ++i) {
                printf("%d ", array[i]);
            }
            printf("\n");

            free(array);
        }else if (command == 0) {
            if (dlclose(handle) != 0) {
                fprintf(stderr, "dlclose: %s\n", dlerror());
                return 1;
            }

            current_library = 1 - current_library;

            handle = dlopen(library_paths[current_library],
                            RTLD_NOW | RTLD_LOCAL);

            if (handle == NULL) {
                fprintf(stderr, "dlopen: %s\n", dlerror());
                return 1;
            }

            dlerror();

            prime_count =
                (PrimeCountFunction)dlsym(handle, "PrimeCount");

            error = dlerror();
            if (error != NULL) {
                fprintf(stderr, "dlsym: %s\n", error);

                if (dlclose(handle) != 0) {
                    fprintf(stderr, "dlclose: %s\n", dlerror());
                }
                return 1;
            }
            sort = (SortFunction)dlsym(handle, "Sort");
            error = dlerror();
            if (error != NULL) {
                fprintf(stderr, "dlsym: %s\n", error);

                if (dlclose(handle) != 0) {
                    fprintf(stderr, "dlclose: %s\n", dlerror());
                }
                return 1;
            }

            printf("Loaded library: %s\n", library_paths[current_library]);
        } else {
            printf("Unknown command\n");
        }
    }

    if (dlclose(handle) != 0) {
        fprintf(stderr, "dlclose: %s\n", dlerror());
        return 1;
    }

    return exit_code;
}
