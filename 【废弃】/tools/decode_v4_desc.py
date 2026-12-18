# -*- coding: utf-8 -*-
# 解码 V4 (PID 1014, 797B) 描述符: 按 TLC/ReportId 统计 Feature/Input 数据位数
# -> 推导 wire 报告长度（多 ReportId 时 wire = 1B id + payload）
import re

src = open(r"F:\WorkBuddy_Project\display-auto-rotate\Winsp32_Screen_Controler\main\hid_report_variants.c",
           encoding="utf-8").read()
m = re.search(r"s_desc_v4\[\]\s*=\s*\{(.*?)\};", src, re.S)
data = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", m.group(1))]
print("descriptor bytes:", len(data))

SIZE = {0: 0, 1: 1, 2: 2, 3: 4}
i = 0
rid = 0
tlc = 0
last_size = 0
last_count = 0
feat_items = []
inpt_items = []
stack = []

while i < len(data):
    c = data[i]
    t, sz = c >> 4, SIZE[c & 3]
    val = int.from_bytes(bytes(data[i+1:i+1+sz]), "little") if sz else 0
    i += 1 + sz
    if t == 0xA:                      # COLLECTION
        stack.append(c)
        if len(stack) == 1:
            tlc += 1
    elif c == 0xC0:                   # END_COLLECTION
        if stack:
            stack.pop()
    elif t == 0x7 and (c >> 2) & 3 == 1 and sz:   # global REPORT_SIZE (tag 7)
        last_size = val
    elif t == 0x9 and (c >> 2) & 3 == 1 and sz:   # global REPORT_COUNT (tag 9)
        last_count = val
    elif t == 0x8 and sz:             # INPUT main
        if (val & 0x03) != 0x03:
            inpt_items.append((tlc, rid, last_size, last_count, val))
    elif t == 0xB and sz:             # FEATURE main
        if (val & 0x03) != 0x03:
            feat_items.append((tlc, rid, last_size, last_count, val))
    elif t == 0x8 and sz == 0 or c == 0x85:       # REPORT_ID (tag 8? no: 85 = REPORT_ID)
        if c == 0x85 and sz == 1:
            rid = val

print("\nREPORT_ID / TLC 对照:")
# 重新扫一遍拿 TLC 与 RID 对应
i = 0; rid = 0; tlc = 0; stack = []
tlc_rid = {}
while i < len(data):
    c = data[i]
    t, sz = c >> 4, SIZE[c & 3]
    val = int.from_bytes(bytes(data[i+1:i+1+sz]), "little") if sz else 0
    i += 1 + sz
    if t == 0xA:
        stack.append(c)
        if len(stack) == 1:
            tlc += 1
    elif c == 0xC0:
        if stack: stack.pop()
    elif c == 0x85 and sz == 1:
        rid = val
        tlc_rid.setdefault(tlc, []).append(rid)

print("\nFeature items (TLC, RID, size, count):")
for t, r, s, cc, f in feat_items:
    print("  TLC%d RID=%d size=%d count=%d flags=0x%02X" % (t, r, s, cc, f))
print("Input items (TLC, RID, size, count):")
for t, r, s, cc, f in inpt_items:
    print("  TLC%d RID=%d size=%d count=%d flags=0x%02X" % (t, r, s, cc, f))

feat_bits = {}
for t, r, s, cc, f in feat_items:
    feat_bits[r] = feat_bits.get(r, 0) + s * cc
inpt_bits = {}
for t, r, s, cc, f in inpt_items:
    inpt_bits[r] = inpt_bits.get(r, 0) + s * cc

print("\nTLC->RID:", tlc_rid)
print("\n结论:")
for r in sorted(set(list(feat_bits) + list(inpt_bits))):
    fb = feat_bits.get(r, 0)
    ib = inpt_bits.get(r, 0)
    fby = (fb + 7) // 8
    iby = (ib + 7) // 8
    print("  RID %d: Feature %d bits -> %dB payload, wire=%dB | Input %d bits -> %dB payload, wire=%dB"
          % (r, fb, fby, fby + 1, ib, iby, iby + 1))
