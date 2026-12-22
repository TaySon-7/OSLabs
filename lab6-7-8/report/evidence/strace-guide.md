# Трассировка лабораторных работ №6–8 в Linux

Собрать проект и запустить контроллер под `strace`:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --target lab6_8_controller
strace -ff -tt -T -s 160 -o lab6-8.trace \
  -e trace=process,signal,network,desc,clock,nanosleep \
  ./build/lab6-7-8/controller
```

В контроллере выполнить:

```text
create 10 -1
create 20 10
exec 20 start
exec 20 time
heartbit 500
remove 10
quit
```

`-ff` создаст отдельный файл для каждого PID. Основные наблюдаемые вызовы:

| Действие | Что искать в трассе |
|---|---|
| создание узла | `clone`/`clone3` (реализация `fork` в Linux), затем `execve` |
| локальный ZeroMQ IPC | `socket`, `bind`, `listen`, `connect`, `accept`, `send*`, `recv*`, `poll`/`epoll_wait` |
| неблокирующий stdin | `fcntl`, `read` |
| сигналы | `rt_sigaction`, `kill`, доставка `SIGCHLD` |
| сбор завершившихся детей | `wait4`/`waitid` (реализация `waitpid`) |
| завершение и очистка | `close`, `exit_group`; при тайм-ауте — `kill(SIGKILL)` |

`clock_gettime(CLOCK_MONOTONIC, ...)` иногда выполняется через vDSO и поэтому может не появиться в обычной трассе `strace`. Вызовы `zmq_*` сами не являются системными вызовами: системные сетевые операции внутри них выполняет `libzmq` и её служебные потоки.
