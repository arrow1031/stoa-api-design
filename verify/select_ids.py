# select_ids.py — 选定并验证 StFS 的分区表标识
#
# 依据：util-linux 2.42.3 的权威表
#   include/pt-mbr-partnames.h   （MBR 类型字节）
#   include/pt-gpt-partnames.h   （GPT 类型 GUID）
#
# 对 MBR 候选值：确认在权威表中**完全未出现**。
# 对 GPT 候选 GUID：校验 RFC 4122 v4 结构（版本位 4、变体位 10xx），
#                   并确认与权威表无冲突。

from __future__ import annotations
import os
import re
import sys
import uuid
from pathlib import Path

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

UL = Path(os.environ.get("UTIL_LINUX_INCLUDE", "util-linux/include"))
MBR = (UL / "pt-mbr-partnames.h").read_text(encoding="utf-8", errors="replace")
GPT = (UL / "pt-gpt-partnames.h").read_text(encoding="utf-8", errors="replace")

# ---------------------------------------------------------------- MBR
assigned_mbr = {int(m, 16) for m in re.findall(r"\{0x([0-9A-Fa-f]{2}),", MBR)}
print(f"权威表已分配 MBR 类型字节数: {len(assigned_mbr)}")

free = [b for b in range(0x01, 0x100) if b not in assigned_mbr]
def ranges(vals: list[int]) -> str:
    out, start, prev = [], vals[0], vals[0]
    for v in vals[1:]:
        if v == prev + 1:
            prev = v
            continue
        out.append(f"0x{start:02X}-0x{prev:02X}" if start != prev else f"0x{start:02X}")
        start = prev = v
    out.append(f"0x{start:02X}-0x{prev:02X}" if start != prev else f"0x{start:02X}")
    return ", ".join(out)

print(f"未分配区间（共 {len(free)} 个值）:")
print(f"  {ranges(free)}")

# 候选：0x7F。先看它周围的实际占位情况再定理由：
#   0x66-0x6F 未分配 / 0x70 = DiskSecure Multi-Boot / 0x71-0x74 未分配
#   0x75 = PC/IX / 0x76-0x7F 未分配 / 0x80 = Old Minix（进入密集分配区）
# 即 0x7F 是"0x80 密集分配块之前的最后一个未分配值"。
CHOSEN_MBR = 0x7F
print()
print(f"选定 MBR 类型字节: 0x{CHOSEN_MBR:02X}")
print(f"  在权威表中未分配: {CHOSEN_MBR not in assigned_mbr}")
print(f"  紧邻其后即密集分配区起点 0x80: {0x80 in assigned_mbr}")
print(f"  是 0x80 之前最后一个未分配值: "
      f"{max(b for b in free if b < 0x80) == CHOSEN_MBR}")
print(f"  邻近已分配值: 0x70=DiskSecure Multi-Boot, 0x75=PC/IX, 0x80=Old Minix")
print("  选择理由：位于分配表天然空隙的末端，紧贴密集区边界，")
print("            便于在十六进制视图中辨识；且 0x80-0x8E 全为系统类型（含 Linux），")
print("            不会落入 Linux 探测常用的类型区间。")

# 0x8E 必须确实是 Linux LVM（对应设计稿原方案被否决的依据）
lvm_line = re.search(r"\{0x8[eE],\s*N_\(\"([^\"]+)\"\)\}", MBR)
print(f"  佐证：0x8E 在权威表中为 \"{lvm_line.group(1) if lvm_line else '未找到'}\""
      f" —— 故不可作为自定义值")

# ---------------------------------------------------------------- GPT
assigned_gpt = {g.upper() for g in re.findall(r'DEF_GUID\("([0-9A-Fa-f-]{36})"', GPT)}
print()
print(f"权威表已分配 GPT GUID 数: {len(assigned_gpt)}")

CANDIDATES = [
    "13073c46-c0da-4696-817f-6d12902515e3",
    "bb5a53a2-849b-4aab-b2d3-17a7ddb0c5b2",
    "5804d956-f44a-4a25-9b40-51b363616183",
    "79a7a932-bd24-404c-9686-8c3a34232cf1",
]
print()
print("候选 GUID 校验（RFC 4122 v4 结构 + 与权威表无冲突）:")
ok = []
for c in CANDIDATES:
    u = uuid.UUID(c)
    is_v4 = u.version == 4 and u.variant == uuid.RFC_4122
    conflict = c.upper() in assigned_gpt
    mark = "OK " if (is_v4 and not conflict) else "NG "
    print(f"  {mark}{c}  version={u.version} variant={str(u.variant).split('.')[-1]} "
          f"冲突={conflict}")
    if is_v4 and not conflict:
        ok.append(c)

if not ok:
    print("无合格候选")
    sys.exit(1)

CHOSEN_GPT = ok[0].upper()
print()
print(f"选定 GPT 类型 GUID: {CHOSEN_GPT}")
print(f"  版本位 = 4（随机生成，128 位随机中仅 122 位有效）")
print(f"  与权威表 {len(assigned_gpt)} 个已知 GUID 无冲突")

# ---------------------------------------------------------------- 输出常量供回填
print()
print("=== 回填用常量 ===")
print(f'#define STFS_MBR_TYPE_BYTE 0x{CHOSEN_MBR:02X}   /* {CHOSEN_MBR} */')
print(f'#define STFS_GPT_TYPE_GUID "{CHOSEN_GPT}"')
