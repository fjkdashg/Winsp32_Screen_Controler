# -*- coding: utf-8 -*-
# 详查 V4 描述符每个选择器: UsageMin/Max, LMin/LMax, Size/Count, 所在TLC
import re

src = open(r"F:\WorkBuddy_Project\display-auto-rotate\Winsp32_Screen_Controler\main\hid_report_variants.c",
           encoding="utf-8").read()
data = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", 
        re.search(r"s_desc_v4\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1))]

SIZE = {0: 0, 1: 1, 2: 2, 3: 4}
NAMES = {(0x20, 0x0309): "Connection Type", (0x20, 0x0316): "Reporting State",
         (0x20, 0x0319): "Power State", (0x20, 0x0201): "Sensor State",
         (0x20, 0x0202): "Sensor Event", (0x20, 0x030E): "Report Interval"}

i = 0
page = 0
tlc = 0
rid = 0
stack = []
cur_prop_usage = None
cur = {}
tlc_props = []

while i < len(data):
    c = data[i]
    t, ty, sz = c >> 4, (c >> 2) & 3, SIZE[c & 3]
    val = int.from_bytes(bytes(data[i+1:i+1+sz]), "little") if sz else 0
    signed = False
    i += 1 + sz

    if t == 0xA:  # COLLECTION
        stack.append(c)
        if len(stack) == 1:
            tlc += 1
    elif c == 0xC0:
        if stack:
            stack.pop()
            if len(stack) == 1 and cur_prop_usage is not None:
                # 结束一个属性 logical collection
                tlc_props.append((tlc, rid, cur_prop_usage, dict(cur)))
                cur_prop_usage = None
                cur = {}
    elif t == 0x0 and ty == 1 and sz == 1 and c == 0x85:
        rid = val
    elif t == 0x0 and ty == 2:  # LOCAL Usage
        u = (page << 16) | val
        if cur_prop_usage is None and len(stack) == 2:
            cur_prop_usage = u  # 属性 usage（TLC 内第一层）
        else:
            cur.setdefault("usages", []).append(u)
    elif t == 0x1 and ty == 2:  # Usage Min/Max: tags 0x1A(min) 0x2A(max)
        pass
    elif c in (0x1A,):
        cur["umin"] = (page << 16) | val
    elif c in (0x2A,):
        cur["umax"] = (page << 16) | val
    elif c == 0x14:
        cur.setdefault("lmin", []).append(val if sz else 0)
    elif c == 0x15:
        cur.setdefault("lmin", []).append(val if sz else 0)
    elif c == 0x24:
        cur.setdefault("lmax", []).append(val)
    elif c == 0x25:
        cur.setdefault("lmax", []).append(val)
    elif c == 0x26:
        cur.setdefault("lmax", []).append(val)
    elif c == 0x27:
        cur.setdefault("lmax", []).append(val)
    elif t == 0x7 and ty == 1:
        cur["size"] = val
    elif t == 0x9 and ty == 1:
        cur["count"] = val
    elif t == 0xB and sz:
        cur["flags"] = val

print("TLC  RID  属性(usage)          UsageMin-Max      LMin            LMax       Size Count Flags")
for tlc, rid, pu, cur in tlc_props:
    name = NAMES.get(pu, "0x%06X" % pu)
    umin = cur.get("umin", 0)
    umax = cur.get("umax", 0)
    lmins = cur.get("lmin", [])
    lmaxs = cur.get("lmax", [])
    print("T%d   R%d   %-18s  0x%04X-0x%04X   %-14s  %-9s  %-4s %-5s 0x%02X" % (
        tlc, rid, name, umin & 0xFFFF, umax & 0xFFFF,
        ",".join(map(str, lmins)) or "-",
        ",".join(map(str, lmaxs)) or "-",
        cur.get("size", "?"), cur.get("count", "?"), cur.get("flags", 0)))
