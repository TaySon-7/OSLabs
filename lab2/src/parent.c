#include <stdlib.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

int main(void) {
    char* first_filename = NULL;
    char* second_filename = NULL;
    size_t first_capacity = 0; size_t second_capacity = 0;
    ssize_t first_filename_length, second_filename_length;
    printf("Enter the first file name: ");
    first_filename_length = getline(&first_filename, &first_capacity, stdin);

    if (first_filename_length < 0) {
        fprintf(stderr, "Failed to read file name\n");
        free(first_filename);
        return 1;
    }

    printf("Enter the second file name: ");
    second_filename_length = getline(&second_filename, &second_capacity, stdin);

    if (second_filename_length < 0) {
        fprintf(stderr, "Failed to read file name\n");
        free(first_filename);
        free(second_filename);
        return 1;
    }

    if (first_filename_length > 0 && first_filename[first_filename_length - 1] == '\n') {
        first_filename[first_filename_length - 1] = '\0';
        first_filename_length--;
    }

    if (second_filename_length > 0 && second_filename[second_filename_length - 1] == '\n') {
        second_filename[second_filename_length - 1] = '\0';
        second_filename_length--;
    }

    if (first_filename_length == 0 || second_filename_length == 0) {
        fprintf(stderr, "File name is empty\n");
        free(first_filename);
        free(second_filename);
        return 1;
    }

    if (strcmp(first_filename, second_filename) == 0) {
        fprintf(stderr, "File names must be different\n");
        free(first_filename);
        free(second_filename);
        return 1;
    }

    int first_fd = open(first_filename, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (first_fd < 0) {
        perror("Failed to open first file");
        free(first_filename);
        free(second_filename);
        return 1;
    }

    int second_fd = open(second_filename, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (second_fd < 0) {
        perror("Failed to open second file");
        free(first_filename);
        free(second_filename);
        close(first_fd);
        return 1;
    }

    int first_pipe[2];
    int second_pipe[2];

    if (pipe(first_pipe) == -1) {
        perror("Failed to create first pipe");
        free(first_filename);
        free(second_filename);
        close(first_fd);
        close(second_fd);
        return 1;
    }

    if (pipe(second_pipe) == -1) {
        perror("Failed to create second pipe");
        close(first_pipe[0]);
        close(first_pipe[1]);
        free(first_filename);
        free(second_filename);
        close(first_fd);
        close(second_fd);
        return 1;
    }

    pid_t pid1 = fork();
    if (pid1 < 0) {
        perror("Failed to first fork");
        free(first_filename);
        free(second_filename);
        close(first_pipe[0]);
        close(first_pipe[1]);
        close(second_pipe[0]);
        close(second_pipe[1]);
        close(first_fd);
        close(second_fd);
        return 1;
    }
    if (pid1 == 0) {
        close(first_pipe[1]);
        if (dup2(first_pipe[0], STDIN_FILENO) == -1) {
            perror("Failed to redirect stdin");
            _exit(1);
        }

        if (dup2(first_fd, STDOUT_FILENO) == -1) {
            perror("Failed to redirect stdout");
            _exit(1);
        }

        close(first_pipe[0]);
        close(first_fd);
        close(second_pipe[0]);
        close(second_pipe[1]);
        close(second_fd);


        execl("./child", "child", NULL);

        perror("Failed to exec first child");
        _exit(127);
    }

    pid_t pid2 = fork();
    if (pid2 < 0) {
        perror("Failed to second fork");
        free(first_filename);
        free(second_filename);
        close(first_pipe[0]);
        close(first_pipe[1]);
        close(second_pipe[0]);
        close(second_pipe[1]);
        close(first_fd);
        close(second_fd);

        if (waitpid(pid1, NULL, 0) == -1) {
            perror("Failed to wait for child1");

        }
        return 1;
    }

    if (pid2 == 0) {
        close(second_pipe[1]);
        if (dup2(second_pipe[0], STDIN_FILENO) == -1) {
            perror("Failed to redirect stdin");
            _exit(1);
        }
        if (dup2(second_fd, STDOUT_FILENO) == -1) {
            perror("Failed to redirect stdout");
            _exit(1);
        }
        close(second_pipe[0]);
        close(first_pipe[0]);
        close(first_pipe[1]);
        close(first_fd);
        close(second_fd);

        execl("./child", "child", NULL);

        perror("Failed to exec second child");
        _exit(127);
    }

    close(first_pipe[0]);
    close(second_pipe[0]);

    char* line = NULL;
    size_t capacity = 0;
    ssize_t len = 0;
    int number_line = 1;
    int dest;
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("Failed to ignore SIGPIPE");
        close(first_pipe[1]);
        close(second_pipe[1]);
        waitpid(pid1, NULL, 0);
        waitpid(pid2, NULL, 0);
        return 1;
    }

    int result = 0;

    while ((len = getline(&line, &capacity, stdin)) != -1) {
        if (number_line % 2 == 1) {
            dest = first_pipe[1];
        }
        else {
            dest = second_pipe[1];
        }
        number_line++;
        if (write(dest, line, len) != len) {
            perror("Failed to write to  pipe");
            result = 1;
            break;
        };
    }
    free(line);

    close(first_fd);
    close(second_fd);

    free(first_filename);
    free(second_filename);

    close(first_pipe[1]);
    close(second_pipe[1]);
    int status;
    if (waitpid(pid1, &status, 0) == -1) {
        perror("Failed to wait for child1");
        result = 1;
    }
    else if (WIFEXITED(status)) {
        printf("Child1 exit code: %d\n", WEXITSTATUS(status));
        if (WEXITSTATUS(status) != 0) result = 1;

    }
    else {
        result = 1;
    }
    if (waitpid(pid2, &status, 0) == -1) {
        perror("Failed to wait for child2");
        result = 1;
    }
    else if (WIFEXITED(status)) {
        printf("Child2 exit code: %d\n", WEXITSTATUS(status));;
        if (WEXITSTATUS(status) != 0) result = 1;
    }
    else {
    result = 1;
}
    return result;
}
