"""在真实 QEMU 中检查文件系统、六阶段断电恢复与内核自测。"""

import argparse
from pathlib import Path
import runpy
import shutil
import struct
from tempfile import TemporaryDirectory


Qemu = runpy.run_path(str(Path(__file__).resolve().parents[1] /
                           "lab3/test_lab3.py"))["Qemu"]
KERNEL = Path(__file__).resolve().parents[2] / "2024302111239-kernel"


def bitmap(disk: Path) -> bytes:
    """按超级块读取位图，供关机前后的磁盘空间核对。"""
    with disk.open("rb") as stream:
        stream.seek(1024)
        magic, size, _, _, _, _, _, start = struct.unpack("<8I", stream.read(32))
        assert magic == 0x10203040 and size == 2000
        stream.seek(start * 1024)
        return stream.read((size + 7) // 8)


def command(qemu: Qemu, text: str, marker: bytes, seconds: int = 60) -> bytes:
    """按一次命令的新提示符截取输出，失败时保留内核现场。"""
    result = qemu.command(text, marker, seconds).replace(b"\r", b"")
    assert b"FAIL" not in result and b"panic:" not in result, result[-2000:]
    return result


def crash_matrix(qemu: Qemu) -> None:
    """每次重启后实际读取文件，核对提交点前后的内容与重放标记。"""
    for stage in range(6):
        output = command(qemu, f"crashtest {stage}",
                         f"[crash] injecting power-off at stage {stage}".encode())
        replay = b"lab6: recover_from_log blocks=" in output
        assert replay == (stage >= 3), (stage, output[-2000:])
        expected = b"OLD-CONTENT" if stage < 3 else f"STAGE-{stage}-COMMITTED".encode()
        content = command(qemu, "cat crashfile", expected)
        assert b"\n" + expected + b"\n" in content, (stage, content)
        print(f"Lab 6 crash stage {stage}: PASS")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true", help="检查 LAB6_SELFTEST 构建")
    parser.add_argument("--crash-only", action="store_true", help="只运行六阶段断电测试")
    options = parser.parse_args()
    with TemporaryDirectory(prefix="ospractice-lab6-") as directory:
        temp = Path(directory)
        disk = temp / "fs.img"
        shutil.copyfile(KERNEL / "fs.img", disk)
        before = bitmap(disk)
        qemu = Qemu(temp / "interrupts.log", disk, snapshot=False)
        try:
            qemu.expect(b"sh> ", seconds=90)
            if options.selftest:
                assert b"lab6: bio selftest PASS hit lfu dirty" in qemu.output
                assert b"lab6: log selftest PASS absorption commit" in qemu.output
                assert b"panic:" not in qemu.output
                print("lab6: bio selftest PASS hit lfu dirty")
                print("lab6: log selftest PASS absorption commit")
                print("Lab 6 cache and log selftests: PASS")
                return
            if not options.crash_only:
                output = command(qemu, "fstest", b"FSTEST PASS", 600)
                for marker in (b"FSTEST file link and indirect PASS",
                               b"FSTEST directories PASS",
                               b"FSTEST exec rollback PASS",
                               b"FSTEST repeated indirect block reuse PASS"):
                    assert marker in output, (marker, output[-2000:])
                qemu.close()
                qemu = None
                assert bitmap(disk) == before, "文件删除后磁盘位图与原始状态不一致"
                print("Lab 6 files, links and on-disk block recovery: PASS")
                qemu = Qemu(temp / "interrupts.log", disk, snapshot=False)
                qemu.expect(b"sh> ", seconds=90)
                command(qemu, "fsstress", b"T1 PASS: concurrent rw + link/unlink consistent", 90)
                print("Lab 6 concurrent file access: PASS")
            crash_matrix(qemu)
        finally:
            if qemu is not None:
                qemu.close()


if __name__ == "__main__":
    main()
