# bump_build.py — 构建成功后把构建序号 +1（由 CMakeLists POST_BUILD 自动调用）
import sys
from pathlib import Path

def main():
    if len(sys.argv) != 2:
        print("usage: bump_build.py <version_build.txt>", file=sys.stderr)
        return 1
    p = Path(sys.argv[1])
    n = int(p.read_text(encoding="ascii").strip())
    p.write_text(f"{n + 1}\n", encoding="ascii")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
