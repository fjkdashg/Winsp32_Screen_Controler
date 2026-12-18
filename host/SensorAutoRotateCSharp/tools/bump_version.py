# bump_version.py — Windows 端版本号管理（规则与固件完全一致：主.次.构建 = M.m.b）
#
# 用法：
#   python tools/bump_version.py minor                   # 新增功能：次版本号 +1，构建序号归 0
#   python tools/bump_version.py major --major-confirm   # 重大变动，人工确认后：主版本号 +1，次/构建归 0
#   python tools/bump_version.py build                   # 构建成功：构建序号 +1（构建脚本自动调用）
#
# 三个版本文件：version_major.txt / version_minor.txt / version_build.txt
import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAJOR = ROOT / "version_major.txt"
MINOR = ROOT / "version_minor.txt"
BUILD = ROOT / "version_build.txt"


def read_int(p: Path) -> int:
    return int(p.read_text(encoding="ascii").strip())


def write_int(p: Path, v: int) -> None:
    p.write_text(f"{v}\n", encoding="ascii")


def main():
    ap = argparse.ArgumentParser(description="bump Windows app version (minor/major/build)")
    ap.add_argument("part", choices=["minor", "major", "build"])
    ap.add_argument("--major-confirm", action="store_true",
                    help="主版本号递增的人工确认开关（缺省则拒绝执行）")
    args = ap.parse_args()

    if args.part == "major" and not args.major_confirm:
        print("拒绝：主版本号递增需要人工确认。"
              "整体方案发生重大变动时，由用户明确确认后加 --major-confirm 重试。",
              file=sys.stderr)
        return 2

    M, m, b = read_int(MAJOR), read_int(MINOR), read_int(BUILD)
    if args.part == "minor":
        m, b = m + 1, 0
    elif args.part == "major":
        M, m, b = M + 1, 0, 0
    else:  # build
        b = b + 1

    write_int(MAJOR, M)
    write_int(MINOR, m)
    write_int(BUILD, b)
    print(f"version -> {M}.{m}.{b}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
