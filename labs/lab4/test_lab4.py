"""在真实 QEMU 中核对 Lab 4 调度机制、ID 9 老化和 Lab 3 页表重放。"""

from pathlib import Path
import re
import runpy
from tempfile import TemporaryDirectory


Qemu = runpy.run_path(str(Path(__file__).resolve().parents[1] /
                           "lab3/test_lab3.py"))["Qemu"]


def command(qemu: Qemu, name: str, seconds: int = 90) -> bytes:
    """发送一个 Shell 命令，并以新提示符作为本次输出的结束边界。"""
    start = len(qemu.output)
    qemu.send(name.encode() + b"\n")
    qemu.expect(b"sh> ", start, seconds)
    result = bytes(qemu.output[start:]).replace(b"\r", b"")
    assert b"FAIL:" not in result, result[-1500:]
    return result


def main() -> None:
    """先跑课程 bench，再读两个策略窗口，最后重放已有 Lab 3 页表输出。"""
    with TemporaryDirectory(prefix="ospractice-lab4-") as directory:
        qemu = Qemu(Path(directory) / "interrupt.log")
        try:
            qemu.expect(b"sh> ", seconds=15)
            bench = command(qemu, "bench")
            assert b"RESULT avg_fork_wait = " in bench
            assert b"RESULT concurrent_children = 8" in bench
            assert b"PASS: bench" in bench
            print("Lab 4 official bench: PASS")

            priority = command(qemu, "priority9")
            early = re.search(rb"RESULT priority_early = (\d+):(\d+)", priority)
            aged = re.search(rb"RESULT priority_aging = (\d+):(\d+)", priority)
            assert early and aged and b"PASS: priority9" in priority, priority[-1500:]
            assert int(early[1]) > int(early[2])
            assert int(aged[2]) > int(early[2])
            print("Lab 4 priority 9 and aging: PASS")

            replay = qemu.replay()
            assert b"MEMORY free=" in replay and b"DUMP-PAGETABLE end" in replay
            print("Lab 3 page-table replay after Lab 4: PASS")
        finally:
            qemu.close()


if __name__ == "__main__":
    main()
