#include <string.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>
#include "shared.h"
#include <signal.h>
#include <sys/event.h>
#include <errno.h>
int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <shared_file> <output_file>\n", argv[0]);
        return 1;
    }

    pid_t parent_pid = getppid();

    if (parent_pid <= 1) {
        fprintf(stderr, "Parent process is unavailable\n");
        return 1;
    }
    size_t mmap_size = sizeof(SharedData);
    const int fd = open(argv[1], O_RDWR);
    if (fd == -1) {
        perror("open");
        return 1;
    }
    SharedData *data = mmap(NULL, mmap_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return 1;
    }

    int kq = kqueue();

    if (kq == -1) {
        perror("kqueue");
        munmap(data, mmap_size);
        close(fd);
        return 1;
    }

    struct kevent changes[2];

    EV_SET(&changes[0], SIGUSR1, EVFILT_SIGNAL,
           EV_ADD, 0, 0, NULL);

    EV_SET(&changes[1], parent_pid, EVFILT_PROC,
           EV_ADD, NOTE_EXIT, 0, NULL);
    if (kevent(kq, changes, 2, NULL, 0, NULL) == -1) {
        perror("kevent register");
        close(kq);
        munmap(data, mmap_size);
        close(fd);
        return 1;
    }

    sigset_t pending_signals;

    if (sigpending(&pending_signals) == -1) {
        perror("sigpending");
        close(kq);
        munmap(data, mmap_size);
        close(fd);
        return 1;
    }

    if (sigismember(&pending_signals, SIGUSR1) == 1) {
        if (kill(getpid(), SIGUSR1) == -1) {
            perror("kill pending SIGUSR1");
            close(kq);
            munmap(data, mmap_size);
            close(fd);
            return 1;
        }
    }


    int result = 0;
    int output_fd = open(argv[2],
                     O_WRONLY | O_CREAT | O_TRUNC,
                     0644);
    if (output_fd == -1) {
        perror("open");
        close(kq);
        munmap(data, mmap_size);
        close(fd);
        return 1;
    }
    while (1) {
        if (getppid() != parent_pid) {
            fprintf(stderr, "Parent process is unavailable\n");
            result = 1;
            break;
        }

        struct kevent events[2];

        int count = kevent(kq, NULL, 0, events, 2, NULL);

        if (count == -1) {
            if (errno == EINTR) {
                continue;
            }

            perror("kevent wait");
            result = 1;
            break;
        }

        int parent_finished = 0;
        int line_ready = 0;

        for (int i = 0; i < count; ++i) {
            if (events[i].filter == EVFILT_PROC &&
                (events[i].fflags & NOTE_EXIT)) {
                parent_finished = 1;
                }

            if (events[i].filter == EVFILT_SIGNAL &&
                events[i].ident == SIGUSR1) {
                line_ready = 1;
                }
        }

        if (parent_finished) {
            fprintf(stderr, "Parent process finished\n");
            result = 1;
            break;
        }

        if (!line_ready) {
            continue;
        }

        if (data->stop == 1) {
            break;
        }

        size_t len = data->length;
        char* new_line = malloc(len + 1);

        if (new_line == NULL) {
            perror("malloc");
            result = 1;
            break;
        }

        size_t k = 0;

        for (size_t i = len; i > 0; --i) {
            if (data->text[i - 1] == '\n') {
                ++k;
                continue;
            }

            new_line[len - i - k] = data->text[i - 1];
        }

        new_line[len - k] = '\0';


        memcpy(data->text, new_line, len - k + 1);
        data->length = len - k;;

        free(new_line);
        new_line = NULL;


        ssize_t written = write(output_fd, data->text, data->length);
        if (written == -1) {
            perror("write text");
            result = 1;
            break;
        }
        if ((size_t)written != data->length) {
            fprintf(stderr, "Incomplete write of text\n");
            result = 1;
            break;
        }
        if (data->last_chunk) {
            ssize_t newline_written = write(output_fd, "\n", 1);
            if (newline_written == -1) {
                perror("write newline");
                result = 1;
                break;
            }
            if (newline_written != 1) {
                fprintf(stderr, "Incomplete write of newline\n");
                result = 1;
                break;
            }
        }

        fprintf(stderr, "child PID=%ld: %s\n", (long)getpid(), data->text);

        if (kill(parent_pid, SIGUSR2) == -1) {
            perror("kill SIGUSR2");
            result = 1;
            break;
        }
    }

    if (close(output_fd) == -1) {
        perror("close output file");
        result = 1;
    }
    if (munmap(data, mmap_size) == -1) {
        perror("munmap");
        result = 1;
    }
    if (close(fd) == -1) {
        perror("close");
        result = 1;
    }
    if (close(kq) == -1) {
        perror("close kqueue");
        result = 1;
    }
    return result;
}
