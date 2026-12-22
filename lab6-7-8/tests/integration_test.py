#!/usr/bin/env python3

import os
import re
import selectors
import signal
import subprocess
import sys
import time


class TestFailure(RuntimeError):
    pass


class Controller:
    def __init__(self, executable):
        self.process = subprocess.Popen(
            [executable],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            bufsize=0,
            start_new_session=True,
        )
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.process.stdout, selectors.EVENT_READ, "stdout")
        self.selector.register(self.process.stderr, selectors.EVENT_READ, "stderr")
        self.buffers = {
            "stdout": bytearray(),
            "stderr": bytearray(),
        }
        self.stdout_lines = []
        self.stderr_lines = []

    def send(self, command):
        if self.process.poll() is not None:
            raise TestFailure(
                f"controller exited early with code {self.process.returncode}"
            )
        data = (command + "\n").encode()
        written = self.process.stdin.write(data)
        if written != len(data):
            raise TestFailure("short write to controller stdin")

    def read_events(self, timeout):
        events = self.selector.select(timeout)
        for key, _ in events:
            data = os.read(key.fileobj.fileno(), 4096)
            if not data:
                try:
                    self.selector.unregister(key.fileobj)
                except KeyError:
                    pass
                continue

            buffer = self.buffers[key.data]
            buffer.extend(data)
            while True:
                newline = buffer.find(b"\n")
                if newline == -1:
                    break
                line = bytes(buffer[:newline]).rstrip(b"\r").decode(
                    errors="replace"
                )
                del buffer[: newline + 1]
                if key.data == "stdout":
                    self.stdout_lines.append(line)
                else:
                    self.stderr_lines.append(line)

    def take_match(self, expression):
        for index, line in enumerate(self.stdout_lines):
            match = expression.fullmatch(line)
            if match is not None:
                del self.stdout_lines[index]
                return match
        return None

    def expect(self, pattern, timeout=5.0):
        expression = re.compile(pattern)
        deadline = time.monotonic() + timeout

        while time.monotonic() < deadline:
            match = self.take_match(expression)
            if match is not None:
                return match

            remaining = deadline - time.monotonic()
            self.read_events(remaining)

        raise TestFailure(
            f"did not receive output matching {pattern!r}; "
            f"stdout={self.stdout_lines}; stderr={self.stderr_lines}"
        )

    def expect_all(self, patterns, timeout=5.0):
        remaining_patterns = [re.compile(pattern) for pattern in patterns]
        deadline = time.monotonic() + timeout

        while remaining_patterns and time.monotonic() < deadline:
            for expression in list(remaining_patterns):
                if self.take_match(expression) is not None:
                    remaining_patterns.remove(expression)

            if remaining_patterns:
                self.read_events(deadline - time.monotonic())

        if remaining_patterns:
            missing = [expression.pattern for expression in remaining_patterns]
            raise TestFailure(
                f"missing expected output: {missing}; "
                f"stdout={self.stdout_lines}; stderr={self.stderr_lines}"
            )

    def close(self):
        if self.process.poll() is None:
            try:
                self.send("quit")
                self.process.wait(timeout=5.0)
            except (BrokenPipeError, subprocess.TimeoutExpired, TestFailure):
                try:
                    os.killpg(self.process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                self.process.wait(timeout=5.0)

        self.selector.close()
        if self.process.stdin is not None:
            self.process.stdin.close()
        if self.process.stdout is not None:
            self.process.stdout.close()
        if self.process.stderr is not None:
            self.process.stderr.close()


def create_node(controller, node_id, parent_id):
    controller.send(f"create {node_id} {parent_id}")
    match = controller.expect(r"Ok: ([0-9]+)")
    return int(match.group(1))


def process_exists(pid):
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def wait_process_gone(pid, timeout=3.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not process_exists(pid):
            return
        time.sleep(0.02)
    raise TestFailure(f"process {pid} did not terminate")


def run_test(controller_path):
    controller = Controller(controller_path)
    known_pids = set()

    try:
        controller.send("unknown")
        controller.expect(r"Error: Unknown command")

        controller.send("create")
        controller.expect(r"Error: Invalid command")
        controller.send("remove not-an-id")
        controller.expect(r"Error: Invalid command")
        controller.send("exec 1 unknown")
        controller.expect(r"Error: Invalid command")
        controller.send("heartbit 0")
        controller.expect(r"Error: Invalid command")

        controller.send("create -1 -1")
        controller.expect(r"Error: Invalid command")

        pid10 = create_node(controller, 10, -1)
        known_pids.add(pid10)
        pid20 = create_node(controller, 20, 10)
        known_pids.add(pid20)
        pid30 = create_node(controller, 30, 20)
        known_pids.add(pid30)

        controller.send("create 20 10")
        controller.expect(r"Error: Already exists")
        controller.send("create 40 999")
        controller.expect(r"Error: Parent not found")
        controller.send("exec 999 time")
        controller.expect(r"Error:999: Not found")
        controller.send("remove 999")
        controller.expect(r"Error: Not found")

        controller.send("exec 30 time")
        controller.expect(r"Ok:30: 0")

        controller.send("exec 30 start")
        controller.expect(r"Ok:30")
        controller.send("exec 30 start")
        controller.expect(r"Ok:30")
        time.sleep(0.12)
        controller.send("exec 30 time")
        running_value = int(controller.expect(r"Ok:30: ([0-9]+)").group(1))
        if running_value < 50:
            raise TestFailure(f"timer advanced only {running_value} ms")

        controller.send("exec 30 stop")
        controller.expect(r"Ok:30")
        controller.send("exec 30 time")
        stopped_value = int(controller.expect(r"Ok:30: ([0-9]+)").group(1))
        time.sleep(0.08)
        controller.send("exec 30 time")
        stopped_value_again = int(
            controller.expect(r"Ok:30: ([0-9]+)").group(1)
        )
        if stopped_value_again != stopped_value:
            raise TestFailure(
                f"stopped timer changed: {stopped_value} -> {stopped_value_again}"
            )

        controller.send("heartbit 50")
        controller.expect(r"Ok")
        time.sleep(0.15)

        os.kill(pid20, signal.SIGKILL)
        controller.expect_all(
            [
                r"Heartbit: node 20 is unavailable now",
                r"Heartbit: node 30 is unavailable now",
            ],
            timeout=3.0,
        )

        controller.send("exec 10 time")
        controller.expect(r"Ok:10: [0-9]+")
        wait_process_gone(pid30)

        controller.send("create 50 20")
        controller.expect(r"Error: Parent is unavailable")
        controller.send("exec 20 time")
        controller.expect(r"Error:20: Node is unavailable")
        controller.send("remove 20")
        controller.expect(r"Error: Node is unavailable")

        pid40 = create_node(controller, 40, 10)
        known_pids.add(pid40)
        controller.send("remove 40")
        controller.expect(r"Ok")
        wait_process_gone(pid40)

        controller.send("remove 10")
        controller.expect(r"Ok")
        wait_process_gone(pid10)

        pid1 = create_node(controller, 1, -1)
        known_pids.add(pid1)
        pid2 = create_node(controller, 2, 1)
        known_pids.add(pid2)
        pid3 = create_node(controller, 3, 2)
        known_pids.add(pid3)

        controller.send("remove 2")
        controller.expect(r"Ok")
        wait_process_gone(pid2)
        wait_process_gone(pid3)

        controller.send("exec 3 time")
        controller.expect(r"Error:3: Not found")
        controller.send("exec 1 time")
        controller.expect(r"Ok:1: 0")

        controller.send("remove 1")
        controller.expect(r"Ok")
        wait_process_gone(pid1)

        controller.send("quit")
        return_code = controller.process.wait(timeout=5.0)
        if return_code != 0:
            raise TestFailure(
                f"controller exited with code {return_code}; "
                f"stderr={controller.stderr_lines}"
            )

        for pid in known_pids:
            wait_process_gone(pid)
    finally:
        controller.close()


def run_signal_shutdown_test(controller_path):
    controller = Controller(controller_path)
    child_pids = []

    try:
        child_pids.append(create_node(controller, 70, -1))
        child_pids.append(create_node(controller, 71, 70))

        os.kill(controller.process.pid, signal.SIGTERM)
        return_code = controller.process.wait(timeout=5.0)
        if return_code != 0:
            raise TestFailure(
                f"SIGTERM shutdown returned {return_code}; "
                f"stderr={controller.stderr_lines}"
            )

        for pid in child_pids:
            wait_process_gone(pid)
    finally:
        controller.close()


def run_eof_shutdown_test(controller_path):
    process = subprocess.Popen(
        [controller_path],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        start_new_session=True,
    )

    try:
        _, stderr = process.communicate(timeout=5.0)
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.wait(timeout=5.0)
        raise TestFailure("controller did not stop after stdin EOF")

    if process.returncode != 0:
        raise TestFailure(
            f"EOF shutdown returned {process.returncode}: "
            f"{stderr.decode(errors='replace')}"
        )


def main():
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <controller>", file=sys.stderr)
        return 2

    try:
        controller_path = os.path.realpath(sys.argv[1])
        run_test(controller_path)
        run_signal_shutdown_test(controller_path)
        run_eof_shutdown_test(controller_path)
    except (TestFailure, OSError, subprocess.SubprocessError) as error:
        print(f"integration test failed: {error}", file=sys.stderr)
        return 1

    print("lab6-8 integration test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
