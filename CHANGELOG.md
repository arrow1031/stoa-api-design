# 变更记录

## v1.21.1（PATCH · 2026-11-12）— 内核档补 C99 极限值宏（T20 第 13 轮实测）

**性质**：只在 `__KERNEL__` 档补宏定义，**零布局变更** ⇒ PATCH（ABI 仍 1.21）。

`stfs.h` 的 `__KERNEL__` 档取 `<linux/types.h>`（它给 uintN_t/size_t），但**不给** C99 的极限值宏
（内核用自己的 `U64_MAX` 一族）。而本头用 `UINT64_MAX` 做哨兵（`STFS_CLUSTER_NONE`），于是内核档停在：
```
stfs.h:287: error: UINT64_MAX undeclared here (not in a function)
```
⇒ 补 `UINT64_MAX` / `UINT32_MAX` / `INT64_MAX` / `INT32_MAX` / `SIZE_MAX` 五个（只补本头实际用到的）。
与 v1.19.1 补 `UINT64_C` 一族是同一类问题：**内核的类型模型与 libc 不同，缺的宏要自己补**。

**验证**：`consistency_check.py` 219 项、GCC `verify_layout`/`verify_align` 全绿；内核档由 T20 验（该错误已消失）。
## v1.21.0（MINOR · 2026-11-12）— 内核子表追加 `smart_poll`（裁定 2 的接线口）

**性质**：子表尾追加成员 ⇒ **MINOR（ABI 1.20 → 1.21）**。`stfs_kernel_v1_t` 224 → **232**。

**只有两参**（`handle` + `out`），**没有 policy**：
- 驱动永远传 NULL（实测 `stfs_win.c:2355`），而 30 的 `stfs_st_smart_policy_t` 一旦进契约，
  就又有一个 30 类型变成 ABI —— 正是这张表存在的意义要避免的；
- `handle` 是 40 上下文里的 `stfs_handle_t storage_handle`（不透明 typedef，不是 `void *`）；
- `out` 是 **API 自己的** `stfs_device_health_t`（`30/storage.h:990` 本来就是它）⇒ **零新类型**。
- 将来真需要 policy ⇒ 加 `smart_poll_ex`（只增不减）。

**为什么必须进表**：裁定 2（SMART 是**一期门槛**，原话第七节「协同磁盘本身的机制去落实」）要求
驱动**周期性**采样；留直连就意味着驱动要 include 30 的头，与「驱动零包内头」直接冲突。

**验证**：`consistency_check.py` 219 项、GCC/MSVC、C++17 双编、`tsc --strict` 全绿。

## v1.20.0（MINOR · 2026-11-12）— 两个「会骗人的接口」修掉 + 租约专用错误码

**性质**：内核子表成员**返回类型变更** + 错误码追加 ⇒ **MINOR（ABI 1.19 → 1.20）**。

## 一、`slots_attach` 返回 `void *` → `void`

40 的 `stfs_meta_slots_attach` 本来就返回 `void`，表里写成 `void *` 只能让适配器 `return NULL`。
那是一个**没有语义的返回值**，而：
```c
if (kernel->slots_attach(...) == NULL) { /* 永远失败 */ }
if (kernel->slots_attach(...) != NULL) { /* 永远成功 —— 更坏 */ }
```
**没有任何编译期判据会红**。这与 `bytes_flushed` 恒 0 是同一族（会骗人的接口）。
改成 `void` 后，误用变成**编译错误**，而不是运行期的静默错判。
`sizeof(stfs_kernel_v1_t)` 不变（224）。

## 二、新增 `STFS_ERR_VOLUME_LEASED (-135)`

不复用 `STFS_ERR_ALREADY_MOUNTED`：后者的语义是"**本实例**已经挂载了"（上层处置：幂等/报错即可），
而租约冲突意味着**另一台机器/另一个实例正在写**（正确处置：提示用户或降级只读）。
两者混用会让上层做出**相反的动作**（重试 vs 退让）。

对应 40 的盘上 owner 租约（裁定 8-L2）：卷头 `stfs_meta_lease_block_t`（56 B，独立扇区——
**不能**放扩展记录扇区尾部，因为每次提交会 `memset` 掉）、CAS = 读→判定→epoch+1 写→**回读确认**、
读写挂载在建表之前取租约、**只读挂载完全不碰租约**。

## 三、判据

- 40 侧：`2796 项检查 / 0 失败`；**负对照（去掉 CAS）⇒ 2 项失败**（`第二个写者必须拿 ALREADY_MOUNTED（实际 0）`，
  即"双写者同时写"的原形）；
- `consistency_check.py` 219 项、MSVC/GCC 双工具链、C++17 双编、`tsc --strict` 全绿。

## v1.19.1（PATCH · 2026-11-12）— `stfs.h` 加 `__KERNEL__` 基础类型分派（T20 真编译逼出来的）

**性质**：只改"基础类型从哪来"，**零布局变更** ⇒ PATCH（ABI 仍 1.19）。

**T20 不再是预检了**：WSL 装 `linux-headers-generic`（`/usr/src/linux-headers-6.8.0-149-generic`，
**有 Makefile + scripts**）后，内核模块可以**真编**。之前「WSL 编不了内核模块（exit 2）」的结论
是**没装包**，不是环境不允许 —— 已作废。

**真编译暴露的两个红点（都是"读头猜不出来"的）**：

1. `-nostdinc` 且 Ubuntu 的头树**不补** `-isystem $(CC -print-file-name=include)`
   ⇒ `stfs.h` 的 `#include <stddef.h>` 直接 `fatal error: stddef.h: No such file`。
   修在内核构建胶水（`linux-driver/Makefile`）—— 这两个是 freestanding 头，编译器自带、不拉 libc。
2. 补回之后暴露更硬的一条：内核 `<linux/types.h>` 把 `int64_t` 定义成 `s64`(=long long)，
   gcc `<stdint.h>` 定义成 `long` ⇒ `conflicting types for 'int64_t'`。
   **这不是写法问题，是内核与 libc 的类型模型不同**，没有第三种解法。

**改动**：`stfs.h` 的包含块从"两行无条件"变成**一处分派点、两档**：
- `__KERNEL__` ⇒ `<linux/types.h>`（它同时给出 `uintN_t`/`intN_t`/`size_t`，见该头 61/113 行）；
- 其余（用户态 / UEFI / Windows）⇒ `<stddef.h>` + `<stdint.h>`（**逐字不变**）。

**为什么可以接受在 ABI 头里出现 `__KERNEL__`**：它**不改任何布局**，只决定
`uint32_t` 这类名字从哪来；而"为内核加 `-include` 垫片"等于给每个内核消费者
制造第二个实现点（谁忘了加谁编不过，且报错位置在别处）。三档都必须能编译，布局断言在每档都跑。

**验证**：用户态 gcc/g++ 双编、`verify_layout`/`verify_align`（GCC + MSVC）、`tsc --strict`、
`consistency_check.py` 219 项全绿（`__KERNEL__` 分支不影响这些路径）。
内核档：T20 真编译继续推进（错误数从 7 递减），逐轮证据在 `03-交接记录-drv-linux.md`。

## v1.19.0（MINOR · 2026-11-11）— 批次 B2b 收尾：日志 6/6 收齐（补 `head_init` 漏项 + `attach_storage_ex`）

**性质**：子表尾追加成员 + 伴生头追加类型 ⇒ **MINOR（ABI 1.18 → 1.19）**。

## 一、先补一个**漏项**：`journal_head_init` 从来没进过表

§13.2 的 5 个日志站点里，`stfs_journal_head_init` 是「全新卷首挂」那条路径用的；
它**不需要日志上下文**（只吃一段字节 + `stfs_journal_head_init_options_t`），
所以既不需要 `_ex` 形态、也不该被 `_ex` 那批顺手带过 —— 结果两边都没人加，
而 CHANGELOG v1.17.0/v1.18.0 一路写着「日志 4/5、5/5」。**那是文案在骗人。**
本版补上 `journal_head_init(head, head_bytes, init)`（布局镜像类型 v1.16.0 就在了，只差这一行）。

## 二、`journal_attach_storage_ex` + 30 的配置 POD

- 新增 `journal_attach_storage_ex(jctx_mem, jctx_bytes, st_cfg)`；
- 伴生头新增 `stfs_kernel_st_config_t`（30 的**可配子集**，不是 `stfs_st_context_t` 的镜像）、
  `stfs_kernel_st_host_fns_t`、`stfs_kernel_st_smart_attr_t`（后两者是**布局镜像**）。

**为什么吃配置而不是上下文**：`stfs_st_context_t` 把**调用方配置**（safe / flags / scratch /
geometry / host）与 **open 填充**（magic / cluster_count / capacity_bytes / commit_seq / …）
混在同一个结构里。整体搬进内核 = 把 30 的完整布局变成内核契约（正是这份伴生头要避免的）。
故只抄"调用方必须给"的那部分 —— 这也意味着 `stfs_kernel_st_config_t` 与
`stfs_st_context_t` **尺寸本来就不同**，判据是"逐字段赋值兼容"而不是 `SAME_SIZE`
（硬凑相同才是骗人）。

**唯一一处非「符号直连」**：`cfg → stfs_st_context_t` 的展开在 05 装配层的适配器里，
只有一处实现点。为什么不在 30 里加 `st_context_init`：那会往已冻结的 30 公开面加新入口 +
新测试，而展开逻辑本来就只有装配层有资格写（它同时看得见 30 与内核两侧的类型）。

## 三、顺带发现两个**判据形同虚设**的问题（都修了）

1. **`test_kernel_types.c` 从来没被任何构建跑过**。它一直只"存在于仓库里"，
   05 的 `SPEC.tests` 里没有它 ⇒ 那些"抄写头过期就红"的静态断言**一次都没执行过**，
   而 CHANGELOG v1.15.0/v1.16.0/v1.18.0 与 PROGRESS 都拿它当防漂移判据。
   **判据存在但没人跑，比没有判据更坏**：它让人以为有。已接入 `05/build.py` 的 `tests`
   （多文件链成单可执行 ⇒ 本 TU 不能自带 `main`，否则 `duplicate symbol: main`）。
2. **只比 `sizeof`/`offsetof` 会漏掉「被尾部填充吃掉」的漂移**。实测负对照：把
   `smart_attr.raw` 从 `u64` 改成 `u32` ⇒ 结构仍是 16 字节、`raw` 仍在偏移 8，
   两条判据**全绿**，而语义已从"低 48 位原值"变成"低 32 位截断"。
   新增 `SAME_FIELD_SIZE`（逐字段比宽度），同一负对照现在**必红**。

## 判据（新增，且都做过负对照）

- `SAME_SIZE`/`SAME_OFF`/`SAME_FIELD_SIZE`：`st_smart_attr`（`id`/`sem`/`raw`）、
  `st_host_fns`（`struct_size`/`cookie`/`smart_read`/`barrier`/`event_notify`/`reserved1`）；
- 回调类型用**赋值兼容**判（`barrier`/`event_notify`）；`smart_read` **不能**这么判
  （形参里是包私有结构，两个不同 struct 指针在 C 里永不兼容）⇒ 它的兼容性只剩"布局同一"，
  由上面几条断言钉死，05 适配器的显式 cast **唯一安全性来源**就是它们；
- `stfs_kernel_config_map_compat()`：逐字段赋值 `cfg → stfs_st_context_t`，这段代码同时是
  "映射怎么走"的唯一权威。

**布局**：`stfs_kernel_v1_t` 208 → **224**（+`head_init` +`attach_storage_ex`）。
接口函数指针 110 → **112**（主表 76 + 内核子表 26 + 安全路径 7 + 宿主分配回调 3）。

**B2b 清单已收齐**（§4.2 / 交接 §14.4）：槽 4 + name_fold_eq + cluster_is_bad + 分配器 11 +
geometry_default + path_resolve + 日志 6（head_init / ctx_bytes / open_ex / close_ex /
head_write_ex / head_read_ex / attach_storage_ex）。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py` 219 项、
`05/build.py`（含新接入的 `test_kernel_types.c`）全绿；负对照两轮（宽度漂移 / 判据接入前）见上。

## v1.18.0（MINOR · 2026-11-11）— 批次 B2b：日志 5/5（`head_read_ex` + 头前缀 POD）

**性质**：子表尾追加成员 + 伴生头追加 POD ⇒ **MINOR（ABI 1.17 → 1.18）**。

- 新增 `journal_head_read_ex(jctx_mem, log_cluster, head_out, head_bytes, out_prefix)`；
- 伴生头新增 `stfs_kernel_journal_head_prefix_t`（POD 抄写，字段与偏移由 `test_kernel_types.c` 断言）。

**布局**：`stfs_kernel_v1_t` 200 → **208**。

**勘误（v1.19.0 补）**：本条标题与 v1.17.0 的「日志 4/5 / 5/5」**算错了** ——
`stfs_journal_head_init` 当时根本不在表里（它不需要日志上下文，被 `_ex` 那批顺手跳过了），
详见 v1.19.0 §一。历史正文不改，勘误留在这里。

**仍未进表**：`journal_attach_storage_ex` —— 它要吃 30 的 `stfs_st_context_t`（内嵌 20 的 safe 上下文 + geometry + host fns + 缓存指针），**抄写等于把三层布局变成契约**，形态待定（倾向做成不透明 `st_context_init`）。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py`、`CONF_OK` 全绿。

## v1.17.0（MINOR · 2026-11-11）— 批次 B2b：日志 4/5（不透明 ctx 的 `_ex` 形态）

**性质**：子表尾追加成员 ⇒ **MINOR（ABI 1.16 → 1.17）**。

| 成员 | 说明 |
| :--- | :--- |
| `journal_ctx_bytes(cluster_size)` | 不透明内存要多大；**0 = 算不出，不是「够用」** |
| `journal_open_ex(jctx_mem, bytes, opts, out_root, out_payload)` | 语义与 `journal_open` 逐项相同；`bytes` 不足 ⇒ `NO_SPACE`（fail-closed） |
| `journal_close_ex(jctx_mem)` | 语义与 `journal_close` 相同 |
| `journal_head_write_ex(jctx_mem, log_cluster, head, bytes)` | 语义与 `journal_head_write` 相同 |

**为什么用 `_ex` 而不是把 `stfs_journal_context_t` 搬进内核头**：该结构内嵌 **30 的存储上下文 + 40 的上下文指针**，搬进来等于把三层布局变成内核契约。

**布局**：`stfs_kernel_v1_t` 168 → **200**。

**仍未进表**（下一轮定形态）：`journal_attach_storage_ex`（要吃 30 的 `stfs_st_context_t`）、`journal_head_read_ex`（要吃 50 的 `head_prefix_t`）。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py`、`CONF_OK` 全绿。

## v1.16.0（MINOR · 2026-11-11）— 批次 B2b：存储面引导几何 + 路径解析

**性质**：子表尾追加成员 + 伴生头追加类型 ⇒ **MINOR（ABI 1.15 → 1.16）**。

| 成员 | 为什么进表 |
| :--- | :--- |
| `geometry_default` | 驱动要「引导默认几何」；`segment_count == 0` 时 `stfs_st_open` 用它推导。**只是引导默认**，盘上几何仍以总账为准 |
| `path_resolve` | 驱动把 Win32 路径**原样**交给库解析，**别自己分段**——分段规则（大小写折叠、WTF-8、保留名）只有一份实现点 |

**伴生头新增**：`stfs_kernel_st_segment_t` / `stfs_kernel_st_geometry_t` / `stfs_kernel_path_resolve_result_t`
+ `STFS_KERNEL_MAX_SEGMENTS`（抄自 `STFS_STORAGE_MAX_SEGMENTS` = 4）。
**一致性**：`test_kernel_types.c` 同时断言尺寸/偏移，抄写过期即红。

**布局**：`stfs_kernel_v1_t` 152 → **168**。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py`、`CONF_OK` 全绿。

## v1.15.0（MINOR · 2026-11-11）— 批次 B2b：内核类型头 + 分配器 11 个成员

**性质**：新增伴生头 + 子表尾追加成员 ⇒ **MINOR（ABI 1.14 → 1.15）**。

**新增 `stfs_kernel_types.h`**（只被内核/薄层包含的伴生头）：
- 收 7 个类型：`stfs_kernel_blk_status_t`(18 值) / `stfs_kernel_cluster_state_t` / `stfs_kernel_bad_query_fn` /
  `stfs_kernel_blk_alloc_options_t` / `stfs_kernel_blk_alloc_diag_t` / `stfs_kernel_journal_open_options_t` /
  `stfs_kernel_journal_head_init_options_t`；
- **类型名带 `stfs_kernel_` 前缀、枚举值带 `STFS_KB_`/`STFS_KCLUSTER_` 前缀**：不带前缀就与包根头同名，
  任何同时包含两者的 TU 立刻 `redeclaration`（实测踩过两次）；带前缀才能让一致性断言把两者放进同一 TU 对照；
- **防漂移**：`05-API装配层/test/test_kernel_types.c` 同时包含抄写头与各包根头，逐字段断言
  `sizeof`/`offsetof`、逐值断言 11 个枚举 —— **改了包根头而没改抄写头 ⇒ 它红**。
  抄写本身不可怕，抄写无人核对才可怕。

**子表新增 11 个分配器成员**（`blk_alloc_*`）：ctx 不透明 `void*`（尺寸由 `ctx_bytes` 给），
返回 `stfs_kernel_blk_status_t` **原值不做映射**——18 个值里 12 个在 `stfs_status_t` 无对应，
最致命的是 `NOT_HELD`（驱动靠它判「走授权通道」，映射成 INVALID_ARG 会让分支永远进不去）。

**布局**：`stfs_kernel_v1_t` 64 → **152**；接口函数指针 **92 → 103**。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py`、`test_kernel_types.c`（`CONF_OK`）全绿。

## v1.14.0（MINOR · 2026-11-11）— 批次 B2b：内核子表首批 6 个成员

**性质**：子表尾追加成员 ⇒ **MINOR（ABI 1.13 → 1.14）**。

| 成员 | 形态 | 依据 |
| :--- | :--- | :--- |
| `slots_attach` / `slot_of` / `slot_alloc` / `slot_free` | **全部 `void*`** | 驱动 22 个站点全是同一三行模式、**零处解引用槽字段**；槽是分配策略（128 B 结构），进 ABI 就把策略变契约 |
| `name_fold_eq` | `const char*` → `uint32_t` | 驱动自己实现一遍就是第二套折叠规则（NFKC/WTF-8 细节会漂） |
| `cluster_is_bad` | `(handle, cluster, uint32_t *out)` | ⚠️ 返回 1 只表示「已知坏」；**0 不等于「这一簇是好的」**（位图未启用/未扫完时「没有已知坏道」≠「不知道有没有坏道」） |

**布局**：`stfs_kernel_v1_t` 16 → **64**（表头 16 + 6 个成员）；接口函数指针 **86 → 92**。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py` 全绿；实测 `kernel_v1=64`。

## v1.13.0（MINOR · 2026-11-11）— 批次 B2b：内核专用子表壳 + 取表入口

**性质**：新增结构体 + 表尾追加成员 ⇒ **MINOR（ABI 1.12 → 1.13）**。

**为什么另开一张表**：驱动要「零包内头」，但它依赖的 27 个符号里 16 个吃 70/50 的上下文、4 个吃句柄槽、1 个吃回调——把这些实现层布局搬进 `stfs_api_v1_t` 等于把 70/50/40 的内部结构变成 ABI。⇒ 内核路径单独一张表，**可以带自己的枚举与结构**（`stfs_blk_status_t` 原样暴露、不做映射：18 个值里 12 个在 `stfs_status_t` 无对应）。

**本批只落壳**：`stfs_kernel_v1_t`（表头 16 字节，与主表同构）+ 主表尾追加 `kernel()` 取表入口（与 `safepath()` 同形）。成员按 §4.2 清单**逐个加**，且**签名必须现读包根头**。

**布局**：`stfs_api_v1_t` 616 → **624**；结构体 **72 → 73**；函数指针 **85 → 86**；静态断言 **43 → 44**。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py` 全绿；实测 `kernel_v1=16`、`api_v1=624`。

## v1.12.0（MINOR · 2026-11-11）— 补 `library_info.aux_ctx_bytes`（被自己的注释抓出来的缺口）

**性质**：尾部追加字段 ⇒ **MINOR（ABI 1.11 → 1.12）**。

**怎么发现的**：lib-80-90-d0 在写「05 适配器调用序列说明」时实测抓出——
`volume_open_options.aux_ctx_storage` 的注释写着「尺寸由 `library_info.aux_ctx_bytes` 给出」，
而 `stfs_library_info_t` 里**没有这个字段**（`index.d.ts` 的 `LibraryInfo` 也没有），**两处注释都引用了它**。

**后果**：不许 include 包内头的调用方（驱动 / Linux 薄层）**无法知道该分配多大** —— 与 v1.8.0 为
`ctx_storage` 补 `volume_ctx_bytes` 的理由逐字相同。这是「注释先于字段」的典型：注释写得像契约，字段却不存在。

**落地**：`stfs_library_info_t` 尾追加 `aux_ctx_bytes` + `reserved2`（48 → **56 → 64**）；
**API 侧不写死具体数值**（80 侧实测 6912，但数值只有该层是事实源，实现填）。

**验证**：MSVC + GCC 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py` 全绿；实测 `library_info=64`。

## v1.11.0（MINOR · 2026-11-11）— 批次 B2a：卷识别 / 目录关闭 / 按 id 取属性

**性质**：新增操作码 + 表尾追加三个成员 + 新结构体 ⇒ **MINOR（ABI 1.10 → 1.11）**。
按「分批次做全」执行。

| 项 | 为什么（实测缺口） |
| :--- | :--- |
| `volume_identify` + `stfs_volume_identity_t`(64) + `STFS_OP_VOLUME_IDENTIFY` | 驱动挂载前/验卷时**只能比首扇区 4 字节 OEM** ⇒ **两块不同的 StFS 盘互换时验卷照样回 SUCCESS**（D-39）；且 OEM 常量在驱动里硬编码 3 份，与「卷识别=读总账」自相矛盾。三态返回：是我的 / 不是我的（**不是错误**）/ 是我的但坏 |
| `dir_close` | `file_close` 明确拒目录，而公开面**没有 dir_close** ⇒ 长驻挂载**慢性槽泄漏**（adversarial_probe 已实测「池满拿到 NO_SPACE，成因不是卷没有簇」） |
| `file_query` | `file_open(file_id)` 现报 NOT_SUPPORTED ⇒ VFS 的 `iget`/`getattr` 在无句柄时只能填缓存值（「缓存当权威」的入口）。零写、不开句柄 |

**布局**：`stfs_api_v1_t` 592 → **616**（表尾三个成员）；结构体 **71 → 72**；操作码 **73 → 74**；
接口函数指针 **82 → 85**；静态断言 **42 → 43**。

**验证**：MSVC 14.44 + GCC 13.3 双工具链、C++17 双编、`tsc --strict`、`consistency_check.py` 全绿。

## v1.10.0（MINOR · 2026-11-11）— 批次 B1：六个尾追加（不改任何既有语义）

**性质**：尾部追加字段 / 表尾追加成员 / 新增常量与结构体 ⇒ **MINOR（ABI 1.9 → 1.10）**。
按设计裁定（2026-11-11）「**分批次做全，进度独立落文件**」执行；本批是 B1（小件），B2–B5 见后续批次记录。

| # | 项 | 为什么（证据） |
| :-: | :--- | :--- |
| 1 | `STFS_CLUSTER_NONE = UINT64_MAX` | 70 的脚印面原先把 **簇 0** 当「无对象」哨兵 ⇒ **卷首簇一旦被分配就永远无法回收**（潜伏缺陷，实测已由 70 修，契约必须同源） |
| 2 | `flush_ex(volume, sync, out)` + `stfs_flush_result_t`(24) | `volume_flush` 无出参，而 Windows 驱动用它落 `FlushShards`/`FlushBarrier` —— **R-16「先数据、后提交点」的现场唯一证据**。为形式统一删掉证据 = 契约逼人做假绿（R15） |
| 3 | `dir_remove_subject(volume, subject, flags)` | 按名字删在「**改名 + 同名重建**」下会删错对象（task-26 已修缺陷，驱动 `stfs_win.c` 现用 subject 形态）；为了省一个成员退回旧缺陷不划算（R13） |
| 4 | `volume_open_options.aux_ctx_storage/aux_ctx_size`（88 → **104**） | `ctx_storage` 已被 40 的卷上下文占用，而 80 的卷级实例（缓存/世代映射/ring 视图）**也必须每卷一份**，05 又是「零可变全局状态」⇒ 没有位置 |
| 5 | `alloc_walk_result.aggregates_valid`（56 → **64**） | 结果有四个簇数，40 只填得出 total/used，free/delayed 是 70 的状态 ⇒ 不写清「哪些位有效」，宿主会以为一次调用拿全四个数 |
| 6 | `device_health.temperature_celsius`（48 → **56**） | 30 层有温度，API 面取不到 ⇒ 驱动只能把判据降级成健康度/重映射扇区（R12） |

**布局**：`stfs_api_v1_t` 576 → **592**（表尾两个成员）；`stfs_volume_open_options_t` 88 → **104**；
`stfs_alloc_walk_result_t` 56 → **64**；`stfs_device_health_t` 48 → **56**；
结构体 **70 → 71**；接口函数指针 **80 → 82**；静态断言 **40 → 42**。

**验证**：MSVC 14.44 + GCC 13.3 双工具链 `verify_layout`/`verify_align`、C++17 双编、`tsc --strict`、
`consistency_check.py` 全绿。

## v1.9.2（PATCH · 2026-11-11）— 注释里的行号改为符号名

**性质**：纯注释。

**为什么**：v1.8.0/v1.9.0 的注释里写了实现侧行号（`storage.c:2118/2134/2174/2243`、`stfs_win.c:2967/2969`、`d0_format.c:184-204`），
而这些行在同一个夜里就漂了（30 侧 +49、驱动侧 +196）。**写行号等于在写下那一刻开始制造下一份过期台账**——
本项目已经因此复发三次。现一律改引**符号名**（`stfs_st_discard_*` 一族、驱动 `caps`/`discard_sectors`、`d0_vf_uuid`）。

**验证**：`consistency_check.py` 219 项、双工具链、`tsc --strict` 全绿。

## v1.9.1（PATCH · 2026-11-11）— 把 `alloc_walk` 的三条实现语义写进契约

**性质**：纯注释（不改 ABI、不改布局）。

**为什么**：v1.9.0 只写了"游标式分页"，而实现侧（40 的 `stfs_meta_alloc_walk_paged`）已经按三条语义落地，
不写进契约就是"实现知道、调用方不知道"——这正是本项目反复踩的坑（注释/契约过期比没写更坏）。三条：

1. **页边界被拒的那一条不计入本页，续扫必须重发**（否则"重发"与"已计入"同时发生 ⇒ 重复）；
2. `max_entries` 粒度是**项**，实现**可超发**，调用方按 `out->entry_count` 自行截断；
3. 续扫代价上界 = 最多重走**一个冻结视图**的 extent 数（不是 O(N²)）。

另把消费侧纪律从结果结构体的注释**提升到成员注释**：`incomplete != 0` ⇒ 不得 seal / defrag / 回收（只可读）。

**验证**：MSVC 14.44 + GCC 13.3 双工具链 `verify_layout`/`verify_align`、C++17、`tsc --strict`、
`consistency_check.py` 219 项 —— 全绿。

## v1.9.0（MINOR · 2026-11-11）— 六族补全：把「能力位预留、API 未定义」全部补成契约

**性质**：尾部追加字段 / 表尾追加成员 / 新增操作码与结构体 ⇒ **MINOR（ABI 1.8 → 1.9）**。
**依据**：设计裁定（2026-11-11）「全量整库，不做延后/排除；唯一例外 = SSD 混合加速（NAND/SLC）」。
§18.2 原有五项排除，其中四项在本版全部补成完整契约 —— **§18.2 现在只剩一行**。

| 族 | 惯例来源（照抄，不发明） | 落地 |
| :--- | :--- | :--- |
| 备用数据流 ADS | NTFS `file:stream:$DATA` | `file_open_options.stream_name` + `stream_enum` / `stream_remove` + `STFS_CAP_ADS` |
| 稀疏文件 | POSIX 空洞 + 可观察 extent 分布 | `write_options.sparse` + `extent_query` + `STFS_CAP_SPARSE_FILES` |
| 配额 | 按**本 FS 的天然粒度**（责任主体 subject，不是 uid） | `quota_get` / `quota_set` + `STFS_CAP_QUOTA`（错误码 `QUOTA_EXCEEDED` 早在 v1.0.0 就有，一直没人用） |
| send / recv | btrfs send/receive | `send_begin/read/end` + `recv_stream` + `STFS_CAP_SENDRECV` |
| 字节范围锁 | SMB/CIFS 与 POSIX fcntl | `file_lock` / `file_unlock` + `STFS_CAP_CIFS_SEMANTICS` |
| SSD 语义化放置 | ZNS / FDP 的热度与顺序性提示（**不含**混合加速） | `place_hint` + `STFS_CAP_SSD_SEMANTIC_PLACEMENT` |

**同时修掉的三处契约缺陷（都是实测撞出来的）**：

1. **命名冲突**：新加的稀疏观察面原叫 `stfs_extent_t`，与包 70 的回收簇区间同名 ⇒ 任何同时 include
   `stfs.h` 与 `stfs_block_alloc.h` 的 TU 直接编不过（`assembly.c` 当场红）。改为 **`stfs_file_extent_t`**，
   70 侧保留 `stfs_reclaim_extent_t`（它的名字更准：只出现在 reclaim/migrate 请求里）。
2. **`alloc_walk` 的游标不能是簇号**：实现的枚举顺序是「对象图顺序」（保留区 → 表根 → 主体表分片 →
   快照递归 → 子卷递归 → 主体行），而 CoW 会把老对象搬到**更高**的簇 ⇒ 簇号不单调，按簇号过滤会**永久漏报**
   （漏报的簇会被 70 当空闲发出去）。改为**不透明续扫令牌** `cursor`/`next_cursor`（0 = 走完）。
3. **`alloc_walk` 会按设计少报**：冻结视图损坏时实现宽容跳过（已登记的裁定：不把可读卷判死），
   但"唯一枚举面会少报"必须可被外部看见 ⇒ 结果尾部追加 `incomplete`/`skipped_ranges`，
   并在契约里写死消费侧纪律：**`incomplete != 0` ⇒ 不得据此 seal / defrag / 回收，只可读**。

**布局**：`stfs_api_v1_t` 480 → **576**；`stfs_file_open_options_t` 64 → **80**；`stfs_write_options_t` 56 → **64**；
`stfs_alloc_walk_result_t` 48 → **56**；结构体 **57 → 70**；操作码 **61 → 73**；接口函数指针 **68 → 80**；
静态断言 **27 → 40**。

**验证**：MSVC 14.44（`/std:c11 /W4 /WX`）与 GCC 13.3（WSL Ubuntu 24.04，`-Wall -Wextra -Werror`）
**双工具链**编过并运行 `verify_layout`/`verify_align`；C++17（MSVC + g++ 双编）；`tsc --strict`；
`consistency_check.py` 219 项。


## v1.8.0（MINOR · 2026-11-11）— 全量整库：补齐「实现有、契约没有」的四个面

**性质**：尾部追加字段 / 表尾追加成员 / 新增操作码与结构体 ⇒ **MINOR（ABI 1.7 → 1.8）**。
设计裁定（2026-11-11）：**全量整库，不做延后/排除**（唯一例外 = SSD 混合加速 / NAND-SLC 缓存，专利风险）。
本版把「实现侧已经有、契约里没有挂点」的四个面补进 API，并把三处语义空洞定死。

| # | 面 | 证据（实测） | 本版处置 |
| :-: | :--- | :--- | :--- |
| 1 | **TRIM/discard** | 30 的四个 discard 引擎入口跨包调用者 = 0（`storage.c:2118/2134/2174/2243`）；驱动 `caps=0`、`discard_sectors=NULL`（`stfs_win.c:2967/2969`）⇒ 运行期 TRIM 不存在，**根因是契约里没有挂点** | 新操作码 `STFS_OP_DISCARD = 0x060A`；表尾追加 `discard`；新结构 `stfs_discard_range_t`(16) / `stfs_discard_options_t`(24) / `stfs_discard_result_t`(32)；能力位 `STFS_CAP_DISCARD = 1<<24`。**设备不支持 ⇒ OK 且 `unsupported=1`（不静默成功）** |
| 2 | **空闲空间枚举** | 「分配器是空闲空间唯一权威」在契约上不存在：`stfs_meta_alloc_walk_used` 只经私有头可达（`stfs_win.c:112/2534`），只经 API 的宿主（Linux 薄层 / B0）无法做 alloc-truth 核对 | 新操作码 `STFS_OP_ALLOC_WALK = 0x060B`；表尾追加 `alloc_walk`；新结构 `stfs_alloc_entry_t`(**64**) / `stfs_alloc_walk_options_t`(32) / `stfs_alloc_walk_result_t`(48)。条目带 `owner_file/owner_folder/owner_generation/owner_log_cluster/flags` —— 这是 defrag/compact **执行侧**的前提（否则上层只能越权复刻 40 的解释权） |
| 3 | **卷上下文尺寸** | `volume_open` 的 `ctx_storage` 该分配多大**无法查**：实现侧是 40 的私有类型（scratch 可达数十 KB），纪律又禁止驱动 include 包内头 ⇒ 只能猜或违规包含（drv-linux 实测 R2） | `stfs_library_info_t` 尾部追加 `volume_ctx_bytes`（**下限**，48 → 56） |
| 4 | **卷 UUID 的调用方通道** | 实现侧无随机源，把 UUID 由 (label, 容量) 确定性派生并**伪装成 v4**（`d0_format.c:184-204/:201`）⇒ 两台不同设备同 label 同容量格式化后 UUID 必然相同 | `stfs_volume_format_options_t` 尾部追加 `uuid16`/`uuid_flags`/`reserved3`（88 → **104**）：提供了必须用；未提供不得伪装 v4；无从获得身份 ⇒ `NOT_SUPPORTED` |

**三处语义空洞定死（不改布局）**：

1. **ABI minor 改为精确匹配**：`stfs_query_interface` 只接受 major+minor **都相同**。原因：v1.5.0 那次布局**非加性**（字段次序调整 + 宽度变化）却只走 MINOR，旧规则「接受更小的 minor」会让旧调用方被静默接受、按旧布局读写。`struct_size` 保护不了字段次序变化 ⇒ 唯一 fail-closed 的规则是精确匹配。
2. **`txn_commit`/`txn_abort` 取消「延后」**：语义 = **卷由 txn 句柄隐含**（txn id 进程内唯一），反查失败 ⇒ `INVALID_HANDLE`，不得猜成「当前唯一打开卷」。
3. **`window_status` 语义定死**：查**当前已开窗口**的只读状态；有开窗 ⇒ OK + 累计计数（`mutated_subjects` 缓冲不足 ⇒ `BUFFER_TOO_SMALL`，不截断）；**无开窗 ⇒ `NOT_FOUND`**（不是 OK+0，否则「空窗口」与「没窗口」不可区分）。

**另有四处「文档级但会咬人」的澄清**（drv-linux 实测踩到）：
`dir_entry.name` 是**借用指针**（有效到下次对该句柄/枚举上下文调用为止，跨调用必须自行拷贝）；
`total_bytes`/`free_bytes` 的单位 = **字节**且口径写死（total = 可用数据区；free = 当前可分配，不含延迟释放未冷透的簇）；
**并发契约**写进头文件（L4 单线程无锁 / L3 单生产者单消费者 / L2 多客户端按主体并发；**同一卷句柄不得被两个线程同时调用**）；
MSVC 的 errno 表与 Linux 不同（`EUCLEAN` 不存在、`EOPNOTSUPP` 数值不同）⇒ 跨平台转译表必须钉死目标数值。

**布局**：`stfs_api_v1_t` 464 → **480**（表尾两个成员）；`stfs_volume_format_options_t` 88 → **104**；`stfs_library_info_t` 48 → **56**；结构体 **51 → 57**；操作码 **59 → 61**；接口函数指针 **66 → 68**；静态断言 **21 → 27**。

**验证**：MSVC 14.44（`/std:c11 /W4 /WX`）与 **GCC 13.3（WSL Ubuntu 24.04，`-std=c11 -Wall -Wextra -Werror`）双工具链**编过并运行 `verify_layout`/`verify_align`；C++17（MSVC 与 g++ 双编）；`tsc --strict`；`consistency_check.py` 201 → 217 项。

## v1.7.1（PATCH · 2026-11-11）— 勘误：版本串漂移 + MSVC 尺寸不一致 + 补记两版

**性质**：**勘误（不改 ABI）**。四处「常量/文档与事实不符」，其中两处会让消费者读到错的事实。

| # | 问题（实测） | 处置 |
| :-: | :--- | :--- |
| 1 | `STFS_API_VERSION` 停在 **`"1.4.0"`**：v1.5.0 / v1.6.0 / v1.7.0 三次 MINOR 只抬了 `STFS_ABI_MINOR`（5→6→7），**漏了版本串** ⇒ 消费者经 `stfs_library_info().api_version` 读到 1.4.0，而 ABI 实际是 1.7 | 改为 **`"1.7.1"`**；`index.d.ts` 同步。**新增机器判据**：`STFS_API_VERSION` 的 major.minor 必须等于 `STFS_ABI_MAJOR/STFS_ABI_MINOR`，由 `verify/consistency_check.py` 每次核对 —— 否则同类漂移会再次静默发生 |
| 2 | `stfs_safe_io_result_t` **在 MSVC 下是 28 字节**：`STFS_ALIGN8` 在 MSVC 展开为 `__declspec(align(8))`，它只抬对齐、**不**把 sizeof 补到对齐倍数；GCC/Clang 的 `__attribute__((aligned(8)))` 补到 32 ⇒ 同一份 ABI 两种编译器尺寸不同（结构体数组步长错位） | 尾部补显式保留字 `reserved1` ⇒ 两编译器**都为 32**；参考编译器（GCC）的偏移与总大小**不变**。`verify/verify_align.c` 的 `MUST_ALIGN8(stfs_safe_io_result_t)` 此前**只在 GCC 下通过**（MSVC 下编译失败 C2338）——本版后两编译器都过 |
| 3 | **CHANGELOG 缺 v1.4.0 / v1.5.0 两版记录**：两次 ABI MINOR 只留在提交信息里，本文件没有条目 ⇒ 冻结锚点不完整 | 按提交与头文件实际内容补记（含 v1.5.0 的「破坏性非加性」性质，见下） |
| 4 | **README 计数过期**（v1.2.0 时代的 50 结构体 / 61 接口函数 / 18 断言） | 按实测更新（51 / 66 / 20），并新增机器核对 |

**验证口径**：MSVC 14.44（`cl /nologo /std:c11 /W4 /WX`）编译并运行 `verify_layout`、`verify_align`；C++17 编译；`tsc --strict`；`consistency_check.py` **183 → 189 项**。

## v1.5.0（MINOR · 2026-10-06，补记于 v1.7.1）

**背景**：`stfs_cluster_t` 由 `uint32_t` 宽化为 `uint64_t`（B7：4 KiB 簇不再有 16 TiB 地址天花板）。盘上 `stfs_disk_ledger_t` 的三个簇号已宽化，若 API 保持 u32，值会在**接口边界被静默截断**。

**变更**：`stfs_cluster_t` u32 → u64；`stfs_safe_ledger_result_t` 的三个簇号（`checkpoint_cluster` / `crossfile_start_cluster` / `root_log_cluster`）宽化，且**字段次序调整**使 8 字节对齐下零隐式填充（**80 → 88 B**）；四处 `offsetof` 断言锁定。

**⚠️ 这是破坏性（非加性）变更**，但 `STFS_ABI_MAJOR/MINOR` 只从 1.4 → 1.5（MINOR），**没有**按本文件"改字段顺序 / 改宽度 = MAJOR"的边界处理。原因与处置：实现侧交接报告已把"整批宽化后 ABI 号该怎么动"单列为裁定项 **R1**。

**当前状态（诚实边界）**：本仓与实现仓同树编译，**未发布消费者为零**，故未造成事故；但**旧 1.4 调用方被 1.5 实现接受时会读到错位结构**（`stfs_query_interface` 只拒绝 minor 更大者）。⇒ **v1.8.0 起 ABI minor 改为精确匹配**，把这条隐患变成 fail-closed。

## v1.4.0（MINOR · 2026-09-28，补记于 v1.7.1）

**背景**：`volume_format` 的选项里只有 `device` **路径字符串**，而实现侧（`D0`/`05`，freestanding 纪律）**不做设备发现**——设备描述符只能由调用方构造；且 `d0_format_volume()` 需要一个**已绑定设备、带 scratch** 的 40 上下文（scratch 按簇大小可达数十 KB ⇒ 不能放栈上）。

**变更**：`stfs_volume_format_options_t` 尾部追加**设备与上下文双通道** `device_desc` / `device_desc_size` / `ctx_storage` / `ctx_size`（**64 → 88 B**）；`STFS_ABI_MINOR` 3 → 4；`STFS_API_VERSION` → `"1.4.0"`。两通道都可为 NULL/0 ⇒ 实现侧必须**如实报** `NOT_SUPPORTED`（不猜、不自行打开设备）。

## v1.7.0（MINOR · 2026-10-08）

**背景**：宿主接口结构 `stfs_sp_device_t`（`20/safepath.h`）原先只有 read/write/capacity，**无身份与版本闸门** ⇒ 垃圾句柄在入口处无法被识别，只能带病往下走。

⇒ 由 **56 B 扩为 64 B**：新增 `magic`(u32) 与 `struct_size`(u32) **绑定闸门**，入口处 **fail-closed 校验**；旧 **56 B** 描述符因 `struct_size` 不匹配被**如实拒绝**（不静默接受）。

**兼容性**：宿主接口变更（不是本仓函数表/结构体追加）⇒ **MINOR（ABI 1.6 → 1.7；MAJOR/PATCH 不动）**。参考提交：B9 `e3afefa`。

**布局**：`stfs_sp_device_t` 56 → **64**（定义在 `20/safepath.h`；本仓只登记口径）。

## v1.6.0（MINOR · 2026-10-06）

**背景**：实现侧「写路径宿主分配回调」在库内本已可用（包 40 的 `stfs_meta_host_fns_t` 回调面 + 包 70 的有状态分配器已具备，`cow.c` 已在调用只是未绑），但**公开 API 无处接收**它们 ⇒ 经 API/装配面打开卷的消费者（A0 集成层、驱动阶段 2）**只能读、不能写**（工具侧能写，是因为它直接绑定了内部面）。

⇒ **尾部追加** `const stfs_host_alloc_fns_t *host_alloc;`，并新增结构体 `stfs_host_alloc_fns_t`（`struct_size` + `cookie` + `alloc_clusters` / `free_clusters` / `now_ns`）。

**兼容性**：尾部追加（MINOR，ABI 1.5 → **1.6**）。已有字段偏移不变；`host_alloc = NULL` ⇒ 只读挂载，写路径如实 `STFS_ERR_NOT_SUPPORTED`（**实现侧不自建分配器**，分配器唯一所有者是包 70）。

**布局**：`stfs_volume_open_options_t` 80 → **88**；结构体 50 → **51**；接口函数指针 63 → **66**；静态断言 23 处。

## v1.3.0（MINOR · 2026-09-28）

**背景**：实现侧接线时实测出两处「API 缺位置」（不是实现缺引擎）：

1. `stfs_volume_open_options_t` 没有接收 per-volume 上下文存储的位置。实现侧（40）的挂载上下文是**调用方提供内存**（零动态分配纪律），集成层若不持有它就无处安放 ⇒ 只能自持全局或动态分配，两条都被纪律禁止。⇒ **尾部追加** `void *ctx_storage; uint32_t ctx_size; uint32_t reserved3;`。
2. `txn_commit(txn, ...)` / `txn_abort(txn)` 不携带卷，而实现侧需要卷才能定位事务（事务表在卷的上下文里）。⇒ **表尾追加** `txn_commit_ex(volume, ...)` / `txn_abort_ex(volume, txn)`；旧形态保留不动，一期显式登记为「延后」。

**兼容性**：两处均为**尾部追加**（MINOR）。已有字段偏移不变，`struct_size` 机制保证只看自己那份 minor 的旧调用方不受影响。

**布局**：`stfs_volume_open_options_t` 64 → **80**；`stfs_api_v1_t` 448 → **464**。


本文件与 git tag 共同构成 API 的**冻结锚点**：tag 提供不可变的提交引用，
本文件说明该基线包含什么、以及之后什么能改、什么不能改。

---

## v1.2.0 — **MINOR（磁盘格式版本族上收 + 卷格式化 + 两条勘误）** · tag `v1.2.0`

**性质**：**尾部追加结构体字段** + **新增操作码** ⇒ 按下方"必须升版本才能做"表 = **MINOR**。
`struct_size` 机制保证旧调用方仍可工作（新字段/新成员在旧 `struct_size` 之外）。
⚠️ **函数表成员一律追加在表尾**：插进"卷"分组会移动其后所有成员的偏移 ⇒ 那是 **MAJOR**。

| 项 | 变更 |
| :--- | :--- |
| `STFS_API_VERSION` | `"1.1.0"` → **`"1.2.0"`** |
| `STFS_ABI_MINOR` | `2u` → **`3u`**（**ABI 1.2 → 1.3**） |
| **磁盘格式版本族（上收）** | 新增 `STFS_FORMAT_VERSION_DISK`(1) / `_STORAGE`(2) / `_META`(1) / `_JOURNAL`(1) |
| `stfs_volume_info_t` | **尾部追加** `format_version_disk/storage/meta/journal`（各 4 B；`sizeof` **168 → 184**） |
| **卷格式化（新增能力）** | 新操作码 `STFS_OP_VOLUME_FORMAT = 0x0105`；新结构体 `stfs_volume_format_options_t`（**56 B**）/ `stfs_volume_format_result_t`（**64 B**）；新标志位 `STFS_FORMAT_ZERO_METADATA` / `STFS_FORMAT_VERIFY` |
| `stfs_api_v1_t` | **尾部追加** `volume_format`（`sizeof` **440 → 448**；接口函数指针 **60 → 61**） |
| 勘误 **C1** | `volume_gen` 不再声称"使**所有**缓存整体失效一次"（与 §8.1 按主体判定**矛盾**）；明确它是 **VOLUME 主体**的世代 |
| 勘误 **C2** | 写明交接后 `authority` 的映射：阶段二 ⇒ `STFS_AUTHORITY_HANDOVER_PENDING`（窗口内仍为源侧）、阶段三 ⇒ `STFS_AUTHORITY_LOCAL` |
| `index.d.ts` | 同步上述全部（`Opcode.VolumeFormat`、`VolumeFormatOptions/Result/Outcome`、四个版本常量、两个格式化标志、`VolumeInfo` 四字段） |

**为什么追加（是"补上本来就该有的"，不是"发明"）**：

1. **磁盘格式版本族**：这四个版本原先在**四个包里各定义一份、各起一个名**
   （`20/stfs_disk_layout.h` = 1、`30/stfs_storage_layout.h` = 2、`40/stfs_meta_layout.h` = 1、
   `50/stfs_journal_layout.h` = 1），本文件里**一个都没有**；而本文件既有的契约
   （`stfs_safe_ledger_result_t` 一节）已经写着"推导规则**不一致即判损坏**（**布局演进必须走
   `version`**，不得静默漂移）"—— **那个 `version` 必须可读**，否则外部消费者
   （Windows 驱动 / 卷管理工具）只能盲挂。
2. **卷格式化**：58 个操作码里**没有任何创建/格式化操作**，而 `AC-A0.8` 要求"系统能经
   **驱动的分区管理模块**做原生管理（创建 / 移除 / 调整 / **格式化**）"。
3. **分区表项不属 FS 契约**（那是存储栈与工具的事）⇒ 只补**格式化**，
   分区标识仍只用 `STFS_MBR_TYPE_BYTE` = `0x7F` / `STFS_GPT_TYPE_GUID`。

**契约（实现方须遵守）**：

- 四个版本**由各层拥有、可各自独立演进**；本文件只收"对外可读的名字与取值"。
  各包应把自己的宏**别名**到本文件常量并加静态断言，**不再各写一个数字**；
- `format_version_*` **0 一律非法**（0 = 未格式化 / 头部损坏，须与"版本 1"可区分）；
- `volume_format` **不属 L4 安全路径**（需要分配与策略，与快照/去重/压缩/RAID/跨文件区分发/
  块级整理同类）⇒ 在 L4 入口上返回 `STFS_ERR_SAFEPATH_FORBIDDEN`；
- `volume_gen` = **VOLUME 这一责任主体**的世代，效力是"**以 VOLUME 为键**的缓存条目失效一次"，
  **不是**"任何缓存无条件清空"；判断"整体视图是否过时"用 `stfs_volume_info_t::mounted_at_seq`。

**本版仍不允许**：改字段顺序 / 改宽度 / 复用保留字段 / 改语义（那是 **MAJOR**）；
`stfs_api_v1_t` 必须继续可用；**函数表新成员只能追加在表尾**。

**文档侧同步**：`API-设计文档.md` §13.1/§13.2 去掉"（推断）"改为**已追认**（依据 = 实现侧
`80` 的 ring 状态门与 `40`/`50` 的事务/检查点已落地并验收）；§18 重写为
「已追认 / 明确排除 / 触发条件 / 真机人工项」；新增 **§19**（本版追加的理由、契约与
**没有上收的面**及就近归属）。

**验证**：`verify/consistency_check.py` 共 **183 项**（较 v1.1.0 的 164 项新增 **19 项**：
格式版本族双侧一致、卷信息尾部追加、`volume_format` 在表尾、新结构体尺寸入文档、
两条勘误的负向检查）；C11 布局与契约断言（**50 个结构体**、**18 处静态断言**）、
C11 全量对齐、C++17 可编译性、`tsc --strict` —— 全部零错误。

---

## v1.1.0 — **MINOR（尾部追加副本地址）** · tag `v1.1.0`

**性质**：**尾部追加结构体字段** ⇒ 按下方"必须升版本才能做"表 = **MINOR**。
`struct_size` 机制保证旧调用方仍可工作（新字段在旧 `struct_size` 之外，旧调用方不会读到）。

| 项 | 变更 |
| :--- | :--- |
| `STFS_API_VERSION` | `"1.0.1"` → **`"1.1.0"`** |
| `STFS_ABI_MINOR` | `1u` → **`2u`**（**ABI 1.1 → 1.2**：布局发生了追加，若仍写 1 则"ABI 1.1"会同时指两种布局） |
| `stfs_safe_ledger_result_t` | **尾部追加** `secondary_lba` / `boot_table_lba` / `boot_table_backup_lba`（各 8 B；`sizeof` **56 → 80**） |
| `index.d.ts` | `SafeLedgerResult` 同步追加三个 `bigint` 字段；版本常量同步 |

**为什么追加**：上层需要"**另一份副本 / 引导表在哪**"。原先这个地址只能由各层**各自重算**容量推导
（实现仓实测：同一公式在 `20` / `30` / `40` 三处各写一遍，注释还自陈"与包 20 一字不差"）——
两侧一旦漂移，消费者会去读写**另一个扇区**，而全链路无一处报错。规范层裁定与成因见 meta 仓
`StFS开发包/10-公共约定.md` §14.4 / §14.5；本字段是"把静默漂移变成可检测事实"的那一半。

**契约（实现方须遵守）**：这三个值**取自盘上自描述字段**，不是现场推导；
同一磁盘格式版本内它们必须与 `stfs_disk_layout.h` 的推导规则一致，**不一致即判损坏**
（布局演进必须走 `version`，不得静默漂移）。`secondary_lba == 0` 表示该卷无副总账立足区。

**本版仍不允许**：改字段顺序 / 改宽度 / 复用保留字段 / 改语义（那是 **MAJOR**）；
`stfs_api_v1_t` 必须继续可用。

**验证**：`verify/consistency_check.py` 共 **164 项**（较 v1.0.1 的 161 项新增 3 项：
C 侧尾部追加、d.ts 同步、文档布局表 = 80），全部零错误；C11/C++17/TS 三套工具链零错误。

---

## v1.0.1 — **冻结基线** · tag `v1.0.1`

**自本版起，v1 ABI 进入冻结状态。**

### 冻结范围（改动即破坏兼容）

- 所有**常量值**：魔数、错误码、操作码、能力位、事件类型、规范常量
  （`100ms` / `16` / `4096` / `3968` …）
- 所有**结构体布局**：字段顺序、宽度、偏移、大小、对齐
- **语义契约**：两段式返回值、三种失败的区分、防双写铁律、权威不对称、
  空窗口无操作、`subject` 语义表、事件记录映射
- **函数表与入口签名**：`stfs_api_v1_t`、`stfs_safepath_v1_t`、
  `stfs_query_interface` / `stfs_library_info`

### 冻结后仍允许（不改 ABI）

1. **纯注释与文档措辞澄清**（不改变任何语义）；
2. **文档层新增说明段**（如本次的映射契约表）；
3. **修正与实现或设计裁定相矛盾的表述**——属勘误，走 PATCH 版本（`1.0.x`）。

三项都**必须**：跑 `verify/` 全套零错误 → 记入本文件 → 在 meta 仓 `submodule-bump`。

### 必须升版本才能做

| 改动 | 版本 | 附加要求 |
| :--- | :--- | :--- |
| 尾部追加结构体字段；新增操作码 / 错误码 / 能力位 | **MINOR**（1.1） | `struct_size` 机制保证旧调用方仍可工作 |
| 改字段顺序 / 改宽度 / 复用保留字段 / 改语义 | **MAJOR**（2.0） | `stfs_api_v1_t` 必须继续可用（双表共存） |

### 实现方的锚定要求

`stoa-impl` 应 **pin 到 tag `v1.0.1`** 而非跟踪 `main`，以保证构建可复现。
`stfs.h` 与 `index.d.ts` 在本版**逐字节未变**（相对 v1.0.1 的修正提交），
故 pin 到本 tag 不需要任何代码改动。

---

## v1.0.1 的修正内容（相对 v1.0.0）

### 规格勘误（与实现及原始裁定对齐）

- **`sector_write` 两段式返回值语义** — v1.0.0 原文"快速重试成功 → 返回 `STFS_OK`"
  与实现及设计裁定矛盾。现契约：重试成功返回
  `STFS_ERR_SAFEPATH_QUICK_RETRY_DONE`（负值，含义是**写已成功 + 声明重试**）；
  并写入**防双写铁律**——除"两次均失败"（写未生效、允许重发）外，
  调用方在任何非 `STFS_OK` 返回下**不得重发同一写请求**。
- **事件记录映射契约** — `SafeEventAppendOptions`（72 B）→ 盘上 64 B 定长记录的映射：
  `occurred_ns` **不落盘**（排空时由上层重新计时）、`length` 截为 uint32、
  记录独占单扇区、CRC 覆盖含隐式填充。
- **`stfs_subject_t` 语义表** — 原注释"其余为 0"与公共约定及实现三方不一致；
  现补 `DEFERRED_EVENT` 行（`a` = 受影响位置/LBA，`b` = 受影响扇数）。

### 命名与接口卫生

- **`permille` → `basis_points`**：值域 0..10000 是**万分比**，`permille`（千分比）名不副实。
- **新增** `STFS_PROGRAM_FOLDER_INHERIT` / `STFS_PROGRAM_FOLDER_EXPLICIT`
  （`dir_create` 的三态语义从此有常量名）。
- **新增** `STFS_LEDGER_MAGIC`（自实现仓的盘上布局头上收，值不变）。
- **`stfs_id_version_t`** 标注为 **v1 ABI 未使用**（消除"以为它在契约里"的歧义）。
- `allow_quick_retry` 标注为保留字段（必须传 1）；`read_result`/`write_result`
  的 `affected` 补**借用语义**；`file_seek` 补错误通道；`file_ioctl` 补 out 方向。

### 加固

- **位域宽度契约**：所有位族最高位 **≤ 31**，加 4 条静态断言。
  理由：绑定层 JS 位运算强制 32 位，而 ABI 承诺"未知位必须被忽略"——
  一旦加到 bit ≥ 32 会在**不报错**的情况下算错标志。已用负向测试验证断言有效。
- **`index.d.ts`**：补 `STFS_MBR_TYPE_BYTE` / `STFS_GPT_TYPE_GUID`；
  `Subject.a/b`、`SubjectMap.cursor`、`session_id`、`Slot.index` 改 `bigint`；
  文件头写入**整数宽度约定**（bigint / number 位域 / number 有界计数三类）。

### 验证

C11 布局与契约断言、C11 全量对齐断言、C++17 可编译性、`tsc --strict`、
三方一致性自检（**161 项**）—— 全部零错误。
兼容层四个源文件以本版头文件重编译零错误。

---

## v1.0.0 — 首个完整规范

- 分层定界（L0 介质 / L1 原语 / L2 契约 / L3 数据面 / L4 安全路径）与层间对应表。
- 资源模型、逐条签名、语义与保证、OS 兼容映射（Windows / POSIX / UEFI）。
- 分区表标识：MBR `0x7F`、GPT 随机 v4 GUID —— 经 util-linux 2.42.3 权威表核实
  （原稿的 `0x8E` 是 Linux LVM、基本数据 GUID 会被 Windows 提示格式化）。
- `stfs.h`：48 结构体 / 51 错误码 / 58 操作码 / 16 处静态断言。
