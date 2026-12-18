#!/usr/bin/env python3
"""HID report descriptor byte-level audit.

Extracts a C uint8_t array (the project's hid_report_desc[], or a Waratah
generated .h file), decodes every HID short item, and reports:

  * item stream with usage/global/main decoding
  * report bit/byte sizes grouped by Report ID
  * byte-alignment, collection balance, Array-item usage-range checks
  * Logical Min/Max width and Unit/UnitExponent encoding

Usage:
    python hid_descriptor_audit.py <path-to-c-or-h-file> [array-name]

This is a READ-ONLY audit helper. It does not modify the firmware.
"""
import re
import sys
from collections import OrderedDict

MAIN = {
    0x8: "Input", 0x9: "Output", 0xA: "Collection",
    0xB: "Feature", 0xC: "EndCollection",
}
GLOBAL = {
    0x0: "UsagePage", 0x1: "LogicalMinimum", 0x2: "LogicalMaximum",
    0x3: "PhysicalMinimum", 0x4: "PhysicalMaximum", 0x5: "UnitExponent",
    0x6: "Unit", 0x7: "ReportSize", 0x8: "ReportId", 0x9: "ReportCount",
    0xA: "Push", 0xB: "Pop",
}
LOCAL = {
    0x0: "Usage", 0x1: "UsageMinimum", 0x2: "UsageMaximum",
    0x3: "DesignatorIndex", 0x4: "DesignatorMinimum", 0x5: "DesignatorMaximum",
    0x7: "StringIndex", 0x8: "StringMinimum", 0x9: "StringMaximum", 0xA: "Delimiter",
}
COLLECTION = {0x00: "Physical", 0x01: "Application", 0x02: "Logical",
              0x03: "Report", 0x04: "NamedArray", 0x05: "UsageSwitch",
              0x06: "UsageModifier"}


def signed(data):
    return int.from_bytes(data, "little", signed=True)


def unsigned(data):
    return int.from_bytes(data, "little", signed=False)


def decode_flags(v):
    return ("Constant" if v & 1 else "Data",
            "Variable" if v & 2 else "Array",
            "Relative" if v & 4 else "Absolute")


def extract_array(path, name):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    m = re.search(r"\b" + re.escape(name) + r"\s*\[\s*\]\s*=\s*\{(.*?)\n\};",
                  text, re.S)
    if not m:
        raise SystemExit("array '%s' not found in %s" % (name, path))
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    body = re.sub(r"//[^\n]*", "", body)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})\b", body)]


def parse(data):
    items = []
    i = 0
    while i < len(data):
        prefix = data[i]
        i += 1
        if prefix == 0xFE:                      # long item
            size = data[i]
            tag = data[i + 1]
            payload = data[i + 2:i + 2 + size]
            i += 2 + size
            items.append(("Long", tag, payload))
            continue
        size = prefix & 0x03
        if size == 3:
            size = 4
        typ = (prefix >> 2) & 0x03
        tag = (prefix >> 4) & 0x0F
        payload = bytes(data[i:i + size])
        i += size
        table = {0: MAIN, 1: GLOBAL, 2: LOCAL}.get(typ, {})
        kind = {0: "Main", 1: "Global", 2: "Local"}.get(typ, "Reserved")
        items.append((kind, table.get(tag, "Tag0x%X" % tag), payload))
    return items


def audit(path, name):
    data = extract_array(path, name)
    items = parse(data)
    print("=" * 78)
    print("FILE : %s" % path)
    print("ARRAY: %s   LENGTH: %d bytes" % (name, len(data)))
    print("=" * 78)
    print("HEX  : " + " ".join("%02X" % b for b in data))
    print("-" * 78)

    g = {"UsagePage": 0, "LogicalMinimum": 0, "LogicalMaximum": 0,
         "ReportSize": 0, "ReportCount": 0, "ReportId": 0,
         "Unit": 0, "UnitExponent": 0}
    local = {}
    depth = 0
    reports = OrderedDict()
    findings = []
    idx = 0

    for kind, tag, payload in items:
        idx += 1
        val_str = ""
        if tag in GLOBAL.values() and kind == "Global":
            if tag == "ReportId":
                g[tag] = unsigned(payload)
            elif tag in ("UsagePage", "ReportSize", "ReportCount", "Unit"):
                g[tag] = unsigned(payload)
            elif tag in ("LogicalMinimum", "LogicalMaximum", "PhysicalMinimum",
                         "PhysicalMaximum", "UnitExponent"):
                g[tag] = signed(payload)
            val_str = "%d (0x%X)" % (g[tag], unsigned(payload))
        elif tag in LOCAL.values() and kind == "Local":
            v = unsigned(payload)
            local[tag] = v
            val_str = "0x%04X" % v
        elif tag == "Collection" and kind == "Main":
            depth += 1
            val_str = COLLECTION.get(unsigned(payload), str(unsigned(payload)))
        elif tag == "EndCollection" and kind == "Main":
            depth -= 1
        elif tag in ("Input", "Output", "Feature") and kind == "Main":
            flags = unsigned(payload)
            flagtxt = ",".join(decode_flags(flags))
            val_str = "0x%02X (%s)" % (flags, flagtxt)
            rid = g["ReportId"]
            key = (rid, tag)
            bits = g["ReportSize"] * g["ReportCount"]
            reports.setdefault(key, 0)
            reports[key] += bits
            if "Array" in flagtxt.split(","):
                if "UsageMinimum" not in local or "UsageMaximum" not in local:
                    findings.append(
                        "L%d: %s item is Data,Array,Abs but has NO UsageMinimum/"
                        "UsageMaximum -> HID parser cannot resolve selectors"
                        % (idx, tag))
            if g["ReportSize"] > 32:
                findings.append("L%d: ReportSize=%d exceeds 4 bytes" %
                                (idx, g["ReportSize"]))
            local = {}
        print("%3d  %-7s %-16s %s" % (idx, kind, tag, val_str))

    print("-" * 78)
    print("REPORT SIZES (bits, excluding any ReportId prefix byte):")
    for (rid, kind), bits in reports.items():
        print("  ReportId=%-3d %-8s %4d bits = %6.2f bytes%s" %
              (rid, kind, bits, bits / 8.0,
               "" if bits % 8 == 0 else "   <-- NOT byte aligned"))
        if bits % 8:
            findings.append("ReportId=%d %s is not byte aligned (%d bits)" %
                            (rid, kind, bits))
    print("COLLECTION DEPTH at end: %d %s" %
          (depth, "(balanced)" if depth == 0 else "<-- UNBALANCED"))
    if depth != 0:
        findings.append("Unbalanced collections (depth=%d)" % depth)
    print("REPORT_ID present: %s" % ("yes" if any(i[1] == "ReportId" for i in items)
                                     else "NO (single report, id=0)"))
    print("-" * 78)
    print("FINDINGS (%d):" % len(findings))
    for f in findings:
        print("  [!] " + f)
    if not findings:
        print("  (none)")
    print("")
    return data, items


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    path = sys.argv[1]
    name = sys.argv[2] if len(sys.argv) > 2 else "hid_report_desc"
    audit(path, name)


if __name__ == "__main__":
    main()
