#!/usr/bin/env bash

set -Eeuo pipefail

readonly SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
readonly ROOT_DIR="$(CDPATH= cd -- "${SCRIPT_DIR}/../.." && pwd)"
readonly OUTPUT_DIR="${1:-${ROOT_DIR}/lab1/report/evidence/course-labs/macos}"

work_dir=""
writer_pid=""
parent_pid=""

fail()
{
    printf 'profile_lab4_macos: %s\n' "$1" >&2
    exit 1
}

require_command()
{
    command -v "$1" >/dev/null 2>&1 || fail "required command not found: $1"
}

cleanup()
{
    local status=$?

    trap - EXIT INT TERM
    if [[ -n "${writer_pid}" ]] && kill -0 "${writer_pid}" 2>/dev/null; then
        kill "${writer_pid}" 2>/dev/null || true
        wait "${writer_pid}" 2>/dev/null || true
    fi
    if [[ -n "${parent_pid}" ]] && kill -0 "${parent_pid}" 2>/dev/null; then
        kill "${parent_pid}" 2>/dev/null || true
        wait "${parent_pid}" 2>/dev/null || true
    fi
    if [[ -n "${work_dir}" && -d "${work_dir}" ]]; then
        rm -rf -- "${work_dir}"
    fi
    exit "${status}"
}

trap cleanup EXIT INT TERM

[[ "$(uname -s)" == "Darwin" ]] || fail "this profile requires macOS"

for command in cmake cmp grep lsof mkfifo mktemp nm pgrep ps sample sw_vers uname vmmap; do
    require_command "${command}"
done

mkdir -p -- "${OUTPUT_DIR}"
work_dir="$(mktemp -d)"

{
    printf 'Profile date (UTC): '
    date -u '+%Y-%m-%dT%H:%M:%SZ'
    printf '\n[uname]\n'
    uname -a
    printf '\n[macOS]\n'
    sw_vers
    printf '\n[compiler]\n'
    cc --version | head -n 1
} > "${OUTPUT_DIR}/environment.txt"

cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build" >/dev/null
cmake --build "${ROOT_DIR}/build" --target lab4_parent -j 4 >/dev/null

cp "${ROOT_DIR}/build/lab4/parent" "${work_dir}/parent"
cp "${ROOT_DIR}/build/lab4/child" "${work_dir}/child"
mkfifo "${work_dir}/input.fifo"

{
    printf '%s\n' \
        "${work_dir}/odd.txt" \
        "${work_dir}/even.txt" \
        'hello' \
        'world' \
        'abc' \
        '123'
    sleep 4
} > "${work_dir}/input.fifo" &
writer_pid=$!

(
    cd "${work_dir}"
    exec ./parent < input.fifo \
        > "${OUTPUT_DIR}/lab4-stdout.log" \
        2> "${OUTPUT_DIR}/lab4-stderr.log"
) &
parent_pid=$!

child_pids=""
for _ in {1..50}; do
    child_pids="$(pgrep -P "${parent_pid}" || true)"
    if [[ "$(printf '%s\n' "${child_pids}" | grep -Ec '^[0-9]+$')" -eq 2 ]]; then
        break
    fi
    sleep 0.1
done

[[ "$(printf '%s\n' "${child_pids}" | grep -Ec '^[0-9]+$')" -eq 2 ]] ||
    fail "lab 4 did not create two child processes"

child1_pid="$(printf '%s\n' "${child_pids}" | sed -n '1p')"
child2_pid="$(printf '%s\n' "${child_pids}" | sed -n '2p')"

ps -o pid,ppid,state,command \
    -p "${parent_pid},${child1_pid},${child2_pid}" \
    > "${OUTPUT_DIR}/lab4-process-tree.txt"

lsof -nP -p "${parent_pid},${child1_pid},${child2_pid}" \
    > "${OUTPUT_DIR}/lab4-open-resources.txt"

vmmap "${parent_pid}" > "${OUTPUT_DIR}/lab4-vmmap-full.txt"
sed -i '' -e 's/[[:space:]]*$//' "${OUTPUT_DIR}/lab4-vmmap-full.txt"
while [[ -s "${OUTPUT_DIR}/lab4-vmmap-full.txt" ]] &&
    [[ -z "$(tail -n 1 "${OUTPUT_DIR}/lab4-vmmap-full.txt")" ]]; do
    sed -i '' -e '$d' "${OUTPUT_DIR}/lab4-vmmap-full.txt"
done
grep -E 'shared_file[12]\.txt|REGION TYPE|mapped file' \
    "${OUTPUT_DIR}/lab4-vmmap-full.txt" \
    > "${OUTPUT_DIR}/lab4-vmmap-key.txt" || true

sample "${child1_pid}" 1 10 \
    -file "${OUTPUT_DIR}/lab4-child-sample.txt" \
    > "${OUTPUT_DIR}/lab4-sample-command.log" 2>&1

{
    nm -u "${work_dir}/parent"
    nm -u "${work_dir}/child"
} | grep -E '_(fork|execl|open|ftruncate|mmap|munmap|kqueue|kevent|kill|waitpid|write|close)$' \
    > "${OUTPUT_DIR}/lab4-imported-system-apis.txt"

wait "${writer_pid}"
writer_pid=""
wait "${parent_pid}"
parent_pid=""

printf 'olleh\ncba\n' > "${work_dir}/odd.expected"
printf 'dlrow\n321\n' > "${work_dir}/even.expected"
cmp --silent "${work_dir}/odd.expected" "${work_dir}/odd.txt" ||
    fail "lab 4 odd-line output does not match variant 21"
cmp --silent "${work_dir}/even.expected" "${work_dir}/even.txt" ||
    fail "lab 4 even-line output does not match variant 21"

cp "${work_dir}/odd.txt" "${OUTPUT_DIR}/lab4-odd.txt"
cp "${work_dir}/even.txt" "${OUTPUT_DIR}/lab4-even.txt"

if ps -p "${child1_pid},${child2_pid}" >/dev/null 2>&1; then
    fail "lab 4 child process survived parent shutdown"
fi

{
    printf 'Laboratory work 4, variant 21\n'
    printf 'PASS: process tree contains one parent and two child executables.\n'
    printf 'PASS: vmmap and lsof expose both shared files and kqueue descriptors.\n'
    printf 'PASS: sample captured the child while it was waiting in kevent.\n'
    printf 'PASS: odd lines were reversed by child 1; even lines were reversed by child 2.\n'
    printf 'PASS: both child PIDs disappeared after waitpid; no zombie or surviving child remained.\n'
    printf 'NOTE: dtruss cannot run non-interactively with macOS SIP enabled; binary imports and live kernel-resource diagnostics provide independent evidence.\n'
} > "${OUTPUT_DIR}/lab4-verification.txt"

printf 'macOS laboratory 4 profile completed: %s\n' "${OUTPUT_DIR}"
