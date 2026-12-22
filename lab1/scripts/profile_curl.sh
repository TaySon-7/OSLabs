#!/usr/bin/env bash

set -Eeuo pipefail

readonly SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
readonly LAB_DIR="$(CDPATH= cd -- "${SCRIPT_DIR}/.." && pwd)"
readonly OUTPUT_DIR="${1:-${LAB_DIR}/report/evidence}"
readonly TEST_PORT="18080"
readonly TEST_URL="http://127.0.0.1:${TEST_PORT}/index.html"

work_dir=""
server_pid=""

fail()
{
    printf 'profile_curl: %s\n' "$1" >&2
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
    if [[ -n "${server_pid}" ]] && kill -0 "${server_pid}" 2>/dev/null; then
        kill "${server_pid}" 2>/dev/null || true
        wait "${server_pid}" 2>/dev/null || true
    fi
    if [[ -n "${work_dir}" && -d "${work_dir}" ]]; then
        rm -rf -- "${work_dir}"
    fi
    exit "${status}"
}

trap cleanup EXIT INT TERM

require_command awk
require_command cmp
require_command curl
require_command mktemp
require_command python3
require_command strace
require_command uname

mkdir -p -- "${OUTPUT_DIR}"
work_dir="$(mktemp -d)"

printf '%s\n' \
    '<!doctype html>' \
    '<html lang="en"><head><meta charset="utf-8"><title>Lab 1</title></head>' \
    '<body><p>OSLabs syscall profile payload</p></body></html>' \
    > "${work_dir}/index.html"

python3 -m http.server "${TEST_PORT}" \
    --bind 127.0.0.1 \
    --directory "${work_dir}" \
    > "${OUTPUT_DIR}/server.log" 2>&1 &
server_pid=$!

server_ready=0
for _ in {1..50}; do
    if curl --fail --silent --show-error \
        --output /dev/null \
        "${TEST_URL}" 2>/dev/null; then
        server_ready=1
        break
    fi
    sleep 0.1
done

if [[ "${server_ready}" -ne 1 ]]; then
    fail "local HTTP server did not start on ${TEST_URL}"
fi

{
    printf 'Profile date (UTC): '
    date -u '+%Y-%m-%dT%H:%M:%SZ'
    printf '\n[uname]\n'
    uname -a
    printf '\n[strace]\n'
    strace --version | head -n 1
    printf '\n[curl]\n'
    curl --version
    printf '\n[python]\n'
    python3 --version
} > "${OUTPUT_DIR}/environment.txt"

LC_ALL=C strace \
    -f \
    -qq \
    -tt \
    -T \
    -yy \
    -s 256 \
    -e 'trace=%process,%file,%memory,%network,%desc,%signal,%clock' \
    -o "${OUTPUT_DIR}/curl-trace.log" \
    curl \
        --fail \
        --http1.1 \
        --silent \
        --show-error \
        --output "${OUTPUT_DIR}/http-response.txt" \
        "${TEST_URL}"

LC_ALL=C strace \
    -f \
    -qq \
    -c \
    -o "${OUTPUT_DIR}/curl-summary.txt" \
    curl \
        --fail \
        --http1.1 \
        --silent \
        --show-error \
        --output /dev/null \
        "${TEST_URL}"

cmp --silent "${work_dir}/index.html" "${OUTPUT_DIR}/http-response.txt" ||
    fail "curl response differs from the served file"

awk '
    /execve\(/ && !seen["execve"]++ { print; next }
    /openat\(.*libcurl/ && !seen["open-libcurl"]++ { print; next }
    /mmap\(.*libcurl/ && !seen["mmap-libcurl"]++ { print; next }
    /mprotect\(/ && !seen["mprotect"]++ { print; next }
    /brk\(/ && !seen["brk"]++ { print; next }
    /socket\(AF_INET/ && !seen["socket-inet"]++ { print; next }
    /connect\(.*18080.*127\.0\.0\.1/ && !seen["connect"]++ { print; next }
    /ppoll\(.*TCP/ && !seen["ppoll"]++ { print; next }
    /sendto\(.*GET \/index\.html/ && !seen["sendto"]++ { print; next }
    /recvfrom\(.*HTTP\/1\.0 200 OK/ && !seen["recvfrom"]++ { print; next }
    /openat\(.*http-response\.txt/ && !seen["open-response"]++ { print; next }
    /write\(.*http-response\.txt/ && !seen["write-response"]++ { print; next }
    /close\(.*http-response\.txt/ && !seen["close-response"]++ { print; next }
    /exit_group\(/ && !seen["exit-group"]++ { print; next }
' "${OUTPUT_DIR}/curl-trace.log" > "${OUTPUT_DIR}/curl-key-syscalls.log"

if [[ ! -s "${OUTPUT_DIR}/curl-key-syscalls.log" ]]; then
    fail "no key system calls were selected from the trace"
fi

{
    printf 'Scenario: curl downloads index.html from a local Python HTTP server.\n'
    printf 'URL: %s\n' "${TEST_URL}"
    printf 'Response verification: PASS (byte-for-byte comparison).\n'
    printf 'Full trace: curl-trace.log\n'
    printf 'Statistical summary: curl-summary.txt\n'
    printf 'Selected calls: curl-key-syscalls.log\n'
} > "${OUTPUT_DIR}/verification.txt"

printf 'curl system-call profile completed: %s\n' "${OUTPUT_DIR}"
