#include <string.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdlib.h>
#include "shared.h"
#include <signal.h>
#include <sys/event.h>
#include <errno.h>
#include <stdbool.h>
size_t mmap_size = sizeof(SharedData);
typedef struct {
    SharedData *data;
    pid_t pid;
} ChildProcess;

int prepare_shared(ChildProcess *child, const char *filename) {
    int fd = open(filename, O_RDWR | O_CREAT, 0600);
    if (fd == -1) {
        perror("open");
        return -1;
    }

    if (ftruncate(fd, mmap_size) == -1) {
        perror("ftruncate");
        close(fd);
        return -1;
    }

    SharedData *data = mmap(
        NULL, mmap_size,
        PROT_READ | PROT_WRITE,
        MAP_SHARED, fd, 0
    );

    if (data == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return -1;
    }

    if (close(fd) == -1) {
        perror("close");
        munmap(data, mmap_size);
        return -1;
    }

    data->stop = 0;

    child->data = data;
    child->pid = -1;

    return 0;
}


int main(void) {
    sigset_t blocked_signals;

    sigemptyset(&blocked_signals);
    sigaddset(&blocked_signals, SIGUSR1);
    sigaddset(&blocked_signals, SIGUSR2);

    if (sigprocmask(SIG_BLOCK, &blocked_signals, NULL) == -1) {
        perror("sigprocmask");
        return 1;
    }

    char* first_filename = NULL;
    char* second_filename = NULL;
    size_t first_capacity = 0;
    size_t second_capacity = 0;

    printf("Enter the first file name: ");
    ssize_t first_filename_length = getline(&first_filename, &first_capacity, stdin);
    if (first_filename_length < 0) {
        fprintf(stderr, "Failed to read file name\n");
        free(first_filename);
        return 1;
    }

    printf("Enter the second file name: ");
    ssize_t second_filename_length = getline(&second_filename, &second_capacity, stdin);
    if (second_filename_length < 0) {
        fprintf(stderr, "Failed to read file name\n");
        free(first_filename);
        free(second_filename);
        return 1;
    }

    if (first_filename_length > 0 && first_filename[first_filename_length - 1] == '\n') {
        first_filename[--first_filename_length] = '\0';
    }

    if (second_filename_length > 0 && second_filename[second_filename_length - 1] == '\n') {
        second_filename[--second_filename_length] = '\0';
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

    ChildProcess children[2];

    if (prepare_shared(&children[0], "shared_file1.txt") == -1) {
        free(first_filename);
        free(second_filename);
        return 1;
    }

    if (prepare_shared(&children[1], "shared_file2.txt") == -1) {
        free(first_filename);
        free(second_filename);
        munmap(children[0].data, mmap_size);
        return 1;
    }

    children[0].pid = fork();
    if (children[0].pid == -1) {
        perror("fork");
        free(first_filename);
        free(second_filename);
        munmap(children[0].data, mmap_size);
        munmap(children[1].data, mmap_size);
        return 1;
    }
    if (children[0].pid == 0) {

        execl("./child", "child1", "shared_file1.txt", first_filename, (char*)NULL);

        perror("execl");

        _exit(127);
    }
    children[1].pid = fork();
    if (children[1].pid == -1) {
        perror("fork");
        free(first_filename);
        free(second_filename);
        munmap(children[0].data, mmap_size);
        munmap(children[1].data, mmap_size);
        return 1;
    }
    if (children[1].pid == 0) {

        execl("./child", "child2", "shared_file2.txt", second_filename, (char*)NULL);
        perror("execl");
        _exit(127);
    }

    free(first_filename);
    free(second_filename);

    int kq = kqueue();

    if (kq == -1) {
        perror("kqueue");

        if (waitpid(children[0].pid, NULL, WNOHANG) == -1) {
            perror("waitpid");
        }

        munmap(children[0].data, mmap_size);
        return 1;
    }

    struct kevent changes[3];

    EV_SET(&changes[0], SIGUSR2, EVFILT_SIGNAL,
           EV_ADD, 0, 0, NULL);

    EV_SET(&changes[1], children[0].pid, EVFILT_PROC,
           EV_ADD, NOTE_EXIT, 0, NULL);

    EV_SET(&changes[2], children[1].pid, EVFILT_PROC,
       EV_ADD, NOTE_EXIT, 0, NULL);

    if (kevent(kq, changes, 3, NULL, 0, NULL) == -1) {
        perror("kevent register");

        if (waitpid(children[0].pid, NULL, WNOHANG) == -1) {
            perror("waitpid");
        }

        close(kq);
        munmap(children[0].data, mmap_size);
        return 1;
    }

    int result = 0;



    char* line = NULL;
    size_t capacity = 0;
    bool flag = true;
    int current_child = 0;
    size_t remaining = 0;
    while (1) {
        if (flag) {
            if (remaining == 0) {
                printf("Enter a line");

                ssize_t len = getline(&line, &capacity, stdin);
                if (len == -1) {
                    if (!feof(stdin)) {
                        perror("getline");
                        result = 1;
                    }
                    break;
                }
                if (len > 0 && line[len - 1] == '\n') {
                    --len;
                }

                remaining = (size_t)len;
            }

            size_t chunk_length = remaining;
            if (chunk_length > TEXT_CAPACITY - 1) {
                chunk_length = TEXT_CAPACITY - 1;
            }

            remaining -= chunk_length;

            children[current_child].data->length = chunk_length;
            children[current_child].data->stop = 0;
            children[current_child].data->last_chunk = (remaining == 0);
            memcpy(children[current_child].data->text, line + remaining, (size_t)chunk_length);

            if (kill(children[current_child].pid, SIGUSR1) == -1) {
                perror("kill SIGUSR1");

                pid_t waited = waitpid(children[current_child].pid, NULL, WNOHANG);

                if (waited == 0) {
                    fprintf(stderr, "Child has not finished yet\n");
                } else if (waited == -1) {
                    perror("waitpid");
                }

                munmap(children[current_child].data, mmap_size);
                close(kq);
                return 1;
            }
        }
        struct kevent events[3];

        int count = kevent(kq, NULL, 0, events, 3, NULL);

        if (count == -1) {
            if (errno == EINTR) {
                flag = false;
                continue;
            }

            perror("kevent wait");
            free(line);
            close(kq);
            munmap(children[0].data, mmap_size);
            return 1;
        }

        int child_finished = 0;

        for (int i = 0; i < count; ++i) {
            if (events[i].filter == EVFILT_PROC &&
                (events[i].fflags & NOTE_EXIT)) {
                child_finished = 1;
                pid_t finished_pid = (pid_t)events[i].ident;

                if (waitpid(finished_pid, NULL, 0) == -1) {
                    perror("waitpid");
                }
                }
        }

        if (child_finished) {
            fprintf(stderr, "Child finished unexpectedly\n");

            free(line);
            close(kq);
            munmap(children[0].data, mmap_size);
            munmap(children[1].data, mmap_size);
            return 1;
        }

        printf("parent PID=%ld: %s\n", (long)getpid(), children[current_child].data->text);
        if (remaining == 0) {
            current_child = 1 - current_child;
        }
        flag = true;
    }
    free(line);

    for (int i = 0; i < 2; ++i) {
        children[i].data->stop = 1;

        if (kill(children[i].pid, SIGUSR1) == -1) {
            perror("kill SIGUSR1 (stop)");

            munmap(children[0].data, mmap_size);
            munmap(children[1].data, mmap_size);
            close(kq);
            return 1;
        }
    }


    for (int i = 0; i < 2; ++i) {
        int status;

        if (waitpid(children[i].pid, &status, 0) == -1) {
            perror("waitpid");
            result = 1;
        } else if (!WIFEXITED(status) ||
                   WEXITSTATUS(status) != 0) {
            fprintf(stderr, "Child %d failed\n", i + 1);
            result = 1;
                   }
    }

    for (int i = 0; i < 2; ++i) {
        if (munmap(children[i].data, mmap_size) == -1) {
            perror("munmap");
            result = 1;
        }
    }

    if (close(kq) == -1) {
        perror("close kqueue");
        result = 1;
    }

    return result;
}
