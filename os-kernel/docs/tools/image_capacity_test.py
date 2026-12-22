#!/usr/bin/env python3
"""Exercise mkfs capacity checks for the official and extended image sizes."""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
MKFS_SOURCE = ROOT / "src/user/mkfs/main.c"


def compile_mkfs(output: Path, extended: bool) -> None:
    command = [
        "cc", "-std=gnu99", "-Wformat=2", "-Werror=format",
        str(MKFS_SOURCE), "-I", str(ROOT / "src"), "-o", str(output),
    ]
    if extended:
        command.insert(1, "-DOS_LAB_EXTENDED_IMAGE=1")
    subprocess.run(command, check=True, cwd=ROOT)


def run_case(mkfs: Path, image: Path, files: list[Path], expected: int,
             marker: str, case_id: str) -> None:
    result = subprocess.run(
        [str(mkfs), str(image), *(str(path) for path in files)],
        cwd=ROOT,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    if result.returncode != expected or marker not in result.stdout:
        raise SystemExit(
            f"IMAGE_CAPACITY_CASE id={case_id} FAIL rc={result.returncode} "
            f"expected={expected} marker={marker!r}\n{result.stdout}"
        )
    print(f"IMAGE_CAPACITY_CASE id={case_id} PASS rc={result.returncode}")
    for line in result.stdout.splitlines():
        if line.startswith("image_capacity:"):
            print(line)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="oslab-image-capacity-") as temp:
        root = Path(temp)
        small = root / "small"
        small.write_bytes(b"capacity-ok" * 64)
        large_files = []
        for index in range(7):
            path = root / f"large{index}"
            path.write_bytes(bytes([index]) * (140 * 512))
            large_files.append(path)
        too_large = root / "too-large"
        too_large.write_bytes(b"x" * (141 * 512))

        official = root / "mkfs-official"
        compile_mkfs(official, extended=False)
        run_case(official, root / "official-fit.img", [small], 0,
                 "image_capacity: files=1", "official-fit")
        run_case(official, root / "official-overflow.img", large_files, 1,
                 "image_capacity: FAIL", "official-overflow")
        run_case(official, root / "per-file-limit.img", [too_large], 1,
                 "exceeds max_blocks=140", "per-file-limit")

        extended = root / "mkfs-extended"
        compile_mkfs(extended, extended=True)
        run_case(extended, root / "extended-fit.img", large_files, 0,
                 "total=4096", "extended-fit")

    print("IMAGE_CAPACITY_TEST: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
