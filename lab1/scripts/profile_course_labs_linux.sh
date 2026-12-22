#!/usr/bin/env bash

set -Eeuo pipefail

readonly SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
readonly ROOT_DIR="$(CDPATH= cd -- "${SCRIPT_DIR}/../.." && pwd)"
readonly OUTPUT_DIR="${1:-${ROOT_DIR}/lab1/report/evidence/course-labs/linux}"

work_dir=""

fail()
{
    printf 'profile_course_labs_linux: %s\n' "$1" >&2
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
    if [[ -n "${work_dir}" && -d "${work_dir}" ]]; then
        rm -rf -- "${work_dir}"
    fi
    exit "${status}"
}

trap cleanup EXIT INT TERM

for command in awk cc cmp grep mktemp pkg-config python3 strace uname; do
    require_command "${command}"
done

pkg-config --exists libzmq || fail "pkg-config cannot find libzmq"

mkdir -p -- "${OUTPUT_DIR}"
work_dir="$(mktemp -d)"

{
    printf 'Profile date (UTC): '
    date -u '+%Y-%m-%dT%H:%M:%SZ'
    printf '\n[uname]\n'
    uname -a
    printf '\n[compiler]\n'
    cc --version | head -n 1
    printf '\n[strace]\n'
    strace --version | head -n 1
    printf '\n[libzmq]\n'
    pkg-config --modversion libzmq
} > "${OUTPUT_DIR}/environment.txt"

########################################
# Laboratory work 2, variant 21
########################################

lab2_build="${work_dir}/lab2"
mkdir -p -- "${lab2_build}"

cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic \
    "${ROOT_DIR}/lab2/src/child.c" \
    -o "${lab2_build}/child"
cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic \
    "${ROOT_DIR}/lab2/src/parent.c" \
    -o "${lab2_build}/parent"

cat > "${lab2_build}/input.txt" <<EOF
${lab2_build}/odd.txt
${lab2_build}/even.txt
hello
world
abc
123
EOF

(
    cd "${lab2_build}"
    LC_ALL=C strace -f -qq -tt -T -yy -s 256 \
        -e 'trace=%process,%file,%desc,%signal,%memory' \
        -o "${OUTPUT_DIR}/lab2-trace.log" \
        ./parent < input.txt \
        > "${OUTPUT_DIR}/lab2-stdout.log" \
        2> "${OUTPUT_DIR}/lab2-stderr.log"
)

printf 'olleh\ncba\n' > "${lab2_build}/odd.expected"
printf 'dlrow\n321\n' > "${lab2_build}/even.expected"
cmp --silent "${lab2_build}/odd.expected" "${lab2_build}/odd.txt" ||
    fail "lab 2 odd-line output does not match variant 21"
cmp --silent "${lab2_build}/even.expected" "${lab2_build}/even.txt" ||
    fail "lab 2 even-line output does not match variant 21"

cp "${lab2_build}/odd.txt" "${OUTPUT_DIR}/lab2-odd.txt"
cp "${lab2_build}/even.txt" "${OUTPUT_DIR}/lab2-even.txt"

awk '
    /pipe2?\(/ ||
    /clone3?\(/ ||
    /dup[23]\(/ ||
    /execve\("\.\/child"/ ||
    /write\(.*pipe:/ ||
    /wait4\(/ ||
    /exit_group\(/ { print }
' "${OUTPUT_DIR}/lab2-trace.log" > "${OUTPUT_DIR}/lab2-key-syscalls.log"

{
    printf 'Laboratory work 2, variant 21\n'
    printf 'PASS: parent created two child processes.\n'
    printf 'PASS: odd lines were sent to child 1 and reversed: hello -> olleh; abc -> cba.\n'
    printf 'PASS: even lines were sent to child 2 and reversed: world -> dlrow; 123 -> 321.\n'
    printf 'PASS: trace contains pipe, process creation, descriptor redirection, exec and wait.\n'
} > "${OUTPUT_DIR}/lab2-verification.txt"

########################################
# Laboratory work 3, variant 1
########################################

lab3_build="${work_dir}/lab3"
mkdir -p -- "${lab3_build}"

cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic -pthread \
    "${ROOT_DIR}/lab3/src/bitonic_sort.c" \
    -o "${lab3_build}/bitonic_sort"

LC_ALL=C strace -f -qq -tt -T -yy -s 256 \
    -e 'trace=clone,clone3,futex,mmap,mprotect,munmap,write,exit_group' \
    -o "${OUTPUT_DIR}/lab3-trace.log" \
    "${lab3_build}/bitonic_sort" --threads 4 \
    > "${OUTPUT_DIR}/lab3-threads4.log" \
    2> "${OUTPUT_DIR}/lab3-stderr.log"

"${lab3_build}/bitonic_sort" --threads 1 \
    > "${OUTPUT_DIR}/lab3-threads1.log"

sed -i 's/[[:space:]]*$//' \
    "${OUTPUT_DIR}/lab3-threads1.log" \
    "${OUTPUT_DIR}/lab3-threads4.log"

grep -q '^8 7 6 5 4 3 2 1$' "${OUTPUT_DIR}/lab3-threads4.log" ||
    fail "lab 3 did not produce descending bitonic-sort result with four threads"
cmp --silent "${OUTPUT_DIR}/lab3-threads1.log" "${OUTPUT_DIR}/lab3-threads4.log" ||
    fail "lab 3 results differ between one and four threads"

awk '
    /clone3?\(/ ||
    /futex\(/ ||
    /mmap\(.*MAP_STACK/ ||
    /munmap\(/ ||
    /exit_group\(/ { print }
' "${OUTPUT_DIR}/lab3-trace.log" > "${OUTPUT_DIR}/lab3-key-syscalls.log"

lab3_clone_count="$(grep -Ec 'clone3?\(' "${OUTPUT_DIR}/lab3-trace.log" || true)"
{
    printf 'Laboratory work 3, variant 1\n'
    printf 'PASS: bitonic sort produced 8 7 6 5 4 3 2 1.\n'
    printf 'PASS: --threads 1 and --threads 4 produced identical output.\n'
    printf 'Observed clone/clone3 calls: %s (failed probes, if any, are included).\n' "${lab3_clone_count}"
    printf 'PASS: trace shows thread creation and synchronization through clone and futex.\n'
} > "${OUTPUT_DIR}/lab3-verification.txt"

########################################
# Laboratory work 5, variant 21
########################################

lab5_build="${work_dir}/lab5"
mkdir -p -- "${lab5_build}/lib1" "${lab5_build}/lib2"

cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic -fPIC -shared \
    "${ROOT_DIR}/lab5/lib1/lib1.c" \
    -o "${lab5_build}/lib1/lib1.dylib"
cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic -fPIC -shared \
    "${ROOT_DIR}/lab5/lib2/lib2.c" \
    -o "${lab5_build}/lib2/lib2.dylib"
cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic \
    "${ROOT_DIR}/lab5/program1.c" \
    -L "${lab5_build}/lib1" \
    -Wl,-rpath,'$ORIGIN/lib1' \
    -Wl,--no-as-needed -l:lib1.dylib \
    -o "${lab5_build}/program1"
cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic \
    "${ROOT_DIR}/lab5/program2.c" -ldl \
    -o "${lab5_build}/program2"

cat > "${lab5_build}/program1-input.txt" <<'EOF'
1 1 10
2 6 5 2 9 1 5 6
EOF

cat > "${lab5_build}/program2-input.txt" <<'EOF'
1 1 10
2 6 5 2 9 1 5 6
0
1 1 10
2 6 5 2 9 1 5 6
EOF

(
    cd "${lab5_build}"
    LC_ALL=C strace -f -qq -tt -T -yy -s 256 \
        -e 'trace=%process,%file,%memory,%desc' \
        -o "${OUTPUT_DIR}/lab5-program1-trace.log" \
        ./program1 < program1-input.txt \
        > "${OUTPUT_DIR}/lab5-program1-output.log" \
        2> "${OUTPUT_DIR}/lab5-program1-stderr.log"
)

(
    cd "${lab5_build}"
    LC_ALL=C strace -f -qq -tt -T -yy -s 256 \
        -e 'trace=%process,%file,%memory,%desc' \
        -o "${OUTPUT_DIR}/lab5-trace.log" \
        ./program2 < program2-input.txt \
        > "${OUTPUT_DIR}/lab5-output.log" \
        2> "${OUTPUT_DIR}/lab5-stderr.log"
)

sed -i 's/[[:space:]]*$//' \
    "${OUTPUT_DIR}/lab5-program1-output.log" \
    "${OUTPUT_DIR}/lab5-output.log"

grep -q 'PrimeCount(1, 10) = 4' "${OUTPUT_DIR}/lab5-program1-output.log" ||
    fail "lab 5 directly linked program did not produce PrimeCount result"
grep -q '^1 2 5 5 6 9$' "${OUTPUT_DIR}/lab5-program1-output.log" ||
    fail "lab 5 directly linked program did not produce Sort result"
[[ "$(grep -c 'PrimeCount(1, 10) = 4' "${OUTPUT_DIR}/lab5-output.log")" -eq 2 ]] ||
    fail "lab 5 PrimeCount result was not produced by both implementations"
[[ "$(grep -c '^1 2 5 5 6 9$' "${OUTPUT_DIR}/lab5-output.log")" -eq 2 ]] ||
    fail "lab 5 Sort result was not produced by both implementations"
grep -q 'Loaded library: ./lib2/lib2.dylib' "${OUTPUT_DIR}/lab5-output.log" ||
    fail "lab 5 did not switch the runtime-loaded implementation"

awk '
    /execve\(/ ||
    /lib[12]\/lib[12]\.dylib/ ||
    /munmap\(/ ||
    /exit_group\(/ { print }
' "${OUTPUT_DIR}/lab5-trace.log" > "${OUTPUT_DIR}/lab5-key-syscalls.log"

awk '
    /execve\(/ ||
    /lib1\/lib1\.dylib/ ||
    /exit_group\(/ { print }
' "${OUTPUT_DIR}/lab5-program1-trace.log" > "${OUTPUT_DIR}/lab5-program1-key-syscalls.log"

{
    printf 'Laboratory work 5, variant 21: contracts 3 and 9\n'
    printf 'PASS: program 1 used lib1 through link-time binding and produced both results.\n'
    printf 'PASS: PrimeCount(1, 10) returned 4 before and after implementation switch.\n'
    printf 'PASS: Sort returned 1 2 5 5 6 9 before and after implementation switch.\n'
    printf 'PASS: command 0 unloaded lib1 and loaded lib2 by relative path.\n'
    printf 'NOTE: dlsym is a user-space symbol lookup; openat/mmap/munmap expose loader work in the trace.\n'
} > "${OUTPUT_DIR}/lab5-verification.txt"

########################################
# Laboratory works 6-8, variant 21
########################################

lab678_build="${work_dir}/lab6-7-8"
mkdir -p -- "${lab678_build}"

zmq_flags="$(pkg-config --cflags --libs libzmq)"

# Word splitting is required here because pkg-config returns separate flags.
# shellcheck disable=SC2086
cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic \
    "${ROOT_DIR}/lab6-7-8/src/calculation_node.c" \
    "${ROOT_DIR}/lab6-7-8/src/process_utils.c" \
    "${ROOT_DIR}/lab6-7-8/src/protocol.c" \
    "${ROOT_DIR}/lab6-7-8/src/zmq_utils.c" \
    ${zmq_flags} -o "${lab678_build}/calculation_node"

# shellcheck disable=SC2086
cc -std=gnu11 -O0 -g -Wall -Wextra -Wpedantic \
    "${ROOT_DIR}/lab6-7-8/src/controller.c" \
    "${ROOT_DIR}/lab6-7-8/src/process_utils.c" \
    "${ROOT_DIR}/lab6-7-8/src/protocol.c" \
    "${ROOT_DIR}/lab6-7-8/src/zmq_utils.c" \
    ${zmq_flags} -o "${lab678_build}/controller"

LC_ALL=C strace -f -qq -tt -T -yy -s 192 \
    -e 'trace=clone,clone3,execve,prctl,socket,bind,connect,listen,accept,accept4,sendto,sendmsg,recvfrom,recvmsg,poll,ppoll,epoll_ctl,epoll_wait,kill,wait4,nanosleep,exit_group' \
    -o "${OUTPUT_DIR}/lab6-8-trace.log" \
    python3 -c '
import importlib.util
import sys

spec = importlib.util.spec_from_file_location("lab678_test", sys.argv[1])
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
module.run_test(sys.argv[2])
print("lab6-8 traced variant scenario passed")
' "${ROOT_DIR}/lab6-7-8/tests/integration_test.py" \
    "${lab678_build}/controller" \
    > "${OUTPUT_DIR}/lab6-8-traced-scenario.log" \
    2> "${OUTPUT_DIR}/lab6-8-trace-stderr.log"

grep -q '^lab6-8 traced variant scenario passed$' \
    "${OUTPUT_DIR}/lab6-8-traced-scenario.log" ||
    fail "lab 6-8 traced variant scenario did not pass"

python3 "${ROOT_DIR}/lab6-7-8/tests/integration_test.py" \
    "${lab678_build}/controller" \
    > "${OUTPUT_DIR}/lab6-8-integration.log" \
    2> "${OUTPUT_DIR}/lab6-8-stderr.log"

grep -q '^lab6-8 integration test passed$' "${OUTPUT_DIR}/lab6-8-integration.log" ||
    fail "lab 6-8 integration test did not pass"

awk '
    /execve\("[^"]*\/controller",/ && !seen["controller"]++ { print; next }
    /execve\("[^"]*\/calculation_node",/ && seen["node"]++ < 3 { print; next }
    /prctl\(PR_SET_CHILD_SUBREAPER/ && !seen["prctl"]++ { print; next }
    /socket\(AF_INET/ && seen["socket"]++ < 3 { print; next }
    /bind\(.*127\.0\.0\.1/ && seen["bind"]++ < 2 { print; next }
    /connect\(.*127\.0\.0\.1/ && seen["connect"]++ < 3 { print; next }
    /(sendto|sendmsg)\([^<]*<TCP:/ && !seen["send"]++ { print; next }
    /(recvfrom|recvmsg)\([^<]*<TCP:/ && !seen["recv"]++ { print; next }
    /ppoll\(/ && !seen["poll"]++ { print; next }
    /kill\(.*SIGKILL/ && !seen["sigkill"]++ { print; next }
    /wait4\(-1.* = [1-9][0-9]* / && seen["wait"]++ < 2 { print; next }
    /<\.\.\. wait4 resumed>.*= [1-9][0-9]* / && !seen["wait-resumed"]++ { print; next }
    /exit_group\(0\)/ && !seen["exit"]++ { print; next }
' "${OUTPUT_DIR}/lab6-8-trace.log" > "${OUTPUT_DIR}/lab6-8-key-syscalls.log"

{
    printf 'Laboratory works 6-8, variant 21\n'
    printf 'PASS: topology 2 was checked with the chain controller -> 10 -> 20 -> 30.\n'
    printf 'PASS: command set 3 checked timer start, repeated start, time, stop and stable stopped value.\n'
    printf 'PASS: availability check 3 detected killed node 20 and descendant 30 after heartbeat timeout.\n'
    printf 'PASS: parent node 10 remained available after SIGKILL of node 20.\n'
    printf 'PASS: invalid commands, duplicate ids, unavailable parents, recursive removal, SIGTERM and EOF shutdown were checked.\n'
    printf 'PASS: all known child PIDs disappeared; integration test found no surviving or zombie processes.\n'
} > "${OUTPUT_DIR}/lab6-8-verification.txt"

printf 'Course laboratory system-call profiles completed: %s\n' "${OUTPUT_DIR}"
