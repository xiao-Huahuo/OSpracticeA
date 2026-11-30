"""通过真实 QEMU 冷启动核对 Lab 1 串口输出契约。"""

from pathlib import Path
import subprocess


KERNEL = Path(__file__).resolve().parents[2] / "2024302111239-kernel"
QEMU = [
    "qemu-system-riscv64", "-machine", "virt", "-bios", "none",
    "-kernel", "kernel/kernel", "-nographic",
    "-global", "virtio-mmio.force-legacy=false", "-snapshot",
    "-drive", "file=fs.img,if=none,format=raw,id=x0",
    "-device", "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0",
]


def main() -> None:
    try:
        subprocess.run(QEMU, cwd=KERNEL, capture_output=True, timeout=3, check=True)
        raise AssertionError("kernel exited before the observation window ended")
    except subprocess.TimeoutExpired as exc:
        output = (exc.stdout or b"") + (exc.stderr or b"")

    lines = output.decode("ascii").splitlines()
    expected_banner = (KERNEL / "expect_banner.txt").read_text(encoding="utf-8").strip()
    assert lines[0] == expected_banner, lines[0]
    assert lines[1] == (
        "SELFTEST zero=0 min=-2147483648 max=2147483647 "
        "hex=0xffffffff empty=[]"
    ), lines[1]
    assert lines[2] == "SELFTEST long=[" + "0123456789abcdef" * 32 + "]", len(lines[2])
    assert len(lines) >= 3, lines
    print("Lab 1 serial output: PASS")


if __name__ == "__main__":
    main()
