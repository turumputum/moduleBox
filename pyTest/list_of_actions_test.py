"""Device tests for listOfActions via USB CDC, with a debug UART monitor.

Prepare the SD card, flash the current firmware, then run the suite and restore:
  python pyTest/list_of_actions_test.py prepare --disk G:/ --com COM152 --debug-com COM156
  python pyTest/list_of_actions_test.py run --disk G:/ --com COM152 --debug-com COM156
  python pyTest/list_of_actions_test.py restore --disk G:/ --com COM152 --debug-com COM156

Preparation backs up every changed SD file. Only virtual modules are configured.
"""

import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import re
import threading
import time

import serial

from slot_module_test import DebugUART, _replace_section


FILES = {
    "loatest_main.txt": "collector_9/action/add:A\ndelay_ms:700\ncollector_9/action/add:B\ndelay_ms:300\n",
    "loatest_queue.txt": "collector_9/action/add:Q\n",
    "loatest_empty.txt": "",
    "loatest_comments.txt": "\n# comment\n; comment\n",
    "loatest_long.txt": "collector_9/action/add:L\ndelay_ms:10000\ncollector_9/action/add:X\n",
}


def write_sync(path, data):
    with path.open("wb") as output:
        output.write(data)
        output.flush()
        os.fsync(output.fileno())


def dismount(disk):
    if os.name != "nt":
        return
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                  ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.DeviceIoControl.argtypes = [wintypes.HANDLE, wintypes.DWORD, ctypes.c_void_p,
                                       wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
                                       ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    kernel.DeviceIoControl.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateFileW("\\\\.\\" + disk.drive, 0xC0000000, 3, None, 3, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        returned = wintypes.DWORD()
        if not kernel.DeviceIoControl(handle, 0x00090020, None, 0, None, 0,
                                      ctypes.byref(returned), None):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        kernel.CloseHandle(handle)


def restart(port):
    with serial.Serial(port, 115200, timeout=0.2) as device:
        device.write(b"system/restart\n")
        device.flush()
        time.sleep(0.3)


def prepare(args):
    journal_path = args.logs / "sd_backup.json"
    if journal_path.exists():
        raise RuntimeError("An SD backup journal already exists; restore it before preparing again")
    original = (args.disk / "config.ini").read_bytes()
    original_path = args.logs / "config.original.ini"
    if original_path.exists() and original_path.read_bytes() != original:
        raise RuntimeError("Existing original config backup differs from the current SD config")
    write_sync(original_path, original)
    journal = {}
    for name in ["config.ini", *FILES]:
        path = args.disk / name
        journal[name] = path.read_bytes().hex() if path.exists() else None
    write_sync(journal_path, json.dumps(journal, indent=2).encode())
    text = original.decode("utf-8-sig")
    name = re.search(r"(?im)^deviceName\s*=\s*([^;\r\n]+)", text).group(1).strip()
    text = _replace_section(text, "SYSTEM", f"[SYSTEM]\ndeviceName = {name}\nlogLevel = debug\nstatusPeriod = 0\n")
    options = ["", "loopMode", "executeToEnd", "loopMode,executeToEnd", "loopMode,disableOnStart"]
    for slot in range(10):
        mode = "listOfActions" if slot < 5 else "collector" if slot == 9 else "empty"
        option = options[slot] if slot < 5 else "stringMaxLenght:1,waitingTime:1" if slot == 9 else ""
        text = _replace_section(text, f"SLOT_{slot}",
                                f"[SLOT_{slot}]\nmode = {mode}\noptions = {option}\ncrosslink = \n")
    for filename, content in FILES.items():
        write_sync(args.disk / filename, content.encode())
    write_sync(args.disk / "config.ini", text.encode())
    write_sync(args.logs / "config.test.ini", text.encode())
    write_sync(args.logs / "device.json", json.dumps({"deviceName": name}).encode())
    time.sleep(2)
    dismount(args.disk)
    print("Prepared SD test config; originals saved in", args.logs, flush=True)


def restore(args):
    journal_path = args.logs / "sd_backup.json"
    journal = json.loads(journal_path.read_text())
    for name, data in journal.items():
        path = args.disk / name
        if data is None:
            path.unlink(missing_ok=True)
        else:
            write_sync(path, bytes.fromhex(data))
    assert (args.disk / "config.ini").read_bytes() == (args.logs / "config.original.ini").read_bytes()
    time.sleep(2)
    dismount(args.disk)
    restart(args.com)
    journal_path.rename(args.logs / "sd_backup.restored.json")
    print("Original SD files restored byte for byte; controller restarted", flush=True)


class Console:
    def __init__(self, port, log):
        self.device = serial.Serial(port, 115200, timeout=0.05)
        self.lines = []
        self.log = log.open("w", encoding="utf-8")
        self.done = threading.Event()
        self.thread = threading.Thread(target=self.reader, daemon=True)
        self.thread.start()

    def reader(self):
        buffer = b""
        while not self.done.is_set():
            try:
                chunk = self.device.read(self.device.in_waiting or 1)
            except serial.SerialException:
                return
            buffer += chunk
            while b"\n" in buffer:
                raw, buffer = buffer.split(b"\n", 1)
                line = raw.decode(errors="replace").strip()
                self.lines.append((time.monotonic(), line))
                self.log.write(f"{time.monotonic():.3f} {line}\n")
                self.log.flush()

    def send(self, text):
        self.log.write("SEND " + text + "\n")
        self.log.flush()
        self.device.write((text + "\n").encode())
        self.device.flush()

    def close(self):
        self.done.set()
        self.thread.join(timeout=1)
        self.device.close()
        self.log.close()


def run(args):
    name = json.loads((args.logs / "device.json").read_text())["deviceName"]
    uart = DebugUART(args.debug_com)
    assert uart.connect(), "Debug UART unavailable"
    console = Console(args.com, args.logs / "usb.log")
    results = []
    uart_lines = []
    observer = f"{name}/collector_9/event/val:"

    def command(slot, action):
        console.send(f"{name}/listOfActions_{slot}/action/{action}")

    def mark():
        return len(console.lines)

    def observed(start):
        return [(stamp, line.split(observer, 1)[1]) for stamp, line in console.lines[start:] if observer in line]

    def expect(start, values, timeout=2):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            actual = observed(start)
            if len(actual) >= len(values):
                assert [value for _, value in actual[:len(values)]] == values, (values, actual)
                return actual
            time.sleep(0.01)
        raise AssertionError(f"Expected {values}, got {observed(start)}")

    def quiet(start, seconds):
        time.sleep(seconds)
        assert not observed(start), observed(start)

    def passed(label):
        results.append({"test": label, "passed": True})
        print("PASS", label, flush=True)

    try:
        time.sleep(1)
        console.send("Who are you?")
        time.sleep(0.3)
        assert any("moduleBox:" + name in line for _, line in console.lines), "Controller identity missing"
        console.send("Get topic list.")
        time.sleep(0.5)
        for slot in range(5):
            assert any(f"listOfActions_{slot}" in line for _, line in console.lines), f"Slot {slot} missing"

        start = mark()
        command(0, "execute:loatest_main.txt")
        expect(start, ["A", "B"])
        quiet(mark(), 1.1)
        passed("Default mode executes once")

        for slot in (0, 1):
            start = mark()
            command(slot, "execute:loatest_main.txt")
            expect(start, ["A"])
            command(slot, "execute:loatest_queue.txt")
            time.sleep(0.12)
            command(slot, "stop")
            quiet(mark(), 1.3)
            passed(f"Slot {slot}: immediate stop interrupts delay, clears queue, remains idle")
            start = mark()
            command(slot, "execute:loatest_main.txt")
            expect(start, ["A"], 0.6)
            command(slot, "stop")
            quiet(mark(), 0.9)
            passed(f"Slot {slot}: next execute restarts at first line")

        start = mark()
        command(1, "execute:loatest_main.txt")
        expect(start, ["A", "B", "A", "B", "A"], 3)
        command(1, "stop")
        quiet(mark(), 1.2)
        passed("loopMode repeats complete passes until stop")

        for slot in (2, 3):
            start = mark()
            command(slot, "execute:loatest_main.txt")
            first = expect(start, ["A"])[0][0]
            command(slot, "execute:loatest_queue.txt")
            time.sleep(0.12)
            command(slot, "stop")
            command(slot, "execute:loatest_queue.txt")
            actual = expect(start, ["A", "B"])
            assert actual[1][0] - first >= 0.55, actual
            quiet(mark(), 1.3)
            passed(f"Slot {slot}: executeToEnd finishes once, preserves delay, cancels queued launches")
            start = mark()
            command(slot, "execute:loatest_main.txt")
            expect(start, ["A"], 0.6)
            command(slot, "stop")
            expect(start, ["A", "B"])
            quiet(mark(), 0.7)
            passed(f"Slot {slot}: fresh execute works after graceful stop")

        for slot in (1, 3):
            start = mark()
            command(slot, "execute:loatest_main.txt")
            expect(start, ["A"])
            command(slot, "execute:loatest_queue.txt")
            time.sleep(0.1)
            command(slot, "enable:0")
            quiet(mark(), 1.2)
            command(slot, "enable:1")
            quiet(mark(), 0.3)
            passed(f"Slot {slot}: disable aborts immediately and clears pending work")

        start = mark()
        command(4, "execute:loatest_queue.txt")
        quiet(start, 0.4)
        command(4, "enable:1")
        command(4, "execute:loatest_main.txt")
        expect(start, ["A"])
        command(4, "stop")
        quiet(mark(), 1)
        passed("disableOnStart rejects execute until enable")

        for filename in ("loatest_empty.txt", "loatest_comments.txt"):
            for slot in (1, 3):
                command(slot, "execute:" + filename)
                time.sleep(0.15)
                command(slot, "stop")
                time.sleep(0.1)
                start = mark()
                command(slot, "execute:loatest_main.txt")
                expect(start, ["A"], 0.6)
                command(slot, "stop")
                if slot == 3:
                    expect(start, ["A", "B"])
                    quiet(mark(), 0.45)
                else:
                    quiet(mark(), 0.1)
                passed(f"Slot {slot}: {filename} loop remains responsive")

        start = mark()
        command(1, "execute:loatest_long.txt")
        expect(start, ["L"])
        command(1, "stop")
        command(1, "execute:loatest_main.txt")
        expect(start, ["L", "A"], 0.6)
        command(1, "stop")
        time.sleep(0.1)
        passed("Stop interrupts a 10 second delay promptly")

        start = mark()
        command(0, "stop")
        command(0, "execute:loatest_queue.txt")
        expect(start, ["Q"], 0.6)
        passed("Stop during idle does not block a fresh execute")

        start = mark()
        command(0, "execute:loatest_missing.txt")
        deadline = time.monotonic() + 1
        while time.monotonic() < deadline:
            if any("event/errFileNotFound:loatest_missing.txt" in line for _, line in console.lines[start:]):
                break
            time.sleep(0.02)
        else:
            raise AssertionError("Missing file event was not reported")
        passed("Missing file reports error and remains idle")

        start = mark()
        command(0, "execute:loatest_main.txt")
        expect(start, ["A"])
        command(0, "execute:loatest_queue.txt")
        expect(start, ["A", "B", "Q"])
        quiet(mark(), 0.5)
        passed("Without stop, execute preserves FIFO playback")
    except Exception as exc:
        results.append({"test": "suite", "passed": False, "error": str(exc)})
        raise
    finally:
        for slot in range(5):
            try:
                command(slot, "enable:0")
            except Exception:
                pass
        while True:
            line = uart.readline(timeout=0.1)
            if not line:
                break
            uart_lines.append(line)
        console.close()
        uart.close()
        (args.logs / "uart.log").write_text("\n".join(uart_lines), encoding="utf-8")
        crashes = [line for line in uart_lines if re.search(r"Guru Meditation|panic'ed|watchdog got triggered|stack overflow|Stack canary", line, re.I)]
        results.append({"test": "No UART panic, watchdog or stack overflow", "passed": not crashes, "errors": crashes})
        (args.logs / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    assert all(row["passed"] for row in results), results
    print(f"All {len(results)} device checks passed", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["prepare", "run", "restore"])
    parser.add_argument("--disk", required=True, type=Path)
    parser.add_argument("--com", required=True)
    parser.add_argument("--debug-com", required=True)
    parser.add_argument("--logs", type=Path, default=Path("slot_test_logs/listOfActions"))
    args = parser.parse_args()
    args.logs.mkdir(parents=True, exist_ok=True)
    {"prepare": prepare, "run": run, "restore": restore}[args.action](args)


if __name__ == "__main__":
    main()
