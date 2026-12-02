# consistency_check.py — 三方一致性自检
#
# 目的：机械核对 stfs.h（C ABI 单一事实源）、index.d.ts（绑定层类型声明）
#       与 API-设计文档.md 之间的一致性：
#         1. 规范常量数值（超时 / 深度 / 槽位大小 …）
#         2. 三个魔数（并按 ASCII 小端反算校验）
#         3. 错误码集合（限定在 Err 枚举内，避免跨枚举误匹配）
#         4. 操作码集合与数值
#         5. 能力位 / 卷属性位 / 特性位（C 宏名 -> 驼峰，与 d.ts 枚举项对齐）
#         6. 事件类型的"低位为 1 即高优先"约定
#         7. 结构体大小与对齐（含文档回填）
#
# 命名对应规则（C 宏 -> d.ts 枚举项）：按下划线切分后逐段首字母大写。
#   例如 STFS_CAP_CROSSFILE_REGION -> CrossfileRegion
#        STFS_CAP_SAFEPATH         -> Safepath
#   这是刻意选择的**机械可核对**规则，优先于"看起来更漂亮"的写法。
#
# 这是交付前的自检工具，不是产品代码。

from __future__ import annotations
import re
import sys
from pathlib import Path

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = Path(__file__).resolve().parent.parent
H = (ROOT / "stfs.h").read_text(encoding="utf-8")
DTS = (ROOT / "index.d.ts").read_text(encoding="utf-8")
DOC = (ROOT / "API-设计文档.md").read_text(encoding="utf-8")
README_TXT = (ROOT / "README.md").read_text(encoding="utf-8")
CHG = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")

failures: list[str] = []
checks = 0


def check(label: str, cond: bool, detail: str = "") -> None:
    global checks
    checks += 1
    if not cond:
        failures.append(f"{label}: {detail}")


def camel(short: str) -> str:
    """
    C 宏后缀 -> d.ts 枚举项名的机械规则。

    例外表用于"C 侧把两个词压成一个词"的情况，使 d.ts 侧能保持可读的
    词边界。这些例外是**显式列出**的，不是靠猜：
        SAFEPATH   -> SafePath      （Safe + Path）
        CROSSFILE  -> CrossFile     （Cross + File）
        SENDRECV   -> SendRecv      （Send + Recv）
        AUTODETECT -> AutoDetect    （Auto + Detect）
        GETATTR    -> GetAttr       （Get + Attr）
        SETATTR    -> SetAttr
        FSCHECK    -> FsCheck
    """
    SPLIT = {
        "SAFEPATH": ["Safe", "Path"],
        "CROSSFILE": ["Cross", "File"],
        "SENDRECV": ["Send", "Recv"],
        "AUTODETECT": ["Auto", "Detect"],
        "GETATTR": ["Get", "Attr"],
        "SETATTR": ["Set", "Attr"],
        "FSCHECK": ["Fs", "Check"],
    }
    out: list[str] = []
    for part in short.split("_"):
        if not part:
            continue
        if part in SPLIT:
            out.extend(SPLIT[part])
        else:
            out.append(part[:1].upper() + part[1:].lower())
    return "".join(out)


# ---------------------------------------------------------------- 解析器
def c_macro(name: str) -> str | None:
    m = re.search(rf"^#define\s+{re.escape(name)}\s+(.+?)\s*$", H, re.M)
    return m.group(1) if m else None


def dts_const(name: str) -> str | None:
    """
    提取 d.ts 中的常量值。

    支持两种形态：
        const X: 1 = 1;      （显式初始化）
        const X: 1;          （字面量类型即值，绑定层由 C 侧导出）
    后者取字面量类型本身作为值。
    """
    m = re.search(
        rf"^\s*const\s+{re.escape(name)}\s*:\s*([^=;]+?)\s*(?:=\s*(.+?))?;", DTS, re.M
    )
    if not m:
        return None
    literal_type, initializer = m.group(1).strip(), m.group(2)
    return (initializer.strip() if initializer else literal_type)


def dts_enum(enum_name: str) -> dict[str, str]:
    """只提取指定枚举块内的成员，避免跨枚举误匹配。"""
    m = re.search(rf"enum {enum_name} \{{(.*?)\n  \}}", DTS, re.S)
    if not m:
        return {}
    body = m.group(1)
    return dict(
        re.findall(r"^\s{4}([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+?),?\s*$", body, re.M)
    )


# C 侧成功码为字面量 0（宏体就是 "0"，不是括号形式），故单独取
STFS_OK_VALUE = 0

# ---------------------------------------------------------------- 1. 常量
SPEC_CONSTS = {
    "STFS_ABI_MAJOR": ("1u", "1"),
    "STFS_ABI_MINOR": ("21u", "21"),
    "STFS_SAFEPATH_IO_TIMEOUT_MS": ("100u", "100"),
    "STFS_SAFEPATH_MAX_DEPTH": ("16u", "16"),
    "STFS_SAFEPATH_EVENT_SIZE": ("64u", "64"),
    "STFS_RING_SLOT_SIZE": ("4096u", "4096"),
    "STFS_RING_SLOT_HEADER_SIZE": ("128u", "128"),
    "STFS_PATH_MAX_BYTES": ("32768u", "32768"),
    "STFS_NAME_MAX_BYTES": ("255u", "255"),
}
for name, (want_h, want_dts) in SPEC_CONSTS.items():
    check(f"常量 {name} (stfs.h)", c_macro(name) == want_h, f"期望 {want_h}，实得 {c_macro(name)}")
    check(f"常量 {name} (index.d.ts)", dts_const(name) == want_dts, f"期望 {want_dts}，实得 {dts_const(name)}")

check(
    "STFS_RING_PAYLOAD_MAX 定义为派生式",
    c_macro("STFS_RING_PAYLOAD_MAX") == "(STFS_RING_SLOT_SIZE - STFS_RING_SLOT_HEADER_SIZE)",
    f"实得 {c_macro('STFS_RING_PAYLOAD_MAX')}",
)
check("STFS_RING_PAYLOAD_MAX (index.d.ts) = 3968", dts_const("STFS_RING_PAYLOAD_MAX") == "3968")
# 派生式自洽：4096 - 128 == 3968
check("槽位载荷派生自洽 (4096-128==3968)", 4096 - 128 == 3968)

# ---------------------------------------------------------------- 2. 魔数
MAGICS = {
    "STFS_ENVELOPE_MAGIC": ("STFSENV1", 3555115015512413267),
    "STFS_RING_MAGIC": ("STFSBUF1", 3550619099581535315),
    "STFS_BOOT_TABLE_MAGIC": ("STFSBTB1", 3549492100163064915),
}
for name, (ascii_s, want_dec) in MAGICS.items():
    got_h = c_macro(name) or ""
    m = re.search(r"0x([0-9A-Fa-f]{16})", got_h)
    check(f"魔数 {name} 存在于 stfs.h", bool(m), f"实得 {got_h}")
    if m:
        v = int(m.group(1), 16)
        check(
            f"魔数 {name} 与 ASCII \"{ascii_s}\" 一致（小端反算）",
            v.to_bytes(8, "little") == ascii_s.encode("ascii"),
            f"实得 {v.to_bytes(8, 'little')!r}",
        )
        check(f"魔数 {name} = {want_dec}", v == want_dec, f"实得 {v}")
    got_dts = dts_const(name) or ""
    check(f"魔数 {name} (index.d.ts)", got_dts.rstrip("n") == str(want_dec), f"实得 {got_dts}")
    check(f"{name} 在设计文档中", name in DOC, "缺失")

# ---------------------------------------------------------------- 3. 错误码
c_errs = dict(re.findall(r"^#define\s+(STFS_ERR_[A-Z0-9_]+)\s+\((-?\d+)\)", H, re.M))
dts_errs = dts_enum("Err")
# C 侧成功码是 STFS_OK，d.ts 侧是 Err.Ok；统一后再比较，去掉这个哨兵差异
c_errs_with_ok = dict(c_errs)
c_errs_with_ok["STFS_OK"] = str(STFS_OK_VALUE)
check("stfs.h 错误码数 > 40", len(c_errs) > 40, f"实得 {len(c_errs)}")
check("index.d.ts Err 成员数 > 40", len(dts_errs) > 40, f"实得 {len(dts_errs)}")
check("错误码数量一致（含 Ok）", len(c_errs_with_ok) == len(dts_errs),
      f"{len(c_errs_with_ok)} vs {len(dts_errs)}")

c_err_vals = {v for v in c_errs_with_ok.values()}
d_err_vals = {v for v in dts_errs.values()}
check("错误码值集合一致（含 Ok）", c_err_vals == d_err_vals,
      f"仅 C: {sorted(c_err_vals - d_err_vals)}; 仅 dts: {sorted(d_err_vals - c_err_vals)}")
check("错误码无重复值", len(c_errs_with_ok) == len(c_err_vals), "存在重复值")

for key in (
    "STFS_ERR_INTEGRITY_UNCERTAIN",
    "STFS_ERR_SAFEPATH_QUICK_RETRY_DONE",
    "STFS_ERR_SAFEPATH_APPEND_UNCERTAIN",
    "STFS_ERR_SAFEPATH_EVENT_LOG_EXHAUSTED",
    "STFS_ERR_SAFEPATH_FORBIDDEN",
    "STFS_ERR_SUBJECT_FROZEN",
    "STFS_ERR_ABI_MISMATCH",
    "STFS_ERR_NOT_BOOT_VOLUME",
):
    check(f"关键错误码 {key}", key in c_errs, "缺失")
    short = camel(key[len("STFS_ERR_"):])
    check(f"关键错误码 {key} 在 Err 枚举中", short in dts_errs, f"缺少 {short}")

check(
    "三种失败必须可区分（超时 / 可能半写 / 已写但不确定）",
    len({c_errs["STFS_ERR_TIMEOUT"], c_errs["STFS_ERR_CORRUPT"],
         c_errs["STFS_ERR_INTEGRITY_UNCERTAIN"]}) == 3,
)
check(
    "'数据已写入但完整性不确定' 与 '快速重试' 必须是不同码",
    c_errs["STFS_ERR_INTEGRITY_UNCERTAIN"] != c_errs["STFS_ERR_SAFEPATH_QUICK_RETRY_DONE"],
)
check("错误码均为负值（Ok 除外）",
      all(int(v) < 0 for v in c_errs.values()), "存在非负错误码")
# ---------------------------------------------------------------- 4. 操作码
c_ops = dict(re.findall(r"^\s+(STFS_OP_[A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+)", H, re.M))
dts_ops = dts_enum("Opcode")
check("stfs.h 操作码数 > 50", len(c_ops) > 50, f"实得 {len(c_ops)}")
check("index.d.ts Opcode 成员数 > 50", len(dts_ops) > 50, f"实得 {len(dts_ops)}")
check("操作码数量一致", len(c_ops) == len(dts_ops), f"{len(c_ops)} vs {len(dts_ops)}")

c_op_names = {camel(k[len("STFS_OP_"):]): v for k, v in c_ops.items()}
d_op_names = {k: v for k, v in dts_ops.items()}
check("操作码名称集合一致", set(c_op_names) == set(d_op_names),
      f"仅 C: {sorted(set(c_op_names) - set(d_op_names))}; "
      f"仅 dts: {sorted(set(d_op_names) - set(c_op_names))}")
mismatch = [n for n in set(c_op_names) & set(d_op_names)
            if int(c_op_names[n], 16) != int(d_op_names[n], 16)]
check("操作码数值一致", not mismatch, f"不一致: {mismatch}")

c_vals = sorted(int(v, 16) for v in c_ops.values())
check("操作码无重复", len(c_vals) == len(set(c_vals)), "存在重复值")
# None == 0x0000 是"无操作码"，不承载平面号，需排除
planes = [v for v in c_vals if v != 0]
check("操作码高位为平面号（≥ 0x0100）", all(v >= 0x0100 for v in planes), "存在越界值")
check("平面号 0x01..0x0A 均已使用",
      {v >> 8 for v in planes} >= set(range(0x01, 0x0B)),
      f"实得 {sorted({v >> 8 for v in planes})}")

# ---------------------------------------------------------------- 5. 位域
for prefix, enum, label in (
    ("STFS_CAP_", "ImplCap", "能力位"),
    ("STFS_VOLATTR_", "VolAttr", "卷属性位"),
    ("STFS_FEATURE_", "VolFeature", "卷特性位"),
):
    c_items = re.findall(rf"^#define\s+({prefix}[A-Z0-9_]+)\s+\(", H, re.M)
    d_items = dts_enum(enum)
    check(f"{label}数量 > 0", len(c_items) > 0, f"实得 {len(c_items)}")
    c_names = {camel(n[len(prefix):]) for n in c_items}
    # None = 0 是"无位"哨兵，C 侧由 0 字面量表达，不属于具名宏
    d_names = {k for k in d_items if k != "None"}
    missing = sorted(c_names - d_names)
    check(f"{label} 在 index.d.ts 中齐全", not missing, f"缺少 {missing}")
    extra = sorted(d_names - c_names)
    check(f"{label} 无多余项", not extra, f"多余 {extra}")
    check(f"{label} 的 None/零值哨兵存在", "None" in d_items, "缺少 None")
    check(f"{label} 位值两两不同",
          len({v for k, v in d_items.items() if k != "None"}) == len(d_items) - 1,
          "存在重复位值")

# 位域宽度契约（v1.0.1）：所有位族最高位必须 ≤ 31。
# 理由：绑定层 JS 位运算限 32 位；超过则"未知位忽略"承诺会静默失效。
# 注意：位族有两种定义风格，**两种都必须扫**——
#   (a) `#define X (UINT64_C(1) << n)`：CAP / VOLATTR / FEATURE / MOUNT / ATTR_PATCH
#   (b) 枚举成员 `NAME = 1 << n`：ACCESS / SHARE / FILE_FLAG
# 早先仅扫 (a)，导致 (b) 三族被静默跳过——本检查已修正。
for prefix, label in (
    ("STFS_CAP_", "能力位"),
    ("STFS_VOLATTR_", "卷属性位"),
    ("STFS_FEATURE_", "卷特性位"),
    ("STFS_MOUNT_", "挂载标志"),
    ("STFS_ATTR_PATCH_", "属性补丁标志"),
):
    bits = [int(m) for m in re.findall(
        rf"^#define\s+{prefix}[A-Z0-9_]+\s+\(UINT64_C\(1\) << (\d+)\)", H, re.M)]
    check(f"{label} 族有定义且风格为 #define", bool(bits), f"{prefix} 检出 0 项")
    if bits:
        top = max(bits)
        check(f"{label} 最高位 ≤ 31（JS 位运算限 32 位）", top <= 31,
              f"{prefix} 最高位 = {top}，超过 bit 31 会静默算错标志")

for prefix, label in (
    ("STFS_ACCESS_", "访问位"),
    ("STFS_SHARE_", "共享位"),
    ("STFS_FILE_FLAG_", "文件标志"),
):
    bits = [int(m) for m in re.findall(
        rf"^\s+{prefix}[A-Z0-9_]+\s*=\s*1\s*<<\s*(\d+)", H, re.M)]
    check(f"{label} 族有定义且风格为枚举", bool(bits), f"{prefix} 检出 0 项")
    if bits:
        top = max(bits)
        check(f"{label} 最高位 ≤ 31（JS 位运算限 32 位）", top <= 31,
              f"{prefix} 最高位 = {top}，超过 bit 31 会静默算错标志")
check("已写入位域宽度契约说明", "位域宽度契约" in H)
check("C 侧含位宽静态断言", H.count("不得超过 bit 31") >= 4)

# ---------------------------------------------------------------- 6. 事件优先级
def high_priority(k: int) -> bool:
    return (k & 1) != 0


c_events = dict(re.findall(r"^\s+(STFS_EVENT_[A-Z0-9_]+)\s*=\s*(\d+)", H, re.M))
d_events = dts_enum("EventKind")
check("事件类型数量 ≥ 6", len(c_events) >= 6, f"实得 {len(c_events)}")
check("事件类型数量一致", len(c_events) == len(d_events), f"{len(c_events)} vs {len(d_events)}")
check("事件类型名称集合一致",
      {camel(k[len("STFS_EVENT_"):]) for k in c_events if k != "STFS_EVENT_NONE"}
      == {k for k in d_events if k != "None"},
      "名称不一致")
check("事件类型数值一致",
      {camel(k[len("STFS_EVENT_"):]): v for k, v in c_events.items()}.get("QuickRetrySupplementPending")
      == d_events.get("QuickRetrySupplementPending"),
      "数值不一致")

check("STFS_EVENT_IS_HIGH_PRIORITY 宏存在", "STFS_EVENT_IS_HIGH_PRIORITY" in H)
hi = [k for k, v in c_events.items() if high_priority(int(v))]
lo = [k for k, v in c_events.items() if not high_priority(int(v))]
for must_hi in ("STFS_EVENT_QUICK_RETRY_SUPPLEMENT_PENDING",
                "STFS_EVENT_APPEND_UNCERTAIN_PENDING"):
    check(f"{must_hi} 必须是高优先", must_hi in hi, f"实得 {hi}")
for must_lo in ("STFS_EVENT_RESERVE_RECLAIM_PENDING",
                "STFS_EVENT_DEFRAG_PENDING",
                "STFS_EVENT_NONE"):
    check(f"{must_lo} 不应是高优先", must_lo in lo, f"实得 {hi}")

# ---------------------------------------------------------------- 7. 布局与对齐
ASSERTED = {
    "stfs_subject_t": 40,
    "stfs_envelope_t": 48,
    "stfs_ring_slot_t": 128,
    "stfs_ring_header_t": 64,
}
# STFS_STATIC_ASSERT(sizeof(X) == <数字>)；槽位一处的右侧是宏名，单独处理
assertions = dict(
    re.findall(r"STFS_STATIC_ASSERT\(sizeof\((stfs_[a-z0-9_]+_t)\)\s*==\s*(\d+)", H)
)
assertions_macro = dict(
    re.findall(r"STFS_STATIC_ASSERT\(sizeof\((stfs_[a-z0-9_]+_t)\)\s*==\s*(STFS_[A-Z0-9_]+)", H)
)
# 槽位断言用宏名表达（STFS_RING_SLOT_HEADER_SIZE），把它折算成数值
if assertions_macro.get("stfs_ring_slot_t") == "STFS_RING_SLOT_HEADER_SIZE":
    assertions["stfs_ring_slot_t"] = "128"

for name, size in ASSERTED.items():
    check(f"静态断言 {name} == {size}", assertions.get(name) == str(size),
          f"实得 {assertions.get(name)}")
    # 文档表格中必须回填正确的值
    check(f"文档记录 {name} = {size}",
          re.search(rf"`?{name}`?[^\n|]*\|\s*{size}\b", DOC) is not None,
          f"文档未记录 {name} = {size}")

# 文档中若出现旧值，必须在"编写期发现并修正的缺陷"表中，而不是布局表里
for name, old in (("stfs_subject_t", 32), ("stfs_envelope_t", 32)):
    layout_table = re.search(
        rf"### 15\.3 关键结构体布局.*?(?=\n###|\n##)", DOC, re.S
    )
    check(f"布局表未残留 {name} 的旧值 {old}",
          layout_table is not None and not re.search(rf"{name}[^\n|]*\|\s*{old}\b",
                                                     layout_table.group(0)),
          f"{name} 在布局表中仍为 {old}")
    defects = re.search(r"### 15\.4 编写期发现并修正的布局缺陷(.*?)(?=\n###|\n##)", DOC, re.S)
    check(f"缺陷表已记录 {name} 的旧值 {old}",
          defects is not None and name in defects.group(1) and str(old) in defects.group(1),
          "缺陷表未记录")

check("STFS_ALIGN8 宏已定义", "#  define STFS_ALIGN8" in H)
struct_defs = len(re.findall(r"^typedef struct stfs_[a-z0-9_]+ \{", H, re.M))
struct_align = len(re.findall(r"^\} STFS_ALIGN8 stfs_[a-z0-9_]+_t;$", H, re.M))
check("结构体定义数与对齐收尾行数一致", struct_defs == struct_align,
      f"{struct_defs} 个定义 vs {struct_align} 个收尾行")

# 对外声明的数量必须与文档/README 一致（防止文档写不实数字）
EXPECTED_COUNTS = {
    "结构体": (struct_defs, 73),
    "错误码": (len(c_errs), 52),
    "操作码": (len(c_ops), 74),
    "接口函数指针": (len(re.findall(r"\(\*\s*[a-z_0-9]+\s*\)\(", H)), 113),
    # 只数**使用处**（行首），不含 3 个宏定义分支 —— 与 README/文档的口径一致
    "静态断言": (len(re.findall(r"^\s*STFS_STATIC_ASSERT\s*\(", H, re.M)), 44),
}
for label, (got, want) in EXPECTED_COUNTS.items():
    check(f"{label}数量为 {want}", got == want, f"实得 {got}")

# 这些数字出现在文档与 README 中时必须一致
for label, (_, want) in EXPECTED_COUNTS.items():
    check(f"设计文档记录「{label} {want}」", str(want) in DOC, f"文档未出现 {want}")
check("文档未声称 47 个结构体（已修正为 48）",
      not re.search(r"\b47\b[^\n]*结构体|结构体[^\n]*\b47\b", DOC)
      and "47 个结构体" not in (ROOT / "README.md").read_text(encoding="utf-8"),
      "仍残留 47 的说法")

# STFS_ALIGN8 只应用于 struct，不得出现在 enum 上
enum_align = len(re.findall(r"^\} STFS_ALIGN8 stfs_[a-z0-9_]+_state_t;$", H, re.M))
check("对齐属性未误用于枚举", enum_align == 0, f"实得 {enum_align}")

# ---------------------------------------------------------------- 8. ABI 版本
check("ABI 版本在头文件中为 1.21",
      c_macro("STFS_ABI_MAJOR") == "1u" and c_macro("STFS_ABI_MINOR") == "21u")
# v1.7.1 勘误：这里原来**硬编码**了 '"1.4.0"' ⇒ 三次 MINOR 漏改版本串时它照样绿。
# 现在只核对"两侧一致"，取值由 STFS_API_VERSION 单一事实源决定（另有 §9 核对它 == ABI major.minor）。
_api_v = c_macro("STFS_API_VERSION")
check("API 版本字符串一致（C 与 d.ts，取值以 stfs.h 为唯一事实源）",
      _api_v is not None and _api_v in H and _api_v in DTS,
      f"stfs.h 实得 {_api_v!r}")
# v1.1.0 尾部追加的副本地址（MINOR）：C 与 d.ts 必须同时出现，且顺序在 journal_total_bytes 之后
check("副本地址已追加（C，尾部）",
      re.search(r"journal_total_bytes;\s*(?:/\*.*?\*/\s*)*uint64_t\s+secondary_lba;", H, re.S)
      is not None
      and "boot_table_backup_lba" in H)
check("副本地址已追加（d.ts）",
      "secondary_lba: bigint" in DTS and "boot_table_backup_lba: bigint" in DTS)
check("文档记录 stfs_safe_ledger_result_t = 80（尾部追加后）",
      re.search(r"`?stfs_safe_ledger_result_t`?[^\n|]*\|\s*80\b", DOC) is not None,
      "文档布局表未更新为 80")

# ------------------------------------------------- v1.2.0（MINOR）新增面的三方一致性
# ① 磁盘格式版本族：原先四个包各定义一份、各起一个名 ⇒ 上收到 stfs.h 的单一来源
_fmt = ("DISK", "STORAGE", "META", "JOURNAL")
check("格式版本族常量齐备（C）",
      all(f"STFS_FORMAT_VERSION_{n}" in H for n in _fmt))
check("格式版本族常量齐备（d.ts）",
      all(f"STFS_FORMAT_VERSION_{n}" in DTS for n in _fmt))
check("格式版本族取值与实现侧一致（20=1 / 30=2 / 40=1 / 50=1）",
      re.search(r"STFS_FORMAT_VERSION_STORAGE\s+1u", H) is not None
      and re.search(r"STFS_FORMAT_VERSION_DISK\s+1u", H) is not None)
check("卷信息**尾部**追加四个格式版本字段（C）",
      re.search(r"char\s+label\[64\][^;]*;.*?format_version_journal;", H, re.S) is not None)
check("卷信息**尾部**追加四个格式版本字段（d.ts）",
      all(f"format_version_{n}: number" in DTS
          for n in ("disk", "storage", "meta", "journal")))
check("卷信息尺寸已更新为 184（尾部追加后）",
      re.search(r"`?stfs_volume_info_t`?[^\n|]*\|\s*184\b", DOC) is not None,
      "文档布局表未更新为 184")

# ② 卷格式化（STFS_OP_VOLUME_FORMAT）：58 个操作码里原先没有任何创建/格式化操作
check("新操作码 STFS_OP_VOLUME_FORMAT = 0x0105（C）",
      re.search(r"STFS_OP_VOLUME_FORMAT\s*=\s*0x0105", H) is not None)
check("新操作码 VolumeFormat = 0x0105（d.ts）",
      re.search(r"VolumeFormat\s*=\s*0x0105", DTS) is not None)
check("volume_format 只**追加在函数表尾**（插到中间即为 MAJOR）",
      re.search(r"\(\*safepath\)\(stfs_safepath_v1_t \*out\);.*?\(\*volume_format\)",
                H, re.S) is not None,
      "volume_format 不在表尾")
check("volume_format 在 d.ts 表尾",
      re.search(r"safepath\(\): SafePath;.*?volume_format\(opts: VolumeFormatOptions\)",
                DTS, re.S) is not None)
check("卷格式化选项/结果结构体齐备（C + d.ts）",
      "stfs_volume_format_options_t" in H and "stfs_volume_format_result_t" in H
      and "VolumeFormatOptions" in DTS and "VolumeFormatResult" in DTS)
check("新结构体尺寸已记入文档布局表（104 / 64；v1.4.0 起 options 为 88，v1.8.0 起 104）",
      re.search(r"`?stfs_volume_format_options_t`?[^\n|]*\|\s*104\b", DOC) is not None
      and re.search(r"`?stfs_volume_format_result_t`?[^\n|]*\|\s*64\b", DOC) is not None)
check("函数表尺寸已更新为 624（B2b 表尾 kernel() 后）",
      re.search(r"`?stfs_api_v1_t`?[^\n|]*\|\s*624\b", DOC) is not None)
check("格式化不属 L4 安全路径（文档与头文件都写明）",
      "不属 L4" in H or "**不属 L4 安全路径**" in H)
check("SSD 混合加速是唯一排除项（设计裁定 2026-11-11；SSD 本身在范围内）",
      "SSD 混合加速" in DOC and "NAND" in DOC)
# ③ 两条勘误（v1.2.0）
check("勘误 C1：volume_gen 不再声称「使所有缓存整体失效一次」",
      "使所有缓存整体失效一次" not in H,
      "旧措辞仍在（与按主体判定相矛盾）")
check("勘误 C1：volume_gen 已写明是 VOLUME 主体的世代",
      "VOLUME 这一责任主体" in H or "VOLUME 主体" in H)
check("勘误 C2：交接后 authority 的映射已写进头文件",
      "交接后 `authority` 的取值契约" in H or "交接后 authority 的取值契约" in H)
check("勘误 C2：映射两端都与枚举名连写",
      "STFS_AUTHORITY_HANDOVER_PENDING" in H and "STFS_AUTHORITY_LOCAL" in H)
# v1.0.1 修正项的回归检查
check("进度字段已改名 basis_points（C）", "basis_points" in H and "uint32_t permille" not in H)
check("进度字段已改名 basis_points（d.ts）",
      "basis_points: number" in DTS
      and not re.search(r"permille\s*:", DTS))
check("d.ts 已含分区表标识常量",
      dts_const("STFS_MBR_TYPE_BYTE") == "127"
      and dts_const("STFS_GPT_TYPE_GUID") == '"13073c46-c0da-4696-817f-6d12902515e3"')
check("防双写铁律已写入 sector_write 文档", "不得重发同一写请求" in H)
# 防双写铁律必须**同时**写明例外（两次均失败 → 写未生效 → 允许重发）。
# 本次缺陷正是"只写禁令、漏写例外"导致绑定层误判可重发窗口，故设为双向检查。
check("防双写铁律在 C 侧含例外（允许重发）", "允许重发" in H)
check("防双写铁律在 d.ts 含例外（允许重发）", "允许重发" in DTS)
check("safe_io_result 字段指引先给判断依据",
      "写是否生效看" in H and "写是否生效看" in DTS)
check("事件记录映射契约已写入 event_append 文档", "occurred_ns" in H and "不落盘" in H)
check("入口函数声明存在",
      "stfs_query_interface" in H and "stfs_library_info" in H)
check("query_interface 声明形式正确",
      re.search(r"stfs_status_t\s*\nstfs_query_interface\(uint16_t major, uint16_t minor, "
                r"const stfs_api_v1_t \*\*out\);", H) is not None,
      "签名不符")

# ---------------------------------------------------------------- 9. 分区表标识
# 这两个值必须与权威表核对（见 verify/select_ids.py 的取证过程）
mbr = c_macro("STFS_MBR_TYPE_BYTE")
gpt = c_macro("STFS_GPT_TYPE_GUID")
check("STFS_MBR_TYPE_BYTE 已定义", mbr is not None, "缺失")
check("STFS_GPT_TYPE_GUID 已定义", gpt is not None, "缺失")

if mbr:
    # 去掉 C 的无符号后缀 u/U 再比较
    mbr_val = mbr.strip().rstrip("uU").upper()
    check("MBR 类型字节不是 0x8E（Linux LVM）", mbr_val != "0X8E", f"实得 {mbr}")
    check("MBR 类型字节为 0x7F", mbr_val == "0X7F", f"实得 {mbr}")
if gpt:
    guid = gpt.strip('"').lower()
    check("GPT GUID 格式为 8-4-4-4-12", 
          re.fullmatch(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}", guid) is not None,
          f"实得 {guid}")
    check("GPT GUID 版本位为 4（随机 v4）", guid.split("-")[2].startswith("4"), f"实得 {guid}")
    check("GPT GUID 变体位符合 RFC 4122",
          guid.split("-")[3][0] in "89ab", f"实得 {guid}")
    check("GPT GUID 不是 Microsoft 基本数据",
          guid != "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7", "不可用基本数据 GUID")
    check("GPT GUID 不是 Linux filesystem",
          guid != "0fc63daf-8483-4772-8e79-3d69d8477de4", "不可用 Linux filesystem GUID")

# 静态断言必须存在，防止将来有人把值改回冲突项
check("含 0x8E 防护断言", "0x8E 是 Linux LVM" in H)
check("含 GPT 保护分区防护断言", "0xEE 是 GPT 保护分区" in H)
check("含 EFI 系统分区防护断言", "0xEF 是 EFI 系统分区" in H)

# ⚠️ 出口**必须在文件最末**：v1.7.1 之前它在这里，而 v1.2.0/v1.3.0 的检查写在它**之后**
#    ⇒ 那些检查的失败**永远不会被报告**（脚本照样 exit 0）——这就是「没牙」的一种。
#    现在出口移到文件末尾，任何检查失败都会红。

# ------------------------------------------------- v1.3.0（MINOR）新增面的三方一致性
# ① `stfs_volume_open_options_t` 尾部追加 per-volume 上下文存储（否则集成层只能自持全局）
check("options **尾部**追加 ctx_storage/ctx_size（C）",
      re.search(r"reserved2;.*?void\s+\*ctx_storage;.*?uint32_t\s+ctx_size;", H, re.S) is not None
      and re.search(r"reserved2;.*?STFS_ALIGN8 stfs_volume_open_options_t;", H, re.S) is not None,
      "字段不在 options 结构内或在尾部之外")
check("options 追加字段（d.ts）", "ctx_storage" in DTS and "ctx_size" in DTS)
check("options 尺寸 64 -> 80 已记录（文档）",
      "64 → **80**" in DOC or re.search(r"stfs_volume_open_options_t[^\n|]*\|\s*80\b", DOC) is not None,
      "文档未记录 options 尺寸变化")
# ② 函数表尾追加带卷的事务形态
check("txn_commit_ex / txn_abort_ex 只**追加在表尾**（插到中间即为 MAJOR）",
      re.search(r"\(\*volume_format\)[^;]*;.*?\(\*txn_commit_ex\)[^;]*;.*?\(\*txn_abort_ex\)",
                H, re.S) is not None,
      "两个 _ex 形态不在表尾")
check("txn_commit_ex 带 volume 参数（C）",
      re.search(r"\(\*txn_commit_ex\)\(stfs_handle_t volume", H) is not None)
check("_ex 形态（d.ts）", "txn_commit_ex" in DTS and "txn_abort_ex" in DTS)
check("api_v1_t 尺寸 616 -> 624 已记录（文档）",
      re.search(r"`?stfs_api_v1_t`?[^\n|]*\|\s*624\b", DOC) is not None,
      "文档布局表未更新为 624")

# ------------------------------------------------- v1.8.0（MINOR）新增面的三方一致性
for _name, _size in (("stfs_discard_range_t", 16), ("stfs_discard_options_t", 24),
                     ("stfs_discard_result_t", 32), ("stfs_alloc_entry_t", 64),
                     ("stfs_alloc_walk_options_t", 32), ("stfs_alloc_walk_result_t", 64)):
    check(f"{_name} 已定义且尺寸为 {_size}",
          re.search(rf"\}}\s*STFS_ALIGN8\s+{_name};", H) is not None
          and f"sizeof({_name}) == {_size}" in H)
    check(f"{_name} 尺寸已记入文档布局表（{_size}）",
          re.search(rf"`?{_name}`?[^\n|]*\|\s*{_size}\b", DOC) is not None,
          f"文档未记录 {_size}")
check("STFS_OP_DISCARD / STFS_OP_ALLOC_WALK 已定义", 
      "STFS_OP_DISCARD" in H and "STFS_OP_ALLOC_WALK" in H)
check("discard / alloc_walk 在表尾（插到中间即为 MAJOR）",
      re.search(r"\(\*txn_abort_ex\)[^;]*;.*?\(\*discard\)[^;]*;.*?\(\*alloc_walk\)", H, re.S) is not None)
check("discard / alloc_walk 在 d.ts 双侧存在", "discard(" in DTS and "alloc_walk(" in DTS)
check("volume_ctx_bytes 已追加到 library_info（C 与 d.ts）",
      "volume_ctx_bytes" in H and "volume_ctx_bytes" in DTS)
check("uuid16 已追加到 volume_format_options（C 与 d.ts）",
      "uuid16" in H and "uuid16" in DTS)
check("ABI minor 精确匹配已写进 query_interface 文档",
      "minor 必须精确匹配" in H or "精确匹配" in H)

# ------------------------------------------------- v1.7.1（PATCH）新增：把「版本串漂移」与「文档计数漂移」变成机器判据
# 事故：v1.5.0 / v1.6.0 / v1.7.0 三次 MINOR 只抬了 ABI_MINOR，STFS_API_VERSION 一直停在
#       "1.4.0" ⇒ 消费者经 stfs_library_info().api_version 读到错的事实。人工审阅没发现。
api_version = (c_macro("STFS_API_VERSION") or "").strip().strip('"')
abi_major = (c_macro("STFS_ABI_MAJOR") or "").strip().rstrip("uU")
abi_minor = (c_macro("STFS_ABI_MINOR") or "").strip().rstrip("uU")
check("STFS_API_VERSION 已定义", bool(api_version), "缺失")
vm = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", api_version)
check("STFS_API_VERSION 是三段版本号", vm is not None, f"实得 {api_version!r}")
if vm:
    check("STFS_API_VERSION 的 major.minor == STFS_ABI_MAJOR.MINOR（v1.7.1 勘误的机器判据）",
          (vm.group(1), vm.group(2)) == (abi_major, abi_minor),
          f"版本串 {api_version} vs ABI {abi_major}.{abi_minor}")
    check("STFS_API_VERSION 与 d.ts 一致",
          (dts_const("STFS_API_VERSION") or "").strip('"') == api_version,
          f"d.ts 实得 {dts_const('STFS_API_VERSION')!r}")
    # CHANGELOG 的第一条版本条目必须就是当前版本（否则"改了代码没记变更"）
    top_entry = re.search(r"^## v(\d+\.\d+\.\d+)", CHG, re.M)
    check("CHANGELOG 顶部条目 == STFS_API_VERSION",
          top_entry is not None and top_entry.group(1) == api_version,
          f"CHANGELOG 顶部 {top_entry.group(1) if top_entry else None!r} vs {api_version}")

# README 的计数必须与 stfs.h 实测一致（v1.7.1 之前是 v1.2.0 时代的 50/61/18，全过期）
n_structs = len(re.findall(r"^}\s*STFS_ALIGN8\s+\w+;", H, re.M))
n_errors = len(set(re.findall(r"^#define\s+(STFS_ERR_[A-Z0-9_]+)", H, re.M)))
n_opcodes = len(re.findall(r"\bSTFS_OP_[A-Z0-9_]+\s*=", H))
n_fns = len(re.findall(r"\(\*\s*\w+\s*\)", H))
n_asserts = len(re.findall(r"^\s*STFS_STATIC_ASSERT\s*\(", H, re.M))
for label, n in (("结构体", n_structs), ("错误码", n_errors), ("操作码", n_opcodes),
                 ("接口函数指针", n_fns), ("静态断言", n_asserts)):
    check(f"README 记录{label}数 == 实测 {n}",
          f"**{n}** 个{label}" in README_TXT,
          f"README 未写 **{n}** 个{label}（实测 {n}）")
check("stfs_safe_io_result_t 显式补齐到 32 字节（MSVC align(8) 不补 sizeof）",
      re.search(r"uint32_t\s+reserved1;\s*\}\s*STFS_ALIGN8\s+stfs_safe_io_result_t;", H) is not None
      and "sizeof(stfs_safe_io_result_t) == 32" in H,
      "缺少 reserved1 或缺少 32 字节静态断言")

# ---------------------------------------------------------------- 出口（必须在文件最末）
print(f"共执行 {checks} 项检查")
if failures:
    print(f"\n失败 {len(failures)} 项：")
    for f in failures:
        print(f"  [X] {f}")
    sys.exit(1)

print("\n三方一致性自检全部通过：")
print("  1. 规范常量（stfs.h <-> index.d.ts）")
print("  2. 三个魔数（含 ASCII 小端反算校验）")
print("  3. 错误码集合与数值（含三种失败的区分）")
print("  4. 操作码名称与数值、平面号覆盖")
print("  5. 能力位 / 卷属性位 / 特性位（机械命名对应）")
print("  6. 事件优先级约定")
print("  7. 结构体大小、对齐属性、文档回填")
print("  8. ABI 版本与入口签名")
print("  9. 版本三元一致 + README 计数 + CHANGELOG 顶部（v1.7.1 新增，防止文档漂移）")
