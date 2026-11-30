"""用真实 QEMU 陷入、页表输出和内存压力验证 Lab 3。

普通构建后运行常规检查；--selftest 检查单独的 LAB3_SELFTEST 构建。
即使断言失败，也会关闭本次启动的 QEMU 并清理临时日志。
"""

import argparse
import json
import os
from pathlib import Path
import pty
import re
import select
import subprocess
from tempfile import TemporaryDirectory
from time import monotonic

KERNEL = Path(__file__).resolve().parents[2] / "2024302111239-kernel"
PAGE = 4096
MAXVA = 1 << 38


class Qemu:
    def __init__(self, log: Path, disk: Path = KERNEL / "fs.img", snapshot: bool = True):
        self.master, slave = pty.openpty()
        self.output = bytearray()
        disk_args = ["-snapshot"] if snapshot else []
        disk_args += ["-drive", f"file={disk},if=none,format=raw,id=x0",
                      "-device", "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0"]
        self.process = subprocess.Popen(
            ["qemu-system-riscv64", "-machine", "virt", "-bios", "none",
             "-kernel", "kernel/kernel", "-nographic", "-d", "int", "-D", str(log),
             "-global", "virtio-mmio.force-legacy=false"] + disk_args,
            cwd=KERNEL, stdin=slave, stdout=slave, stderr=slave, close_fds=True)
        os.close(slave)

    def expect(self, fragment: bytes, start: int = 0, seconds: float = 15) -> bytes:
        deadline = monotonic() + seconds
        while fragment not in self.output[start:] and monotonic() < deadline:
            ready, _, _ = select.select([self.master], [], [], 0.05)
            if ready:
                self.output.extend(os.read(self.master, 65536))
            assert self.process.poll() is None, bytes(self.output[-2000:])
        assert fragment in self.output[start:], (fragment, bytes(self.output[-2000:]))
        return bytes(self.output[start:])

    def send(self, data: bytes) -> None:
        os.write(self.master, data)

    def command(self, name: str, result: bytes, seconds: float = 15) -> bytes:
        start = len(self.output)
        self.send(name.encode() + b"\n")
        self.expect(result, start, seconds)
        return self.expect(b"sh> ", start, seconds)

    def replay(self) -> bytes:
        start = len(self.output)
        self.send(b"\x10")
        return self.expect(b"DUMP-PAGETABLE end", start)

    def close(self) -> None:
        self.process.terminate()
        try:
            self.process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        os.close(self.master)


def parse_dump(raw: bytes) -> dict[int, tuple[str, str]]:
    text = raw.decode("ascii").replace("\r", "")
    block = text.split("DUMP-PAGETABLE begin\n", 1)[1].split("DUMP-PAGETABLE end", 1)[0]
    leaves = {}
    previous = -1
    pattern = r"(L[12]|LEAF) va=0x([0-9a-f]+) pa=0x([0-9a-f]+) perm=([r-][w-][x-][u-])(?: ad=([a-][d-]))?"
    for line in block.splitlines():
        match = re.fullmatch(pattern, line)
        assert match, line
        kind, va, pa, perm, ad = match.groups()
        va, pa = int(va, 16), int(pa, 16)
        assert previous <= va < MAXVA and va % PAGE == 0
        assert 0x80000000 <= pa < 0x88000000 and pa % PAGE == 0
        previous = va
        if kind == "LEAF":
            assert ad is not None and va not in leaves
            leaves[va] = (perm, ad)
        else:
            assert perm == "----" and ad is None
            assert va % (1 << (12 + 9 * int(kind[1]))) == 0
    return leaves


def dump_test(qemu: Qemu) -> int:
    initial = parse_dump(bytes(qemu.output))
    meta = json.loads((KERNEL / "user-flat/sh.json").read_text(encoding="utf-8"))
    guard = (meta["size"] + PAGE - 1) // PAGE * PAGE
    header = (KERNEL / "kernel/course_sid.h").read_text(encoding="utf-8")
    guards = int(re.search(r"#define LAB3_GUARD_PAGES (\d+)", header).group(1))
    stack = guard + guards * PAGE
    expected = {va: "r-xu" if va < meta["data"] else "rw-u"
                for va in range(0, guard, PAGE)}
    expected.update({guard + i * PAGE: "rw--" for i in range(guards)})
    expected.update({stack: "rw-u", MAXVA - 2 * PAGE: "rw--", MAXVA - PAGE: "r-x-"})
    assert {va: perm for va, (perm, _) in initial.items()} == expected, initial
    assert all(ad == "--" for _, ad in initial.values()), initial
    replay = qemu.replay()
    current = parse_dump(replay)
    assert {va: perm for va, (perm, _) in current.items()} == expected
    assert current[0][1][0] == "a" and current[stack][1] == "ad", current
    match = re.search(rb"MEMORY free=(\d+) managed=(\d+) pid=1", replay)
    assert match, replay
    print("Lab 3 dump/layout/hardware A-D: PASS")
    return int(match.group(1))


def user_tests(qemu: Qemu, free_before: int) -> None:
    output = qemu.command("badaccess", b"TEST-3b PASS")
    assert b"TEST-3a PASS" in output and b"FAIL" not in output
    print("Lab 3 official badaccess: PASS")
    start = len(qemu.output)
    qemu.send(b"vmcheck\n")
    qemu.expect(b"VMCHECK read ready", start)
    qemu.send(b"copyin-ok\n")
    qemu.expect(b"VMCHECK PASS", start)
    output = qemu.expect(b"sh> ", start)
    assert b"FAIL" not in output and b"CROSS-PAGE-WRITE" in output
    print("Lab 3 guards/cross-page copies/fork/sbrk: PASS")
    rounds = []
    for _ in range(2):
        output = qemu.command("memcap", b"TEST-4 PASS", seconds=150)
        match = re.search(rb"after (\d+) chunks", output)
        assert match and 0 < int(match.group(1)) <= 4096, output
        rounds.append(int(match.group(1)))
        memory = qemu.replay()
        current = int(re.search(rb"MEMORY free=(\d+)", memory).group(1))
        assert current == free_before, (free_before, current)
    assert rounds[0] == rounds[1], rounds
    print(f"Lab 3 official memcap/reclamation: PASS ({rounds[0]} chunks, twice)")


def concurrency_test(qemu: Qemu) -> None:
    qemu.command("bgspin", b"BGSPIN pid=")
    start = len(qemu.output)
    qemu.send(b"hi\n")
    qemu.expect(b"hi: user program running, pid=", start)
    qemu.expect(b"sh> ", start)
    qemu.expect(b"spin ", start)
    print("Lab 3 spin and sh concurrency: PASS")


def run(selftest: bool) -> None:
    with TemporaryDirectory(prefix="ospractice-lab3-") as directory:
        log = Path(directory) / "interrupts.log"
        qemu = Qemu(log)
        try:
            qemu.expect(b"sh> ", seconds=150 if selftest else 15)
            if selftest:
                assert b"MEMTEST PASS" in qemu.output and b"FAIL" not in qemu.output
                print(qemu.output.decode("ascii").split("DUMP-PAGETABLE begin", 1)[0])
                return
            banner = (KERNEL / "expect_banner.txt").read_bytes().strip()
            assert qemu.output.splitlines()[0] == banner
            free_before = dump_test(qemu)
            user_tests(qemu, free_before)
            concurrency_test(qemu)
            entries = re.findall(r"desc=([^\n]+)", log.read_text(encoding="utf-8"))
            assert set(entries) == {"user_ecall", "s_timer", "s_external",
                                    "load_page_fault", "store_page_fault"}, set(entries)
            assert b"kernel trap" not in qemu.output and b"FAIL" not in qemu.output
            print("Lab 3 QEMU memory/trap regression: PASS")
        finally:
            qemu.close()


def run_uart() -> None:
    disk = KERNEL / "fs.img"
    assert disk.exists(), "请先构建文件系统镜像 fs.img"
    with TemporaryDirectory(prefix="ospractice-uart-") as directory:
        log = Path(directory) / "uart.log"
        result = subprocess.run(
            ["python3", "support/inject_uart.py", "--tree", str(KERNEL),
             "--script", str(Path(__file__).with_name("uart-storm.txt")),
             "--log", str(log)], cwd=KERNEL, capture_output=True,
            text=True, encoding="utf-8", timeout=70)
        print(result.stdout)
        assert result.returncode == 0, result.stderr
        text = log.read_text(encoding="utf-8")
        assert "OSLAB1 sid=" in text and "sh> " in text
        assert "TEST-1 PASS" in text and "BUFSTORM lines=4 bytes=19" in text
        assert text.count("hi: user program running, pid=") >= 2, text[-2000:]
        assert "spin 2" in text and "abc" in text
        assert "kernel trap" not in text and "FAIL" not in text
        print("Lab 3 unchanged course UART script/log: PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--uart", action="store_true")
    options = parser.parse_args()
    if options.uart:
        run_uart()
    else:
        run(options.selftest)
