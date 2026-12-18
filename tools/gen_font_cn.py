# -*- coding: utf-8 -*-
r"""
gen_font_cn.py — 生成项目自定义点阵字体 main/ui/font_cn.h

字符来源：下方 UI_STRINGS（固件传感器页/设置页实际使用的全部文案）。
  - 全部可打印 ASCII（0x20..0x7E）强制收录（版本号/SSID/IP/单位等任意 ASCII）
  - 其余字符取自 UI_STRINGS 去重
规格：中文/全角 20x20（每行 3 字节，共 60B）；ASCII 半角 10x20（每行 2 字节，共 40B）；
      返回符号 ⫷ 单独 30x20（每行 4 字节，共 80B，拉伸填满单元格）。
渲染：阿里妈妈普惠体 3 45 Light（AlibabaPuHuiTi-3-45-Light.ttf）@20px，阈值二值化；
      ⫷ 改用 Segoe UI Symbol（主字体缺该字形，会渲染成豆腐块）。
体积：约 116 汉字/符号 x60B + 95 ASCII x40B + ⫷ 80B ≈ 10KB。
"""
from PIL import Image, ImageDraw, ImageFont
import os
import sys

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")

OUT = os.path.join(os.path.dirname(__file__), "..", "Winsp32_Screen_Controler", "main", "ui", "font_cn.h")
FONT_PATH = r"F:\ComputerInit\AlibabaPuHuiTi-3-45-Light\AlibabaPuHuiTi-3-45-Light.ttf"
FONT_LABEL = os.path.basename(FONT_PATH)
WIDE_FONT_PATH = r"C:\Windows\Fonts\seguisym.ttf"  # 主字体缺 ⫷，会渲染成豆腐块
WIDE_FONT_LABEL = os.path.basename(WIDE_FONT_PATH)
ASCII_W, ASCII_H, ASCII_BPR = 10, 20, 2
CJK_W, CJK_H, CJK_BPR = 20, 20, 3
WIDE_W, WIDE_H, WIDE_BPR = 30, 20, 4
WIDE_CHARS = "⫷"
WIDE_CP = ord(WIDE_CHARS)
WIDE_SET = set(ord(c) for c in WIDE_CHARS)
ASCII_THRESHOLD = 60
CJK_THRESHOLD = 100
ASCII_GLYPH_BYTES = ASCII_H * ASCII_BPR
CJK_GLYPH_BYTES = CJK_H * CJK_BPR
WIDE_GLYPH_BYTES = WIDE_H * WIDE_BPR
RESAMPLE = getattr(Image, "Resampling", Image).LANCZOS

# ---- 固件 UI 实际文案（字符集唯一来源）----
UI_STRINGS = [
    # 传感器页
    "姿态传感器", "USB 已连接", "USB 未连接", "旋转", "横屏", "竖屏",
    "角度", "轴", "状态", "稳定", "晃动", "常亮", "息屏", "秒", "触摸唤醒",
    "左滑进入设置", "方向",
    # 设置通用
    "设置", "硬件菜单", "网络信息", "固件更新", "屏幕显示", "系统", "返回",
    "右滑返回传感器",
    # 网络信息页
    "状态", "已连接", "未连接", "网络名称", "IP 地址", "子网掩码", "网关",
    "DNS 服务器", "信号强度",
    # 屏幕显示页
    "息屏超时", "30 秒", "60 秒", "120 秒", "300 秒", "600 秒", "常亮",
    "点按即生效，已自动保存",
    # 系统页
    "固件版本", "立即重启", "重启设备", "固件写入模式",
    # 更新页
    "当前版本", "最新版本", "更新", "重启", "重试", "用时",
    # OTA 状态（ota_update.c）
    "待机", "等待网络连接…", "未连接网络", "正在检查更新…", "检查失败",
    "已是最新", "发现新版本", "正在下载", "下载完成", "升级失败",
    "直连", "CDN",
    # 页面 2（PC 状态）
    "PC 状态", "内存", "虚拟内存", "网速", "磁盘", "PC 实时 1s", "等待 PC 数据",
]

# 额外符号（代码里直接出现的非 ASCII 字符）
EXTRA_CHARS = "·°…，↩⫷"

def build_charset():
    chars = set(EXTRA_CHARS)
    for s in UI_STRINGS:
        chars.update(s)
    # 可打印 ASCII 全收（SSID/IP/版本号/单位等任意 ASCII 都能显示）
    for c in range(0x20, 0x7F):
        chars.add(chr(c))
    return sorted(chars)

def render_char(ch, cell_w, cell_h, font, threshold, stretch=False):
    probe = Image.new("L", (cell_w * 4, cell_h * 4), 0)
    bbox = ImageDraw.Draw(probe).textbbox((0, 0), ch, font=font)
    gw = max(1, bbox[2] - bbox[0])
    gh = max(1, bbox[3] - bbox[1])

    glyph_img = Image.new("L", (gw, gh), 0)
    ImageDraw.Draw(glyph_img).text((-bbox[0], -bbox[1]), ch, font=font, fill=255)

    if stretch:
        glyph_img = glyph_img.resize((cell_w, cell_h), RESAMPLE)
        gw, gh = cell_w, cell_h
    else:
        # ASCII 10x20 为窄高字形：超宽时只横向压缩到单元格宽，高度保持原比例。
        if gw > cell_w:
            glyph_img = glyph_img.resize((cell_w, gh), RESAMPLE)
            gw = cell_w
        if gh > cell_h:
            glyph_img = glyph_img.resize((gw, cell_h), RESAMPLE)
            gh = cell_h

    img = Image.new("L", (cell_w, cell_h), 0)
    img.paste(glyph_img, ((cell_w - gw) // 2, (cell_h - gh) // 2))
    px = img.load()
    rows = []
    word_bits = 8 * ((cell_w + 7) // 8)
    for ry in range(cell_h):
        row = 0
        for rx in range(cell_w):
            if px[rx, ry] >= threshold:
                row |= 1 << (word_bits - 1 - rx)
        rows.append(row)
    return rows

def emit_byte_rows(rows, bytes_per_row, var_name, out):
    out.append("static const uint8_t %s[] = {" % var_name)
    line = "   "
    i = 0
    for row in rows:
        for b in range(bytes_per_row):
            line += " 0x%02X," % ((row >> (8 * (bytes_per_row - 1 - b))) & 0xFF)
            i += 1
            if i % 12 == 0:
                out.append(line)
                line = "   "
    if line.strip():
        out.append(line)
    out.append("};")

def main():
    chars = build_charset()
    font_ascii = ImageFont.truetype(FONT_PATH, ASCII_H)
    font_cjk = ImageFont.truetype(FONT_PATH, CJK_H)
    font_wide = ImageFont.truetype(WIDE_FONT_PATH, WIDE_H)

    ascii_rows = []      # 0x20..0x7E 顺序，每个 20 行 x2B
    cjk = []             # (cp, rows[20][3B])
    wide_rows = render_char(WIDE_CHARS, WIDE_W, WIDE_H,
                            font_wide, CJK_THRESHOLD, stretch=True)
    for ch in chars:
        cp = ord(ch)
        if 0x20 <= cp <= 0x7E:
            ascii_rows.extend(render_char(ch, ASCII_W, ASCII_H,
                                          font_ascii, ASCII_THRESHOLD))
        elif cp in WIDE_SET:
            continue
        else:
            cjk.append((cp, render_char(ch, CJK_W, CJK_H,
                                        font_cjk, CJK_THRESHOLD)))
    cjk.sort(key=lambda e: e[0])

    out = []
    out.append("/*")
    out.append(" * font_cn.h — 项目自定义点阵字体（自动生成：python tools/gen_font_cn.py）")
    out.append(" *")
    out.append(" * 只收录项目实际用到的字符，位图按行打包以压缩体积：")
    out.append(" *   - ASCII 0x20..0x7E：%dx%d，每行 %dB，共 95x%d = %dB"
               % (ASCII_W, ASCII_H, ASCII_BPR, ASCII_GLYPH_BYTES, 95 * ASCII_GLYPH_BYTES))
    out.append(" *   - 其余（中文/全角符号）：%dx%d，每行 %dB，共 %d 字 x%dB = %dB"
               % (CJK_W, CJK_H, CJK_BPR, len(cjk), CJK_GLYPH_BYTES,
                  len(cjk) * CJK_GLYPH_BYTES))
    out.append(" *   - 返回符号 ⫷：%dx%d，每行 %dB，共 %dB"
               % (WIDE_W, WIDE_H, WIDE_BPR, WIDE_GLYPH_BYTES))
    out.append(" * 渲染：%s @%d/%dpx，阈值二值化。" % (FONT_LABEL, CJK_H, ASCII_H))
    out.append(" * ⫷ 渲染：%s @%dpx（主字体缺字形，避免豆腐块）。" % (WIDE_FONT_LABEL, WIDE_H))
    out.append(" * 行内位序：最高 bit = 最左像素。")
    out.append(" */")
    out.append("#pragma once")
    out.append("")
    out.append("#include <stdint.h>")
    out.append("")
    out.append("#define FONT_CN_ASCII_W     %du" % ASCII_W)
    out.append("#define FONT_CN_ASCII_H     %du" % ASCII_H)
    out.append("#define FONT_CN_ASCII_BPR   %du" % ASCII_BPR)
    out.append("#define FONT_CN_ASCII_FIRST 0x20u")
    out.append("#define FONT_CN_ASCII_LAST  0x7Eu")
    out.append("#define FONT_CN_CJK_W       %du" % CJK_W)
    out.append("#define FONT_CN_CJK_H       %du" % CJK_H)
    out.append("#define FONT_CN_CJK_BPR     %du" % CJK_BPR)
    out.append("#define FONT_CN_CJK_COUNT   %du" % len(cjk))
    out.append("#define FONT_CN_WIDE_W      %du" % WIDE_W)
    out.append("#define FONT_CN_WIDE_H      %du" % WIDE_H)
    out.append("#define FONT_CN_WIDE_BPR    %du" % WIDE_BPR)
    out.append("#define FONT_CN_WIDE_CP     0x%04Xu" % WIDE_CP)
    out.append("")

    emit_byte_rows(ascii_rows, ASCII_BPR, "FONT_CN_ASCII", out)
    out.append("")

    emit_byte_rows(wide_rows, WIDE_BPR, "FONT_CN_WIDE", out)
    out.append("")

    # CJK 数据块（所有字形位图连续存放）
    data = []
    offsets = []
    off = 0
    for cp, rows in cjk:
        offsets.append((cp, off))
        for row in rows:
            for b in range(CJK_BPR):
                data.append((row >> (8 * (CJK_BPR - 1 - b))) & 0xFF)
        off += CJK_GLYPH_BYTES

    emit_byte_rows(data, 1, "FONT_CN_CJK_DATA", out)
    out.append("")

    out.append("/* 码点 -> 数据偏移（升序，供二分查找；offset 单位为字节） */")
    out.append("typedef struct { uint16_t cp; uint16_t off; } font_cn_entry_t;")
    out.append("static const font_cn_entry_t FONT_CN_CJK_ENTRIES[FONT_CN_CJK_COUNT] = {")
    line = "   "
    for i, (cp, o) in enumerate(offsets):
        line += " {0x%04X,0x%04X}," % (cp, o)
        if (i + 1) % 4 == 0:
            out.append(line)
            line = "   "
    if line.strip():
        out.append(line)
    out.append("};")
    out.append("")

    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))

    total = 95 * ASCII_GLYPH_BYTES + len(wide_rows) * WIDE_BPR + len(data)
    print("charset: %d chars (ASCII 95 + CJK %d + wide %d)" %
          (len(chars), len(cjk), len(WIDE_CHARS)))
    print("font bytes: %d (~%.1fKB) -> %s" % (total, total / 1024.0, os.path.normpath(OUT)))
    cjk_list = "".join(chr(cp) for cp, _ in cjk)
    print("CJK chars: %s" % cjk_list)

if __name__ == "__main__":
    main()
