# -*- coding: utf-8 -*-
"""desc_parser.py — 解析 HID report descriptor，复刻 HidP preparsed 语义
输出：每个 top-level collection 的 LC 树 + FEATURE value/button caps（含位偏移）
并模拟 SensorsHid 驱动的 DetermineProperties 扫描算法与 1-槽 GetUsages。
用法: python desc_parser.py [变体号]
"""
import re, sys, struct

def extract_desc(variant_idx=4):
    """从 hid_report_variants.c 抽取指定变体的描述符字节"""
    src = open(r"F:\WorkBuddy_Project\display-auto-rotate\Winsp32_Screen_Controler\main\hid_report_variants.c",
               encoding="utf-8").read()
    # 找该变体的描述符数组: 形如 const uint8_t hid_report_descriptor_V<n>[] = {...};
    m = re.search(r"s_desc_v%d\s*\[\]\s*=\s*\{(.*?)\};" % variant_idx, src, re.S)
    if not m:
        # 尝试更宽松: 找该变体名字附近的第一个 {...};
        m = re.search(r"s_desc_v%d\s*\[\]\s*=\s*\{(.*?)\};\s*$" % variant_idx, src, re.S | re.M)
    assert m, "descriptor not found"
    body = m.group(1)
    # 去掉注释
    body = re.sub(r"//[^\n]*", "", body)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", body))

class Collection:
    def __init__(self, usage, ctype):
        self.usage = usage          # collection 的 UsageId
        self.type = ctype           # 1=Link 2=App 3=Physical 4=Logical
        self.children = []
        self.lc = None              # Windows LC 编号（DFS，0=root）
        self.caps_v = []            # (report_id, usage_min, usage_max, lmin, lmax, size_bits, count, bit_off)
        self.caps_b = []            # 同上，button(array) caps

class Item:
    def __init__(self, tag, value):
        self.tag = tag
        self.value = value

def parse_items(data):
    items = []
    i = 0
    while i < len(data):
        b = data[i]; i += 1
        tag = b & 0xFC
        size = b & 0x03
        if size == 3: size = 4
        if size == 0:
            val = None
        else:
            raw = data[i:i+size]; i += size
            if tag in (0x14, 0x24, 0x34, 0x44):   # signed global (logical/physical min/max)
                fmt = {1: "<b", 2: "<h", 4: "<i"}[size]
                val = struct.unpack(fmt, raw)[0]
            else:
                val = int.from_bytes(raw, "little")
        items.append(Item(tag, val))
    return items

class Parser:
    """一次解析 = 一个 top-level collection 的 preparsed"""
    def __init__(self, items):
        self.items = items
        self.nodes = []            # LC_NODE-like dicts
        # root node (LC0)
        self.nodes.append(dict(usage=0, page=0, parent=0, children=0, type="ROOT"))

    def run(self):
        # 全局状态
        page = 0
        lmin = lmax = 0
        pmin = pmax = 0
        rpt_id = 0
        rpt_size = 0
        rpt_count = 0
        # US/VU 栈（Push/Pop）
        stack = []
        # 当前 collection 栈
        col_stack = []
        # 顶层（root）collection 列表
        top_levels = []
        # report bit 偏移 per (rid, type)
        bit_off = {}   # (rid, 'in'/'out'/'feat') -> bits
        # pending local usages
        usages = []
        umin = umax = None
        # caps 输出
        self.value_caps = []
        self.button_caps = []   # dict(rid, lc_node, umin, umax, lmin, lmax, size, count, bit_off, type)

        def cur():
            return col_stack[-1] if col_stack else None

        for it in self.items:
            t, v = it.tag, it.value
            if t == 0x04: page = v                       # UsagePage
            elif t == 0x14: lmin = v                     # LogicalMin
            elif t == 0x24: lmax = v                     # LogicalMax
            elif t == 0x34: pmin = v
            elif t == 0x44: pmax = v
            elif t == 0x54: pass                         # UnitExponent
            elif t == 0x64: pass                         # Unit
            elif t == 0x74: rpt_size = v                 # ReportSize
            elif t == 0x84: rpt_id = v                   # ReportID
            elif t == 0x94: rpt_count = v                # ReportCount
            elif t == 0xA0 and it.value is None:         # Push（无数据）
                stack.append((page, lmin, lmax, rpt_id, rpt_size, rpt_count))
            elif t == 0xB0 and it.value is None:         # Pop（无数据）
                page, lmin, lmax, rpt_id, rpt_size, rpt_count = stack.pop()
            elif t == 0x08:                              # Usage (local)
                usages.append(v)
            elif t == 0x18: umin = v                     # UsageMin
            elif t == 0x28: umax = v                     # UsageMax
            elif t == 0xA0:                              # Collection（带 1 字节类型）
                ctype = {0x00: "Physical", 0x01: "App", 0x02: "Logical", 0x03: "Report",
                         0x04: "NamedArray", 0x05: "UsageSwitch", 0x06: "UsageModifier"}[v & 0xFF]
                usage = usages[-1] if usages else 0
                print('[DBG] collection pending', [hex(x) for x in usages])
                usages = []
                col = Collection(usage, ctype)
                parent = cur()
                if parent is None:
                    top_levels.append(col)
                else:
                    parent.children.append(col)
                col_stack.append(col)
            elif t == 0xC0:                              # EndCollection
                col_stack.pop()
            elif t in (0x80, 0x90, 0xB0):
                typ = {"0x80": "in", "0x90": "out", "0xb0": "feat"}[hex(t)]
                flags = (v or 0) & 0x03
                const = flags & 0x01
                var = flags & 0x02
                key = (rpt_id, typ)
                base_bits = bit_off.get(key, 0)
                col = cur()
                if usages or (umin is not None):
                    u_lo = umin if umin is not None else (usages[0] if usages else 0)
                    u_hi = umax if umax is not None else (usages[-1] if usages else 0)
                else:
                    u_lo = u_hi = 0
                if const:
                    bit_off[key] = base_bits + rpt_size * rpt_count
                elif var:
                    for k in range(max(rpt_count, 1)):
                        u = usages[k] if k < len(usages) else u_lo
                        d = dict(rid=rpt_id, lc=col, usage=u, lmin=lmin, lmax=lmax,
                                 size=rpt_size, bit_off=base_bits + k * rpt_size)
                        if typ == "in": d["itype"] = "in"
                        self.value_caps.append(d)
                    bit_off[key] = base_bits + rpt_size * rpt_count
                else:
                    d = dict(rid=rpt_id, lc=col, umin=u_lo, umax=u_hi,
                             lmin=lmin, lmax=lmax, size=rpt_size, count=rpt_count,
                             bit_off=base_bits)
                    if typ == "in": d["itype"] = "in"
                    self.button_caps.append(d)
                    bit_off[key] = base_bits + rpt_size * rpt_count
                usages = []; umin = umax = None

        # LC 编号（Windows 规则：0=root，然后 DFS）
        def assign(col, lc):
            col.lc = lc
            self.nodes.append(dict(usage=col.usage, page=0, parent=0, children=len(col.children),
                                   type=col.type, col=col))
            nxt = lc + 1
            for ch in col.children:
                nxt = assign(ch, nxt)
            return nxt
        lc = 1
        for t in top_levels:
            lc = assign(t, lc)
        self.top_levels = top_levels
        return self

def dump(desc_bytes, label):
    items = parse_items(desc_bytes)
    p = Parser(items).run()
    print(f"===== {label} =====")
    print(f"desc {len(desc_bytes)}B, LC nodes={len(p.nodes)}")
    def walk(col, depth):
        print("  " * depth + f"LC{col.lc} [{col.type}] usage=0x{col.usage:04X} children={len(col.children)}")
        for c in col.children:
            walk(c, depth + 1)
    for t in p.top_levels:
        walk(t, 0)
    print("  -- FEATURE caps --")
    for c in p.value_caps:
        if c.get("itype") != "in":
            print(f"    V  rid={c['rid']} LC{c['lc'].lc} usage=0x{c['usage']:04X} lmin={c['lmin']} lmax={c['lmax']} "
                  f"size={c['size']} off={c['bit_off']}")
    for c in p.button_caps:
        print(f"    B  rid={c['rid']} LC{c['lc'].lc} (parent usage=0x{c['lc'].usage:04X}) U=0x{c['umin']:04X}-0x{c['umax']:04X} "
              f"lmin={c['lmin']} lmax={c['lmax']} size={c['size']} off={c['bit_off']}")
    print("  -- INPUT caps --")
    for c in p.value_caps:
        if c.get("itype") == "in":
            print(f"    V  rid={c['rid']} LC{c['lc'].lc} usage=0x{c['usage']:04X} size={c['size']} off={c['bit_off']}")
    for c in p.button_caps:
        if c.get("itype") == "in":
            print(f"    B  rid={c['rid']} LC{c['lc'].lc} (parent usage=0x{c['lc'].usage:04X}) U=0x{c['umin']:04X}-0x{c['umax']:04X} "
                  f"lmin={c['lmin']} lmax={c['lmax']} size={c['size']} off={c['bit_off']}")
    return p

def simulate_feature_usages(p, rid, report_bytes):
    """给定 feature 报告字节，计算每个 collection 子树内按下的 page-0x20 usages"""
    # feature caps（button）
    feats = [c for c in p.button_caps if c["rid"] == rid and c["size"] > 0]
    pressed = []   # (usage, lc_node, bit_off, size)
    for c in feats:
        val = get_bits(report_bytes, c["bit_off"], c["size"])
        if c["lmin"] <= val <= c["lmax"]:
            usage = c["umin"] + (val - c["lmin"]) if not (c["lmin"] == 0 and val == 0) else None
            # value=0 且 lmin=0 → usage=umin（按下第一个）；HidP 数组 value=0 表示未按下当 lmin=0?
            # HidP 语义: usage = UsageMin + (value - LogicalMin)；value < LogicalMin = null
            if val >= c["lmin"] and val <= c["lmax"] - 0 and (val - c["lmin"]) <= (c["umax"] - c["umin"]):
                pressed.append((usage, c["lc"], c["bit_off"], c["size"]))
    # 每个节点子树内按下的 usage 集合
    def subtree_lcs(col):
        s = [col]
        for ch in col.children:
            s += subtree_lcs(ch)
        return s
    out = {}
    for node in p.nodes:
        col = node.get("col")
        if col is None:
            out[0] = None
            continue
        lcs = set(id(x) for x in subtree_lcs(col))
        us = [u for (u, lc, _, _) in pressed if id(lc) in lcs]
        out[col.lc] = us
    return out, pressed

def get_bits(data, bit_off, nbits):
    val = 0
    for i in range(nbits):
        byte = (bit_off + i) // 8
        bit = (bit_off + i) % 8
        if byte < len(data) and (data[byte] >> bit) & 1:
            val |= 1 << i
    return val

def build_feature_report(p, rid, values):
    """按 caps 位域构造 feature 报告（模拟固件 put_bits）"""
    feats = [c for c in p.button_caps if c["rid"] == rid and c["size"] > 0]
    nbytes = 0
    for c in feats:
        nbytes = max(nbytes, (c["bit_off"] + c["size"] * c["count"] + 7) // 8)
    rep = bytearray(max(nbytes + 1, 12))
    rep[0] = rid
    for c, val in zip(feats, values):
        put_bits(rep, 1 + c["bit_off"] // 8, c["bit_off"] % 8, val, c["size"])
    return bytes(rep)

def put_bits(buf, byte, bit, val, n):
    for i in range(n):
        if (val >> i) & 1:
            b = byte + (bit + i) // 8
            buf[b] |= 1 << ((bit + i) % 8)

if __name__ == "__main__":
    vi = int(sys.argv[1]) if len(sys.argv) > 1 else 4
    desc = extract_desc(vi)
    print(f"V{vi} descriptor: {len(desc)}B")
    p = dump(desc, f"V{vi}")
    # 模拟 mode 0 (官方值: conn=1 rep=1 pow=1 state=1) 的 feature 报告
    feat_btns = [c for c in p.button_caps if c["size"] > 0]
    print("feature button caps:", [(hex(c["umin"]), hex(c["umax"]), c["lmin"], c["lmax"], c["size"]) for c in feat_btns])
    rep = build_feature_report(p, feat_btns[0]["rid"], [1] * len(feat_btns))
    print("mode0 feature report:", rep.hex(" "))
    per_lc, pressed = simulate_feature_usages(p, feat_btns[0]["rid"], rep)
    print("pressed usages:", [(hex(u), f"LC{lc.lc}") for (u, lc, o, s) in pressed])
    print("1-slot GetUsages per LC scope:")
    for lc, us in sorted(per_lc.items()):
        if us is None: continue
        verdict = "0007 BUFFER_TOO_SMALL" if len(us) > 1 else ("ok " + str([hex(x) for x in us]) if us else "none")
        print(f"  LC{lc}: {len(us)} pressed -> {verdict}")