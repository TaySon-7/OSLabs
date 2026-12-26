# Лабораторные работы и курсовой проект по операционным системам

Лабораторные работы по системному программированию. Каждая работа находится в отдельной папке: исходный код или сценарии — рядом с README, отчёт и материалы к нему — в `report/`. Общий `CMakeLists.txt` позволяет собирать реализованные программы из одного проекта.

## Работы

| Папка | Работа | Реализация |
| --- | --- | --- |
| [lab1](lab1/README.md) | №1: профиль системных вызовов | Воспроизводимая трассировка HTTP-загрузки `curl` с помощью `strace` |
| [lab2](lab2/README.md) | №2, вариант 21: взаимодействие процессов | Два дочерних процесса, обмен через `pipe`, разворот строк и запись в два файла |
| [lab3](lab3/README.md) | №3: битоническая сортировка | Многопоточная сортировка с POSIX Threads и ограничением числа потоков через `--threads N` |
| [lab4](lab4/README.md) | №4: отображаемые файлы | Обмен между процессами через `mmap`, сигналы и `kqueue` |
| [lab5](lab5/README.md) | №5: динамические библиотеки | Линковка и загрузка библиотек во время выполнения через `dlopen` |
| [lab6-7-8](lab6-7-8/README.md) | №6–8, вариант 21: распределённая система | Дерево процессов, ZeroMQ, локальные таймеры и heartbeat |
| [coursework](coursework/README.md) | Курсовой проект, вариант 21 | Сравнение аллокаторов Best Fit и Buddy, [итоговый отчёт со Svace](coursework/report/Курсовой%20проект%20—%20вариант%2021%20%28Svace%29.docx) |

## Структура

```text
OSLabs/
├── CMakeLists.txt
├── README.md
├── lab1/
│   ├── README.md
│   ├── scripts/
│   │   └── profile_curl.sh
│   └── report/
│       └── evidence/
├── lab2/
│   ├── CMakeLists.txt
│   ├── README.md
│   ├── src/
│   │   ├── parent.c
│   │   └── child.c
│   └── report/
│       └── evidence/
├── lab3/
│   ├── CMakeLists.txt
│   ├── README.md
│   ├── src/
│   │   └── bitonic_sort.c
│   └── report/
├── lab4/
│   ├── CMakeLists.txt
│   ├── README.md
│   ├── src/
│   │   ├── parent.c
│   │   ├── child.c
│   │   └── shared.h
│   └── report/
├── lab5/
    ├── CMakeLists.txt
    ├── README.md
    ├── program1.c
    ├── program2.c
    ├── lib1/
    ├── lib2/
    └── report/
├── lab6-7-8/
│   ├── CMakeLists.txt
│   ├── README.md
│   ├── src/
│   ├── tests/
│   └── report/
└── coursework/
    ├── CMakeLists.txt
    ├── README.md
    ├── src/
    ├── tests/
    └── report/
```

Отчёты находятся в `labN/report/`. В каталогах `report/evidence/` сохранены логи проверки и выходные файлы. Лабораторная №1 не включена в CMake: она исследует стороннюю программу и запускается отдельным сценарием диагностики в Linux.

## Требования

- macOS или Linux;
- Linux, `strace`, `curl` и Python 3 для лабораторной №1;
- CMake 3.16 или новее;
- компилятор C11;
- POSIX API для лабораторной №2 и POSIX Threads для лабораторной №3;
- macOS/BSD `kqueue` для лабораторной №4;
- macOS `.dylib` и интерфейс `dlopen` для лабораторной №5;
- ZeroMQ и `pkg-config` для лабораторных №6–8.

## Сборка

Все команды выполняются из корня репозитория:

```bash
cmake -S . -B build
cmake --build build
```

Можно собрать отдельную работу:

```bash
cmake --build build --target parent
cmake --build build --target bitonic_sort
cmake --build build --target lab4_parent
cmake --build build --target lab5_program1 lab5_program2
cmake --build build --target lab6_8_controller
cmake --build build --target allocator_tests allocator_bench
```

Цель `parent` также собирает программу `child`, необходимую для её запуска.

## Запуск

Профиль системных вызовов для лабораторной №1 формируется в Linux:

```bash
./lab1/scripts/profile_curl.sh
```

Лабораторная №2 запускается из каталога с обеими собранными программами, поскольку `parent` использует путь `./child`. Из корня репозитория:

```bash
cd build/lab2
./parent
```

Лабораторная №3 запускается из корня репозитория:

```bash
./build/lab3/bitonic_sort --threads 4
```

Лабораторные №4 и №5 запускаются из своих каталогов сборки, поскольку используют относительные пути:

```bash
cd build/lab4
./parent

cd ../lab5
./program1
./program2
```

Контроллер лабораторных №6–8 можно запускать из корня репозитория:

```bash
./build/lab6-7-8/controller
```

Курсовую можно собрать отдельно без зависимостей лабораторных работ. Команды запуска, методика измерений и результаты приведены в [описании проекта](coursework/README.md).

Подробности ввода и примеры приведены в README каждой работы. Каталоги сборки и локальные результаты запуска исключены из Git через `.gitignore`.
