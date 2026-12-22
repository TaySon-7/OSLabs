# Сквозной профиль системных вызовов лабораторных работ №2–8

Таблица связывает функции исходного кода с фактическими обращениями к ядру.
Точное имя вызова зависит от ОС, архитектуры, версии libc и оптимизаций ядра.
Например, `fork()` на Linux может отображаться как `clone()` или `clone3()`, а
`clock_gettime()` иногда выполняется через vDSO и не попадает в обычный trace.

| Работа | Функции в исходном коде | Что видно на уровне ядра | Назначение |
| --- | --- | --- | --- |
| №2, процессы и `pipe` | `pipe`, `fork`, `dup2`, `execl`, `read`, `write`, `waitpid` | `pipe/pipe2`, `clone/clone3`, `dup2/dup3`, `execve`, `read`, `write`, `wait4/waitid` | Создание детей, перенаправление стандартных потоков, IPC и сбор процессов |
| №3, POSIX Threads | `pthread_create`, `pthread_join` | `clone/clone3`, `mmap`, `futex`, `munmap` | Создание потоков, их стеки, ожидание завершения и синхронизация libc |
| №4, отображаемые файлы | `open`, `ftruncate`, `mmap`, `kqueue`, `kevent`, `kill`, `waitpid`, `munmap` | macOS/BSD: `open`, `ftruncate`, `mmap`, `kqueue`, `kevent`, `kill`, `wait4`, `munmap` | Общая память через файл, события и сигнальная синхронизация процессов |
| №5, динамические библиотеки | `dlopen`, `dlsym`, `dlclose` | `open/openat`, `read`, `mmap`, `mprotect`, `close`, иногда `munmap` | Загрузка библиотеки и отображение её сегментов; поиск символа выполняется загрузчиком в user space |
| №6–8, распределённое дерево | `fork`, `exec`, `prctl`, `zmq_*`, `kill`, `waitpid`, `clock_gettime` | `clone/clone3`, `execve`, `prctl`, `socket`, `bind`, `listen`, `connect`, `accept`, `sendmsg`, `recvmsg`, `poll/epoll_wait`, `kill`, `wait4/waitid` | Дерево процессов, ZeroMQ поверх TCP, heartbeat, остановка и сбор потомков |

Для Linux-процессов трассировка запускается с `strace -ff`, чтобы получить
отдельный файл для каждого PID. Лабораторная №4 использует macOS/BSD `kqueue`,
поэтому её нативный профиль следует снимать через `dtruss`/DTrace либо `ktrace`,
а не ожидать `kqueue` в Linux `strace`.

Важно различать библиотечный и системный интерфейсы: `pthread_create`,
`dlopen`, `dlsym` и `zmq_send` — функции библиотек. В таблице отдельно указаны
вызовы ядра, которыми эти библиотеки реализуют свою работу.
