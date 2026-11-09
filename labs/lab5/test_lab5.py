"""在真实 QEMU 中验证 Lab 5 课程测试、个人综合测试和 Shell 恢复。"""

from pathlib import Path
import re
import runpy
from tempfile import TemporaryDirectory


Qemu = runpy.run_path(str(Path(__file__).resolve().parents[1] /
                           "lab3/test_lab3.py"))["Qemu"]
KERNEL = Path(__file__).resolve().parents[2] / "2024302111239-kernel"


def command(qemu: Qemu, text: str, marker: bytes, seconds: int = 30) -> bytes:
    """从新提示符开始收集一条命令的输出，出现失败标记时保留现场。"""
    output = qemu.command(text, marker, seconds=seconds).replace(b"\r", b"")
    assert b"FAIL" not in output, output[-2000:]
    return output


def main() -> None:
    """先核对三项课程判据，再检查预算、异常退出及 Shell 后续交互。"""
    header = (KERNEL / "kernel/course_sid.h").read_text(encoding="utf-8")
    match = re.search(r"#define LAB5_COW_BUDGET\s+(\d+)", header)
    assert match
    budget = int(match.group(1))
    kill_mode = re.search(r"#define LAB5_KILL_SEMANTICS\s+(\d+)", header)
    assert kill_mode
    killed_copies = 1 if int(kill_mode.group(1)) == 1 else 0
    with TemporaryDirectory(prefix="ospractice-lab5-") as directory:
        log = Path(directory) / "interrupts.log"
        qemu = Qemu(log)
        try:
            qemu.expect(b"sh> ", seconds=20)
            assert b"KREF SELFTEST PASS" in qemu.output

            echo = command(qemu, "echo hi", b"T5-3 PASS: argc=2 argv[0]=echo aligned")
            assert b"\nhi\nT5-3 PASS" in echo, echo[-1000:]
            many = command(qemu, "echo  alpha beta",
                           b"T5-3 PASS: argc=3 argv[0]=echo aligned")
            assert b"\nalpha beta\nT5-3 PASS" in many, many[-1000:]
            print("Lab 5 argv and Shell splitting: PASS")

            zero = command(qemu, "zerocopy",
                           b"T5-1 PASS: fork-immediately-exec ~zero copy")
            delta = re.search(rb"T5-1 copies: \d+ -> \d+ \(delta (\d+)\)", zero)
            assert delta and int(delta.group(1)) <= 2, zero[-1000:]
            pair = command(qemu, "cowpair",
                           b"T5-2 PASS: pair-write exact 2 copies, data isolated")
            assert b"T5-2 copies delta = 2 (expect 2)" in pair and b"WARN" not in pair
            print(f"Lab 5 official COW tests: PASS (immediate exec copies={int(delta.group(1))})")

            full = command(qemu, "cowtest", b"COWTEST PASS", seconds=60)
            for marker in (b"COWTEST alternating PASS", b"COWTEST multiple PASS shared=0",
                           b"COWTEST readonly PASS", b"COWTEST exec PASS",
                           f"COWTEST killed-cow copies={killed_copies} PASS".encode()):
                assert marker in full, (marker, full[-2000:])
            match = re.search(rb"COWTEST budget pid=(\d+) copies=(\d+) PASS", full)
            assert match and int(match.group(2)) >= budget, full[-2000:]
            warning = f"[cow] pid={int(match.group(1))} reached budget={budget}, continue copying".encode()
            assert full.count(warning) == 1, full[-2000:]
            faults = re.findall(rb"lab3: user trap pid=\d+ cause=f va=0", full)
            assert len(faults) == 1, full[-2000:]
            command(qemu, "hi", b"hi: user program running, pid=")
            assert b"kernel trap" not in qemu.output and b"FAIL" not in qemu.output
            assert "store_page_fault" in log.read_text(encoding="utf-8", errors="replace")
            print(f"Lab 5 isolation, invalid pointers, budget and recovery: PASS ({int(match.group(2))} copies)")
        finally:
            qemu.close()


if __name__ == "__main__":
    main()
