#include <stdlib.h>
#include <stdio.h>
#include <sys/types.h>
#include <unistd.h>

int main(void) {
    char* line = NULL;
    size_t capacity = 0;
    ssize_t len;
    char* new_line = NULL;
    while ((len = getline(&line, &capacity, stdin)) >= 0) {
        new_line = malloc(len + 1);

        if (new_line == NULL) {
            perror("malloc");
            free(line);
            return 1;
        }

        size_t k = 0;

        for (size_t i = len; i > 0; --i) {
            if (line[i - 1] == '\n') {
                ++k;
                continue;
            }

            new_line[len - i - k] = line[i - 1];
        }

        new_line[len - k] = '\0';

        fprintf(
            stderr,
            "[child PID=%ld] \"%s\" -> \"%s\"\n",
            (long)getpid(),
            line,
            new_line
        );
        printf("%s", new_line);

        if (k > 0) {
            printf("\n");
        }


        free(new_line);
        new_line = NULL;
    }
    free(line);
    line = NULL;
    return 0;
}


