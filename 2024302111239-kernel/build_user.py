"""Build page-separated Lab 3 images without editing gifted linker/build rules.

Runs on the host. ELF64 symbols carry the actual entry, writable boundary and
BSS end into a parallel table keyed by the unchanged course image address.
"""

import argparse
import json
from pathlib import Path
import shlex
import struct
import subprocess


def elf_layout(path: Path) -> dict[str, int]:
    raw = path.read_bytes()
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", raw)
    assert header[0][:6] == b"\x7fELF\x02\x01", "requires little-endian ELF64"
    sections = [struct.unpack_from("<IIQQQQIIQQ", raw, header[6] + i * header[11])
                for i in range(header[12])]
    symbols = {}
    for section in sections:
        if section[1] != 2:
            continue
        strings = sections[section[6]]
        names = raw[strings[4]:strings[4] + strings[5]]
        for offset in range(section[4], section[4] + section[5], section[9]):
            name, _, _, _, value, _ = struct.unpack_from("<IBBHQQ", raw, offset)
            end = names.index(0, name)
            symbols[names[name:end].decode("utf-8")] = value
    layout = {"entry": header[4], "data": symbols["_user_data"], "size": symbols["end"]}
    assert layout["entry"] < layout["data"] <= layout["size"]
    assert layout["data"] % 4096 == 0
    for section in sections:
        if section[2] & 2 and section[5]:
            assert section[3] + section[5] <= layout["size"]
            if section[2] & 1:
                assert section[3] >= layout["data"], "writable section shares code page"
    return layout


def build(args: argparse.Namespace) -> None:
    name = args.program
    directory = Path("user-flat") / name
    directory.mkdir(parents=True, exist_ok=True)
    script = Path("user/user.ld").read_text(encoding="utf-8")
    script = script.replace("*(.rodata .rodata.*)", "*(.rodata .rodata.* .srodata*)")
    old = ".data : { *(.data .data.*) }"
    assert old in script
    script = script.replace(old, ". = ALIGN(4096);\n  _user_data = .;\n  "
                            ".data : { *(.data .data.* .sdata*) }")
    linker = directory / "user.ld"
    linker.write_text(script, encoding="utf-8")
    objects = []
    sources = [f"user/{name}.c", "user/ulib.c", "user/printf.c",
               "user/usys.S", "user/common.c"]
    # 课程测试共用采样函数；仅给 Lab 4 测试链接，避免改变旧用户程序的映像布局。
    if name in ("bench", "lottery_test", "stride_test"):
        sources.append("user/lab4_common.c")
    for source in sources:
        obj = directory / (Path(source).stem + ".o")
        subprocess.run(shlex.split(args.cc) + shlex.split(args.flags) +
                       ["-Iuser", "-c", source, "-o", str(obj)], check=True)
        objects.append(str(obj))
    elf = Path(f"user-flat/{name}.elf")
    subprocess.run(shlex.split(args.ld) + ["-T", str(linker), "-o", str(elf)] +
                   objects, check=True)
    subprocess.run(shlex.split(args.objcopy) +
                   ["-O", "binary", str(elf), f"user-flat/{name}.bin"], check=True)
    Path(f"user-flat/{name}.json").write_text(json.dumps(elf_layout(elf)), encoding="utf-8")


def emit_layout(names: list[str]) -> None:
    lines = [".section .rodata", ".balign 8", ".global _uprog_layout", "_uprog_layout:"]
    for name in names:
        meta = json.loads(Path(f"user-flat/{name}.json").read_text(encoding="utf-8"))
        lines.append(f" .quad _uprog_{name}_start, {meta['entry']}, "
                     f"{meta['data']}, {meta['size']}")
    lines.append(" .quad 0, 0, 0, 0")
    Path("kernel/userlayout.S").write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("program", nargs="?")
    parser.add_argument("--cc")
    parser.add_argument("--ld")
    parser.add_argument("--objcopy")
    parser.add_argument("--flags")
    parser.add_argument("--layout", nargs="+")
    options = parser.parse_args()
    if options.layout:
        emit_layout(options.layout)
    else:
        build(options)
