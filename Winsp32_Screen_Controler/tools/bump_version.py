# bump_version.py — 版本号管理工具（版本号规则：主版本号.次版本号.构建序号）
#
# 用法：
#   python tools/bump_version.py minor                # 新增功能：次版本号 +1，构建序号归 0
#   python tools/bump_version.py major --major-confirm  # 整体方案重大变动，人工确认后：主版本号 +1，次/构建归 0
#
# 构建序号不在此维护：每次成功构建由 CMake POST_BUILD 自动 +1（bump_build.py）。
import argparse
import re
import sys
from pathlib import Path

CMAKE = Path(__file__).resolve().parents[1] / "CMakeLists.txt"
BUILD_FILE = CMAKE.parent / "version_build.txt"


def main():
    ap = argparse.ArgumentParser(description="bump project version (minor/major)")
    ap.add_argument("part", choices=["minor", "major"])
    ap.add_argument("--major-confirm", action="store_true",
                    help="主版本号递增的人工确认开关（缺省则拒绝执行）")
    args = ap.parse_args()

    if args.part == "major" and not args.major_confirm:
        print("拒绝：主版本号递增需要人工确认。"
              "整体方案发生重大变动时，由用户明确确认后加 --major-confirm 重试。",
              file=sys.stderr)
        return 2

    text = CMAKE.read_text(encoding="utf-8")
    m = re.search(r"project\((\w+)\s+VERSION\s+(\d+)\.(\d+)\.\$\{VERSION_BUILD_STR\}\)", text)
    if not m:
        print(f"未在 {CMAKE} 中找到 project(... VERSION M.m.${{VERSION_BUILD_STR}})",
              file=sys.stderr)
        return 1

    name, major, minor = m.group(1), int(m.group(2)), int(m.group(3))
    if args.part == "minor":
        major, minor = major, minor + 1
    else:  # major：人工已确认
        major, minor = major + 1, 0

    text = text.replace(
        f"project({name} VERSION {m.group(2)}.{m.group(3)}.",
        f"project({name} VERSION {major}.{minor}.", 1)
    CMAKE.write_text(text, encoding="utf-8")
    BUILD_FILE.write_text("0\n", encoding="ascii")

    print(f"version -> {major}.{minor}.0 (build counter reset; "
          f"next successful build = {major}.{minor}.0)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
