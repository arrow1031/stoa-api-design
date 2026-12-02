# StFS 对外 API 设计

> 版本 1.1.0 · ABI 1.2 · 状态：🔒 **已冻结**（冻结基线 = tag `v1.0.1`；`v1.1.0` 为**尾部追加**的 MINOR，边界见 [CHANGELOG.md](CHANGELOG.md)）
>
> 配套交付物：[`stfs.h`](stfs.h)（C ABI 单一事实源）、[`index.d.ts`](index.d.ts)（绑定层类型声明）、
> [`verify/verify_layout.c`](verify/verify_layout.c) 与 [`verify/verify_align.c`](verify/verify_align.c)（可编译验证）。
> 三者若不一致，**以 `stfs.h` 为准**。

---

## 1. 范围与输入

本文档依据传入的设计稿与九条口头裁定编写。裁定清单及其在 API 中的落点：

| # | 裁定 | API 落点 |
| :- | :--- | :--- |
| 1 | 翻译层按"保持性能的完整工作量"处理 | 热路径契约、缓存一致性升为正确性契约 |
| 2 | 缓存按"最小责任主体"处理 | `stfs_subject_t` + 世代号校验 |
| 3 | 候选主体划分确认无误 | 6 类主体 + 2 类辅助（§4.3） |
| 4 | 升降层：旧主体冻结、预算制转换 | `stfs_subject_state_t`、`subject_freeze`、`window_*` |
| 5 | 过半移交窗口化、不严格过半 | `crossed_half` 与 `handed_over` 分离 |
| 6 | 搬运完成即按可生效最大范围生效 | 条目级生效；窗口只消解模糊地带 |
| 7 | 归属取目标侧，源侧仅作辅证 | `stfs_authority_t` 权威不对称层级 |
| 8 | 报错 + 一次最快重试 + 高优先待办 | `STFS_ERR_SAFEPATH_QUICK_RETRY_DONE`、`event_append` |
| 9 | 引导流程仅在本卷承担系统引导时采用 | `stfs_boot_stage_t` 作为条件能力 |
| 10 | 边界分离且对应（OSI ↔ TCP） | §2 分层对应表 + §14 映射表 |

**范围**：对外 API（L2/L3/L4）。**不在范围**：磁盘格式的字节级布局、算法实现、EFI 驱动的协议实现细节。

---

## 2. 分层定界

### 2.1 为什么必须先分层

设计稿涉及"翻译层 ↔ 存储抽象层 ↔ 元数据引擎 ↔ 功能模块层"多个模块，且同时存在 IPC、共享内存、固件环境三种运行语境。**把这些混成一套 API 必然冲突、也必然不兼容**——它们的契约强度根本不同（同步/异步、可分配/零分配、有状态/无状态）。因此本设计先做分层定界，再逐层给签名。

### 2.2 四层模型

| 层 | 名称 | 内容 | 消费者 | 稳定性 |
| :- | :--- | :--- | :--- | :--- |
| **L0** | 介质层 | 扇区读写、CRC32C 校验 | 安全路径、存储抽象层 | 冻结 |
| **L1** | 原语层 | 总账解析、引导文件表解析、日志区寻址、簇 IO | 安全路径、恢复流程 | 冻结 |
| **L2** | 契约层 | 卷、文件、目录、事务、快照、子卷、维护、责任主体、窗口、引导 | 管理工具、引擎、服务 | **长期稳定（主交付）** |
| **L3** | 数据面 | 共享内存 ring + 批量提交 | 热路径客户端 | 内存布局冻结 |
| **L4** | 安全路径 | L0+L1 的受限子集 | EFI 驱动、早期内核 | 冻结 |

> **术语澄清（重要）**：本节所说的"层"是**调用契约分层**。它与设计稿 §3 的**数据分层**（顶层 / 中间层 / 底层日志区）是两个互不相干的概念。混用会同时导致 `STFS_SAFEPATH_MAX_DEPTH` 设错与层间对应表出错，故两者在本文档中分别命名为"契约层"与"数据层"。

### 2.3 L4 与 L2：边界分离但语义对应

这是"类似 OSI 与 TCP 可对应关系"的落地。**层是分离的（不共享实现），但层间存在确定的对应关系，且这种对应可被查表判定**：

| L4 原语 | 对应的 L2 语义 | 对应关系 |
| :--- | :--- | :--- |
| `sector_read` | 块读 | 同一份数据，两侧解释必须一致 |
| `sector_write` | 块写 | 同上 |
| `verify_crc32c` | 完整性校验 | 同一 CRC32C 定义与多项式 |
| `ledger_parse` | 元数据查询（卷级） | 同一总账字段语义 |
| `boot_table_parse` | `boot_table_read` | 同一引导文件表结构 |
| `kernel_read` | 文件读 | 同一文件、同一字节序 |

**不属 L4 域**的操作（在 L4 入口返回 `STFS_ERR_SAFEPATH_FORBIDDEN`），理由均为"需要策略或需要分配"——这正是设计稿 §13.1 五条禁令的直接推论：

| 操作 | 不属 L4 域的理由 |
| :--- | :--- |
| 快照 / 子卷 | 需要元数据引擎与分配 |
| 压缩 / 加密 / 去重 / RAID | 需要功能模块与缓冲区分配 |
| 跨文件区分发 | 需要调度策略与后台窗口 |
| 块级整理 / 预留回收 | 需要全局空间视图 |
| 检查点 | 需要跨数据层协调 |

**验收标准**：新增操作时必须能回答"它对应 L4 的哪一条，或明确标注不属 L4 域"。这把"能不能进安全路径"从争论变成查表。

---

## 3. 命名与冲突规避

### 3.1 统一前缀

所有公开符号使用 `stfs_`（函数、类型）/ `STFS_`（宏、枚举常量）前缀。因此不会与以下既有名称冲突：

| 来源 | 可能冲突的名称 | 规避方式 |
| :--- | :--- | :--- |
| POSIX / libc | `stat`、`open`、`read`、`write`、`dirent`、`flock`、`fsync` | 前缀隔离；本头文件**不**定义也不改写上列名称 |
| Windows | `IRP`、`FILE_*`、`DEVICE_*`、`ERROR_*` | 同上；NTFS 属性位以 `ntfs_attrs` 字段裸透传，不占用宏名 |
| NTFS 元数据名 | `$MFT`、`$LogFile`、`$Bitmap`、`$Boot` | 卷内保留名清单显式声明（§3.3） |
| Node core | `fs`、`path`、`Stats`、`Dirent`、`Buffer`、`FileHandle` | `index.d.ts` 使用 `Stfs` 命名空间，不声明同名全局 |
| DOM / WHATWG | `File`、`Blob`、`URL`、`Path`、`FileSystem*Handle` | 同上；`Access`/`Share` 仅在 `Stfs` 命名空间内出现 |
| TypeScript lib | `Path`、`File` | 同上 |

### 3.2 为什么用函数指针表而不是导出符号

`stfs_query_interface(major, minor, out)` 返回接口表 `stfs_api_v1_t`。这样做有三个好处：

1. **版本共存**：v1 与 v2 可在同一进程内共存，调用方按需协商。
2. **不占全局命名空间**：只导出 2 个符号（`stfs_query_interface`、`stfs_library_info`），把命名冲突面压到最小。
3. **可探测**：`AbiMismatch` 时保持 `*out` 不变，调用方可安全降级。

### 3.3 卷内保留名与路径规则

- 路径为 **UTF-8 字节串 + 显式长度**，**非 NUL 终止**。
- 为与 NTFS 完全兼容，**必须支持 WTF-8**（含未配对代理对）。若在 UTF-8 校验阶段拒绝合法卷内名称，会造成"从 NTFS 迁入的文件无法表达"——这是最典型的兼容性事故。
- 规范化形式：以 `/` 起始、`/` 分隔、无 `.`/`..`/空段、无尾部 `/`。
- 保留名清单（`STFS_RESERVED_NAMES`）需覆盖：Windows 设备名（`CON`、`PRN`、`AUX`、`NUL`、`COM1`–`COM9`、`LPT1`–`LPT9`，含带扩展名形式）、NTFS 元数据名（`$MFT`、`$LogFile`、`$Bitmap`、`$Boot`、`$UpCase`、`$Extend`）、本文件系统自身元数据名。

---

## 4. 兼容性策略

### 4.1 六条兼容机制

| 机制 | 做法 | 解决什么 |
| :--- | :--- | :--- |
| 结构体版本化 | 首字段 `struct_size`，只允许尾部追加字段，禁止改序/改宽/复用保留字段 | 新旧调用方互操作 |
| 函数指针表 | 见 §3.2 | 版本共存、符号冲突 |
| 能力位 | `STFS_CAP_*` / `STFS_VOLATTR_*` / `STFS_FEATURE_*`，**未知位必须被忽略** | 向前兼容 |
| 统一操作外壳 | 所有操作走同一信封，热路径只是加速形态 | 新增操作不破坏旧实现 |
| 8 字节对齐 | `STFS_ALIGN8` 统一钉死 | 跨编译器 ABI 差异（§4.2） |
| 错误码负值域 | 便于 `if (rc < 0)`，且不与 errno 正数混用 | 与既有错误处理惯例共存 |

### 4.2 为什么必须强制 8 字节对齐

结构体对齐属于 ABI 的一部分。若放任编译器按成员自然对齐推导，同一结构体在 System V AMD64 与 MSVC/Windows x64 下的 `_Alignof` 可能不同：

```c
typedef struct { uint32_t a, b, c; } probe_t;
/* x86_64 SysV:        _Alignof = 4, sizeof = 12  */
/* MSVC / Windows x64: _Alignof = 8, sizeof = 16  */
```

后果：跨进程共享内存中同一结构体数组的**元素步长不同**，读写错位；且此类错位是**静默**的。本设计统一钉死 8 字节（`STFS_ALIGN8`），消除这一整类风险。

> **实现记录**：此问题在编写期被实际观察到——`stfs_safe_io_result_t` 初稿 `_Alignof` 为 4，其余结构体为 8。统一加固后全部为 8。

### 4.3 错误码分层

| 区段 | 用途 |
| :--- | :--- |
| `-1` – `-11` | 通用 / 生命周期 / 版本协商 |
| `-20` – `-27` | 入参校验 |
| `-40` – `-47` | 路径与命名语义（语义上可映射到 POSIX `ENOENT`/`EEXIST`/`ENOTDIR`…） |
| `-60` – `-63` | 权限与状态 |
| `-70` – `-72` | 空间 |
| `-80` – `-82` | 事务 |
| `-90` – `-92` | 日志与跨文件区 |
| `-100` – `-102` | 恢复与降级链 |
| `-110` – `-111` | 责任主体 |
| `-120` – `-121` | 安全 / 完整性（严重） |
| `-130` – `-134` | 安全路径专属 |

**必须区分的三种"失败"**（这是错误码设计里最关键的一条）：

| 结果类别 | 正确处置 | 对应码 |
| :--- | :--- | :--- |
| 数据未写入 | 可重试 | `STFS_ERR_TIMEOUT` 等通用码 |
| 数据可能写了一半 | 靠 CRC32C 识别并丢弃 | `STFS_ERR_CORRUPT` |
| **数据已写入、完整性不确定** | **不可重试**（重试制造第二次不确定），必须靠 CRC32C 事后核验 + 降级链 | `STFS_ERR_INTEGRITY_UNCERTAIN` / `STFS_ERR_SAFEPATH_APPEND_UNCERTAIN` |

第三类是"主总账校验和不过 → 走副总账"这条恢复路径的**具体成因**，因此它必须有独立错误码，且**不可与通用 I/O 错误合并**。

---

## 5. 资源模型

### 5.1 实体与句柄

| 实体 | 标识 | 说明 |
| :--- | :--- | :--- |
| 卷 | `stfs_handle_t`（`volume_open` 返回） | 一次挂载的实例 |
| 文件 | `stfs_file_id_t` | 卷内稳定，跨重挂载/重启不变 |
| 文件夹 | `stfs_folder_id_t` | 对应一个文件夹日志区 |
| 文件句柄 | `stfs_handle_t` | 打开实例，绑定访问/共享意图 |
| 事务 | `stfs_txn_id_t` | `STFS_TXN_AUTO` 表示自动分配 |
| 快照 / 子卷 | `stfs_snapshot_id_t` / `stfs_subvol_id_t` | |
| 责任主体 | `stfs_subject_t` | 缓存一致性的权威粒度（§8） |

**为什么用句柄而非裸路径**：句柄使"已解析路径"这一昂贵结果可被复用（配合 `dir` + `component` 参数避免重复解析），也避免 TOCTOU。

### 5.2 为什么 ID 要带世代

`stfs_id_version_t { id, gen }`：仅有 ID 会在 ID 复用后造成**缓存误命中**——一个已删除的文件 ID 被新文件复用时，旧缓存条目会"看起来有效"。带世代可彻底消除。

### 5.3 物理位置模型

API 中出现的物理位置类型：

- **簇号**（`stfs_cluster_t`，u32）：区间为半开 `[start, start + count)`，按簇对齐。
- **LBA**（`uint64_t`，扇区为单位）：仅用于安全路径与坏道报告（`uint64_t lba` + 扇区计数），因为固件层与 S.M.A.R.T. 都以扇区为单位。
- **extent**：由 `stfs_subject_t` 的 `Extent` 主体表达（`a` = 起始簇，`b` = 簇数）。

**统一单位表**：路径 = UTF-8 字节串（长度显式）；时间 = 纳秒（i64，Unix epoch）；容量 = 字节（u64）；偏移 = 簇号（u32）；比例 = **万分比整数**（0–10000）。

> 比例刻意不用浮点：浮点在不同平台/编译器下的舍入差异会让"阈值"这类规范变得不可复现。

---

## 6. 契约层（L2）核心设计

### 6.1 统一操作外壳

所有跨进程操作走同一个信封（`stfs_envelope_t`，**48 字节头** + 变长载荷），响应走 `stfs_reply_head_t`（**40 字节**）+ 受影响主体列表。

**为什么统一外壳**：热路径不是"另一套接口"，而是同一语义的**零拷贝 + 批量化形态**。这样新增操作只需分配操作码，不会破坏旧实现，也不会有"两套语义需要同步维护"的漂移。

**操作码按平面分组**（高 8 位为平面号），使分发与版本化都可按平面进行：

| 平面 | 范围 | 内容 |
| :--- | :--- | :--- |
| 0x01 | 生命周期 | 卷打开/关闭/查询/刷新 |
| 0x02 | 文件数据 | 打开/关闭/读/写/定位/截断/取属性/设属性/ioctl |
| 0x03 | 目录 | 枚举/创建/删除/重命名/链接/程序标记 |
| 0x04 | 事务 | 开始/提交/回滚/检查点 |
| 0x05 | 快照 / 子卷 | 创建/销毁/列举/克隆 |
| 0x06 | 维护 | fsck/整理/压缩/回收/事件/坏道/健康/进度 |
| 0x07 | 责任主体 | 查询/世代映射/失效/冻结/移交 |
| 0x08 | 窗口 | 开始/提交/状态 |
| 0x09 | 引导 | 引导表/交接/阶段 |
| 0x0A | 安全路径 | 扇区读写/校验/总账解析/引导表解析/内核读/事件追加 |

### 6.2 卷与文件

关键签名（完整定义见 `stfs.h`）：

```c
stfs_status_t volume_open(const stfs_volume_open_options_t *opts,
                          stfs_handle_t *out_volume,
                          stfs_volume_info_t *out_info);

stfs_status_t file_open(stfs_handle_t volume,
                        const stfs_file_open_options_t *opts,
                        stfs_handle_t *out_handle,
                        stfs_file_attrs_t *out_attrs,
                        uint32_t *out_created);
```

**设计要点**：

1. **`volume_open` 同时返回 `impl_caps` 与 `vol_attrs`**，二者必须分开表达：
   - `STFS_CAP_BOOT` = "此实现具备引导能力"（**实现属性**）
   - `STFS_VOLATTR_BOOTABLE` = "此卷可引导"（**卷属性**，挂载时探测得出）
   
   混淆二者是这类设计最常见的兼容性事故来源：同一块盘换台机器就会行为不一致。
2. **`features_ignored`**：调用方请求了但被忽略的特性位必须回报，使**降级可见**，而不是静默忽略。
3. **`file_id` 优先于路径解析**：已知 ID 时跳过路径查找，这是热路径的关键优化点。

### 6.3 读写：IO 向量与偏移

```c
typedef struct stfs_buffer_segment { uint64_t offset, length; } stfs_buffer_segment_t;

stfs_status_t file_read(const stfs_read_options_t *opts, stfs_read_result_t *out);
stfs_status_t file_write(const stfs_write_options_t *opts, stfs_write_result_t *out);
```

**四处刻意的设计选择**：

1. **段用"偏移"而非"指针"**（`base` + `offset`）：同一份签名既可用于本地调用，也可用于跨进程共享内存，且天然满足安全路径"零分配"约束。
2. **`verify` 显式化**（`STFS_VERIFY_NONE`/`CRC32C`/`CRC32C_AND_REPAIR`）：把"读校验"从隐式行为变成显式策略，并让"写入触发修复"（设计稿 §11.2）成为可选路径。
3. **`ReadResult.affected` / `WriteResult.affected` 返回受影响主体**：这是缓存一致性契约的落地——**变更类操作必须声明"我影响了哪些主体"**，否则热路径只能保守地大面积丢弃缓存，最小责任主体的设计就白做了。
4. **`WriteResult.migrated` + `new_subject`**：块内迁移或 extent 拆分（设计稿 §5.2）会改变主体归属，必须显式回报，否则调用方持有的旧主体会失效而不知情。

### 6.4 目录与程序标记

```c
typedef struct stfs_dir_entry {
    const char    *name;      /* UTF-8，非 NUL 终止；长度见 name_len */
    uint32_t       name_len;
    stfs_subject_t subject;   /* ← 精确缓存键 */
    uint32_t       program_folder;
    /* ... */
} stfs_dir_entry_t;
```

**要点**：

- **`name` 非 NUL 终止**（配 `name_len`）：允许名称含 NUL 以外的任意合法字节序列，且与 WTF-8 兼容。
- **每条目录项携带自己的 `subject`**：这正是设计稿 §6.1"翻译层读取子文件夹偏移时，同一簇内顺手拿到类型标记"的 API 表达——调用方据此做**按主体的精确缓存填充**，而不是整目录粗粒度失效。
- **`dir_create` 的 `program_folder_set`/`program_folder` 两参数分离**：区分"未指定（继承父级）"与"显式设为 false"。三态而非二态，因为设计稿 §6.1 明确"程序文件夹下的子文件夹默认继承，可显式覆盖"。

### 6.5 事务、检查点、快照、子卷

```c
stfs_status_t txn_begin(stfs_handle_t volume, uint32_t scope,
                        uint64_t max_bytes, stfs_txn_id_t *out_txn);
stfs_status_t txn_commit(stfs_txn_id_t txn, uint32_t sync,
                         stfs_seq_t *out_commit_seq,
                         stfs_subject_t *affected, uint32_t *affected_count);
```

- **`scope` 区分单文件 / 多文件 / 元数据 / 结构变更**：多文件事务可能进入跨文件区（设计稿 §4.1），这是影响延迟与恢复路径的**语义差异**，必须在 API 上可见。
- **`txn_commit` 返回 `commit_seq`**：这是缓存基准点。调用方据此判断"我的缓存是基于哪个提交状态的"。
- **`out_commit_seq` + `affected` 二者必须同时返回**：前者给出全局基准，后者给出精确裁剪范围。只有前者会导致失效风暴，只有后者无法判断陈旧性。

### 6.6 引导（条件能力）

**引导流程仅在本卷承担系统引导时采用**（裁定 9）。因此：

- 引导相关 API 独立成 `boot_*` 一组，**不出现在核心卷/文件操作里**。
- `stfs_boot_stage_t` 的第四值 `NOT_BOOT_VOLUME = 255` 让"数据盘"成为**显式状态**，而不是"引导相关调用会失败"这种隐式约定。
- `MountFlag.MOUNT_AS_BOOT_VOLUME` 用于显式声明意图；但**卷是否真的可引导由挂载时探测 `STFS_VOLATTR_BOOTABLE` 得出**，二者不可互相替代。

### 6.7 可引导卷的卷级不变量：内核文件豁免迁移

**问题**：设计稿 §6.2 允许大文件独立成块，§8.2 允许块级整理"更新父日志偏移"。若内核文件也被迁移，则下次冷启动时阶段一按总账记载的 LBA 直读会读到**已蒸发或已复用的块**。

**结论（本设计采用的方案）**：**可引导卷上，引导文件表所指的文件豁免物理迁移**，且这是**卷级不变量**，不是调用方可选项：

```c
typedef struct stfs_defrag_options {
    /* ... */
    /* 允许迁移"内核文件"。
     * 可引导卷上此值被强制为 0（卷级不变量）。 */
    uint32_t allow_kernel_file_move;
} STFS_ALIGN8 stfs_defrag_options_t;
```

**为什么选这个方案**（对比另外两种）：

| 方案 | 固件侧新增逻辑 | 失败面 | 结论 |
| :--- | :--- | :--- | :--- |
| **内核文件豁免迁移**（采用） | 零 | 最小：仅一条约束 | ✅ |
| 迁移后同步回写总账 | 需要校验总账 + 处理部分写入 | 中：回写本身可能遇到"完整性不确定" | 备选 |
| 引导表改指间接层 | 需要多一次跳转解析 | 大：固件侧引入新结构 | 不采纳 |

好处是数据盘完全不受此约束限制——只在可引导卷上多一条约束，块级整理逻辑不必全局变复杂。

### 6.8 写路径宿主分配回调通道（v1.6.0 追加，MINOR）

**缺口**：簇分配器的唯一所有者是实现侧的块层（包 `70`），而实现侧的挂载上下文是**调用方提供内存**的（零动态分配纪律）——它没有地方安放"谁来分配/释放簇"与"时钟"。后果是：经 API/装配面打开卷的消费者**只能读、不能写**（工具侧能写，是因为它直接绑定了内部面）。API **不接管**分配策略，只把**回调通道**交还调用方。

**结构要点**（`stfs_host_alloc_fns_t`，按本仓"首字段 `struct_size`"惯例版本化）：

| 字段 | 语义 |
| :--- | :--- |
| `struct_size` | 结构体版本化；调用方填 `sizeof`，实现侧据此判断哪些字段可见 |
| `cookie` | 调用方上下文指针，原样回传；API **不解释**其内容 |
| `alloc_clusters(cookie, count, purpose, out_cluster)` | 申请 `count` 个簇；成功时写 `*out_cluster`，失败返回 `STFS_ERR_*`（含空间不足） |
| `free_clusters(cookie, cluster, count)` | 归还自 `cluster` 起的 `count` 个簇 |
| `now_ns(cookie)` | 单调纳秒时钟，供实现侧打时间戳 |

接入点是 `stfs_volume_open_options_t.host_alloc`（v1.6.0 **尾部追加**，`stfs_volume_open_options_t` 80 → **88**）。

**NULL 语义**：`host_alloc = NULL` ⇒ **只读挂载**，这是**合法**形态而非错误；写路径如实返回 `STFS_ERR_NOT_SUPPORTED`。**实现侧绝不自建分配器**——那会造出第二个分配器所有者，破坏包 `70` 的单一所有权 ⇒ 故"无回调"与"只读"在此是同一件事。

**fail-closed 语义**：一旦提供了 `host_alloc`，校验不通过就**报错**，**绝不静默退回只读**：

| 情形 | 返回 |
| :--- | :--- |
| `struct_size` 小于实现侧所需 | `STFS_ERR_INVALID_ARG` |
| 缺 `alloc_clusters` 或缺 `free_clusters` | `STFS_ERR_INVALID_ARG` |
| 适配器装不下调用方的 `ctx_storage`/`ctx_size` | `STFS_ERR_INVALID_ARG` |

理由：静默降级在此**不可见**——调用方以为自己拿到了可写卷，实际每次写都失败；只有挂载期硬失败才能让它当场发现配置错误。

**为什么是 MINOR（ABI 1.5 → 1.6）**：新增一个结构体 + 在既有结构体**尾部**追加一个指针字段 + 函数指针表不动 ⇒ 已有字段偏移与表成员偏移全部不变，旧调用方按其 `struct_size` 继续工作 ⇒ 按本仓变更边界表属 **MINOR**。

**与既有手法一致**：这是继 v1.3.0 `ctx_storage`/`ctx_size`（把 per-volume 上下文**存储**交还调用方）之后**同一手法的第二次应用**——把**能力**（分配/释放/时钟）也交还调用方；装配层把通道适配器落在调用方 `ctx_storage` **尾部**（零全局、零分配，不改 `40` 的冻结布局）。API 由此保持"零全局、零分配、不拥有策略"的立场。

**v1.7.0（MINOR）追加**：宿主接口结构 `stfs_sp_device_t` **56 → 64** 字节——新增 `magic`(u32) 与 `struct_size`(u32) **绑定闸门**，垃圾句柄在入口 **fail-closed 如实拒绝**；旧 **56 B** 描述符因 `struct_size` 不匹配被**如实拒绝**，不静默接受。属宿主接口变更 ⇒ ABI MINOR **1.6 → 1.7**（MAJOR/PATCH 不动）。

---

## 7. 安全路径（L4）规范

### 7.1 五条禁令与后果

| 禁令 | API 后果 |
| :--- | :--- |
| 零动态内存分配 | **所有缓冲区由调用方提供**（`buf` + 容量入参），且**不链接分配器** |
| 零阻塞 | 每次 I/O 带硬性超时 `STFS_SAFEPATH_IO_TIMEOUT_MS = 100` |
| 零递归 | 迭代 + 固定深度上限 `STFS_SAFEPATH_MAX_DEPTH = 16`；长操作拆成"取一步 + 返回续作状态" |
| 零断言 | 所有情况有错误返回路径；无 `assert` |
| 零复杂状态机 | 状态存在**调用方**；游标由调用方持有（`stfs_cursor_t`） |

**为什么这几条必须是编译期常量而不是文档描述**：它们要能被机械核对。`stfs.h` 中已加静态断言：

```c
STFS_STATIC_ASSERT(STFS_SAFEPATH_IO_TIMEOUT_MS == 100, "超时契约必须为 100ms");
STFS_STATIC_ASSERT(STFS_SAFEPATH_MAX_DEPTH == 16, "深度契约必须为 16");
```

**重要的概念区分**：`STFS_SAFEPATH_MAX_DEPTH = 16` 是**调用/结构深度**，与数据分层（顶层/中间层/底层，共 3 层）不是同一个概念。混称会直接导致上限设错。

### 7.2 扇区写入的两段式失败模型

这是安全路径中语义最精细的一处，也是"绝不蓝屏"能否成立的关键。

```c
stfs_status_t (*sector_write)(const stfs_safe_context_t *ctx,
                              const stfs_safe_sector_options_t *opts,
                              stfs_safe_io_result_t *out);
```

**失败流程**（v1.0.1 修正：重试成功**不**返回 STFS_OK——返回值表以 `stfs.h` 为唯一权威）：

```
首次写入成功
  └─→ 返回 STFS_OK（quick_retry_done = 0）

首次写入失败
  └─→ out.quick_retry_done = 1       ← 声明"将进行一次快速重试"
      执行一次最快的最小重试（剥除一切可选环节：无分配、无日志、无状态机）
        ├─ 成功 + 事件登记成功 ─→ 返回 STFS_ERR_SAFEPATH_QUICK_RETRY_DONE
        │     （负值但含义是"写已成功 + 声明重试"；quick_retry_succeeded=1、
        │       supplement_registered=1 —— 补充工作已登记为高优先事件）
        ├─ 成功 + 事件登记失败 ─→ 返回 SAFEPATH_EVENT_LOG_EXHAUSTED /
        │     SAFEPATH_APPEND_UNCERTAIN（写已成功，但存在未登记的完整性缺口；
        │     supplement_registered=0）
        └─ 失败 ─→ 返回终局写错误（TIMEOUT / INTEGRITY_UNCERTAIN /
                    DEVICE_WRITE_PROTECTED / CORRUPT）—— 仅此情形写未生效
```

**四条必须遵守的规则**：

1. **防双写铁律**：除"两次均失败"外，写已生效——调用方在**任何**非 STFS_OK 返回下都**不得重发同一写请求**（重发会造成双写）。收到 `QUICK_RETRY_DONE` 后应当做的是排空高优先事件，而不是重写。
2. **"声明重试"必须是返回值的一部分，不能只写日志。** 安全路径无复杂状态机，调用方是唯一能记住此事的人。沉默重试会违反"每次调用独立、状态在调用方"。
3. **快速重试不得成为可关闭选项。** `allow_quick_retry` 为保留字段（必须传 1）——若允许关闭，就等于允许"重试策略"这一策略进入安全路径，与 §2.3 的分层原则冲突。
4. **"数据已写入、完整性不确定"必须独立成码且不可重试。** 重试会制造第二次不确定。

### 7.3 唯一的状态例外：事件追加

`event_append` 是安全路径中**唯一**偏离"每次调用独立"的操作，因此它在头文件与文档中都被**显式列为例外**：

> 规范里最危险的不是例外本身，而是没被写明的例外。

| 情形 | 返回 | 语义 |
| :--- | :--- | :--- |
| 成功 | `STFS_OK` | 事件已持久登记 |
| 借用了紧急保留空间 | `STFS_OK` + `borrowed_emergency = 1` | **缺口可见性优先于空间紧张** |
| 事件区（含紧急空间）满 | `STFS_ERR_SAFEPATH_EVENT_LOG_EXHAUSTED` | **终局** |
| 追加失败 | `STFS_ERR_SAFEPATH_APPEND_UNCERTAIN` | **终局，不可重试**；数据已写入但完整性不确定 |

**绝不静默丢弃高优先事件**。宁可让写入失败并如实返回错误。

**入参 → 盘上记录的映射契约（v1.0.1 补）**：事件记录定长 64 B，而 `SafeEventAppendOptions` 入参结构为 72 B——二者不是同一物。映射如下（权威布局由开发包 20 的 `stfs_disk_layout.h` 静态锁定）：

| 入参字段 | 盘上处置 |
| :--- | :--- |
| `kind` / `subject`（40 B 全量）/ `offset` | 原样落盘 |
| `length` | 截为 uint32 落盘（更大范围以 subject.a/b 为准） |
| `occurred_ns` | **不落盘**——排空时由上层重新计时 |
| `struct_size` | 不落盘（调用形态字段） |

**为什么由安全路径自行登记（而非返回标记让上层登记）**：若由上层登记，则存在"重试成功 → 上层登记前断电"的窗口，这个事实会**永久丢失**——而它恰恰是数据完整性缺口。安全路径复用已有的写扇区能力追加一条定长记录，并不引入新能力，却闭合了这个窗口。

---

## 8. 责任主体与缓存一致性

### 8.1 最小责任主体：缓存一致性的唯一权威粒度

```c
typedef struct stfs_subject {
    uint32_t   kind;   /* stfs_subject_kind_t */
    uint64_t   a;      /* kind 相关 */
    uint64_t   b;      /* kind 相关 */
    stfs_gen_t gen;    /* 世代号 */
} STFS_ALIGN8 stfs_subject_t;   /* 40 字节, _Alignof 8 */
```

**核心规则**：任何缓存条目的有效性**只由 `(kind, a, b) + gen` 决定**，**不由卷级或全局事务号决定**。

由此，"失效风暴"不是靠约定去压制，而是**结构上不可能发生**：一次变更只失效它实际触及的主体。

### 8.2 世代号式失效 vs 列表式失效

| | 列表式 | **世代号式（采用）** |
| :--- | :--- | :--- |
| 校验方式 | 匹配通知清单 | 比较版本号 |
| 漏收通知 | **永久陈旧** | 下次查询即发现不一致 |
| 重复通知 | 需去重 | 无副作用 |
| 乱序送达 | 可能误判 | 无影响 |
| 重放 | 危险 | 安全 |

因此失效通知**幂等、可丢失、可乱序、可重放**——这把"有序性/原子性"从必须遵守的契约降级为实现的自然结果：

```c
typedef struct stfs_subject_invalidate_options {
    stfs_seq_t since_seq;   /* 变更序号（单调），接收方据此判定重复通知 */
    const stfs_subject_t *subjects;
    uint32_t subject_count;
} STFS_ALIGN8 stfs_subject_invalidate_options_t;
```

### 8.3 主体划分（6 类 + 2 类辅助）

| 被缓存的事实 | 主体 | `a` | `b` |
| :--- | :--- | :--- | :--- |
| 文件元数据 / inode / 簇映射 | `FILE` | FileId | 0 |
| 目录列表 / 子文件夹偏移 | `FOLDER_LOG` | FolderId | 0 |
| 类型标记（普通/程序） | `PARENT_LOG_ENTRY` | FolderId | 条目下标 |
| 块空闲池、extent 归属、预留量 | `EXTENT` | 起始簇 | 簇数 |
| 坏的 / 待处理扇区 | `BAD_SECTOR_SHARD` | 分片号 | 0 |
| 跨文件区条目 | `CROSSFILE_ENTRY` | 条目序号 | 0 |
| （辅助）延后事件队列条目 | `DEFERRED_EVENT` | 事件序号 | 0 |
| （辅助）卷级结构变更 | `VOLUME` | — | — |

**`VOLUME` 主体的使用约束**：仅用于挂载/卸载等**整卷结构变更**，**不可**用于常规变更——否则会把最小责任主体的设计退化回全局失效。头文件中已以注释形式写明该约束。

**"空间水位、紧急保留量"不设主体**，因为它们必须全局精确，不可缓存。

### 8.4 升降层：冻结 + 预算制转换

```c
typedef enum stfs_subject_state {
    STFS_SUBJECT_STATE_ACTIVE     = 0,  /* 可读写，缓存可直接信任 */
    STFS_SUBJECT_STATE_FROZEN     = 1,  /* 拒绝新写入；缓存按 map 转换或丢弃 */
    STFS_SUBJECT_STATE_CONVERTING = 2,  /* 预算内增量转换，可中断续作 */
    STFS_SUBJECT_STATE_DEAD       = 3   /* 必须整体丢弃 */
} stfs_subject_state_t;
```

**冻结语义（必须严格执行）**：进入 `FROZEN` 后**不再接受任何新增**，新写入必须返回 `STFS_ERR_SUBJECT_FROZEN`，**不得静默接受**。

> 理由：若静默接受，就会出现两个都"看起来有效"的主体。这是这一类设计里最坏的情况——缓存无法判断该信谁，且不会报错。

**转换策略（"旧缓存能快速转换就全部转换，转不了的放到下一个窗口期"）**：

```c
typedef struct stfs_subject_map {
    stfs_subject_t old_subject;
    stfs_subject_t next_subject;  /* a/b 为 0 且 gen 为 0 ⇒ 只能整体丢弃 */
    uint32_t       state;
    uint64_t       cursor;        /* 转换断点：支持中断续作，不要求从头来 */
} STFS_ALIGN8 stfs_subject_map_t;
```

- **预算制**：`window_options.convert_budget` 限定单窗口转换条目数（可观察、可测试）。
- **可中断续作**：`cursor` 支持转换被打断后从断点继续。
- **无法转换者显式降级为"整体丢弃"**，而不是留下不确定状态。

---

## 9. 窗口与移交裁定

### 9.1 两个必须分开的事实

```c
typedef struct stfs_subject_query_result {
    uint32_t crossed_half;  /* 已越过半数：仅具备移交资格 */
    uint32_t handed_over;   /* 已实际移交：权威方已切、世代已递增 */
    uint32_t authority;     /* 当前权威方 */
    uint32_t progress;      /* 0..10000 万分比 */
} STFS_ALIGN8 stfs_subject_query_result_t;
```

**"过半是判定条件的来源，窗口是执行时机；两者解耦。"**

| 事实 | 含义 | 谁读它 |
| :--- | :--- | :--- |
| 已越过半数（`crossed_half`） | 具备移交资格 | 窗口调度器 |
| 已移交（`handed_over`） | 世代已递增 | 缓存校验、读路径 |

**关键后果**：世代号在**移交完成时**递增，**不在越线时递增**。越线之后、窗口之前的这段时间里，权威方**仍然是源侧**——尽管多数条目已在目标侧。这不是瑕疵，而是正确语义：在移交完成前，源侧仍是唯一可校验的权威。

### 9.2 条目级生效 vs 窗口：正确的粒度

**"搬运完成即按可生效最大范围生效，窗口化只处理模糊地带。"**

| 部分 | 判定性 | 生效时机 |
| :--- | :--- | :--- |
| 已完成搬运的条目 | 确定 | **立即**，按可生效的最大范围逐条生效 |
| 归属不明确的条目（模糊地带） | 不确定 | 窗口边界统一裁定 |

**单调安全推进规则**：每个条目一旦可判定就生效，**绝不因为同一批里还有别的不确定条目而被连坐推迟**。这同时消除了"永远停在 40% 就永不生效"的隐患——已搬完的那部分本来就是生效的。

由此：**窗口不是生效的必要条件，只是歧义消解器。**

### 9.3 空窗口必须完全无操作

```c
/* window_result.handed_over_count == 0 ⇒ 空窗口 */
```

**空窗口必须是完全无操作**——**不递增任何世代、不产生任何失效**。否则每个窗口边界都会造成一次无意义的缓存失效风暴，而窗口间隔是 30–60 分钟（设计稿 §9.3），这意味着每小时一次全量失效。

### 9.4 归属判定的权威不对称层级

**"倾向目标侧，源侧在此时只做操作辅证。"**

| 证据组合 | 判定 |
| :--- | :--- |
| 目标侧"已确认接收" | **完整证明**，可单独确立归属 |
| 源侧未抹除 + 目标侧已确认 | **判归目标侧，即刻生效**（源侧未抹除不构成反对证据） |
| 源侧存在 + 目标侧无确认 | 源侧记录**不足以立权**，条目落入模糊地带，交窗口裁定 |

这与设计稿 §4.2 恢复表**逐行自洽**——该表本就是这条不对称规则的表格化表达：

| 跨文件区状态 | 文件夹日志状态 | 恢复动作 | 本设计的解释 |
| :--- | :--- | :--- | :--- |
| 无条目 | 无条目 | 跳过 | 无证据 |
| 待分发 | 无条目 | 重新分发 | 源侧独有，不足立权 |
| 分发中 | 有条目 | 继续完成分发 | 目标侧权威 |
| 转移完成 | 有条目 | 跳过，等待回收 | 目标侧权威 |
| 分发中 | 无条目 | 回滚分发标记 | 源侧辅证不足以立权 |

**移交执行的三个要求**：

1. **条件性原子操作**（典型 CAS：`if 仍具备资格 then 切换权威方并递增目标世代`），执行前后归属可判定、可重放。
2. **空窗口无操作**（§9.3）。
3. **移交动作本身留痕**，以便崩溃恢复回答"上一次成功移交发生在哪个窗口"——否则无法判断权威方。

### 9.5 窗口 API

```c
stfs_status_t window_begin(stfs_handle_t volume,
                           const stfs_window_options_t *opts,
                           uint64_t *out_window_id);
stfs_status_t window_commit(stfs_handle_t volume, uint64_t window_id,
                            stfs_window_result_t *out);
```

`stfs_window_result_t` 同时给出 `handed_over_count`、`converted_entries`、`deferred_entries`、`mutated_subjects`，使"本次窗口做了什么、还剩什么"完全可观察。

---

## 10. 延后完成事件（高优先待办）

### 10.1 事件化 + 高优先标记 + 优先完成

| 要求 | 实现 |
| :--- | :--- |
| 事件化（非回调/内存标志） | 跨崩溃存续——重试成功但补充未做的窗口恰是最易断电的窗口 |
| 高优先标记 | `STFS_EVENT_IS_HIGH_PRIORITY(k) ⇔ (k & 1)`，与常规待办同队列不同优先级 |
| 优先完成 | `EventDrainResult.high_priority_backlog` 暴露积压量 |
| 可观察 | 若不暴露积压量，"高优先"只是一句无约束的口号，没人能验证 |

```c
typedef enum stfs_event_kind {
    STFS_EVENT_QUICK_RETRY_SUPPLEMENT_PENDING = 1,  /* 高优先（低位为 1） */
    STFS_EVENT_APPEND_UNCERTAIN_PENDING       = 3,  /* 高优先 */
    STFS_EVENT_CROSSFILE_DISTRIBUTION_PENDING = 4,
    STFS_EVENT_RESERVE_RECLAIM_PENDING        = 6,
    STFS_EVENT_DEFRAG_PENDING                 = 8,
    STFS_EVENT_BAD_SECTOR_MIGRATION_PENDING   = 10
} stfs_event_kind_t;
```

**"低位为 1 即高优先"这一约定的好处**：它是**可编译期核对**的，而不是一张需要人记住的清单：

```c
STFS_STATIC_ASSERT(STFS_EVENT_IS_HIGH_PRIORITY(STFS_EVENT_QUICK_RETRY_SUPPLEMENT_PENDING), ...);
STFS_STATIC_ASSERT(!STFS_EVENT_IS_HIGH_PRIORITY(STFS_EVENT_DEFRAG_PENDING), ...);
```

### 10.2 溢出行为

**高优先队列是有限资源，必须定义溢出行为。** 本设计的取向：**宁可让写入失败并如实返回错误，也不静默丢弃高优先事件**。静默丢弃会同时破坏两条承诺（"缺口可见"与"高优先必定完成"）。

事件区容量不足时**允许借用紧急空闲空间**（设计稿 §7.3），因为"缺口不可见"比"空间紧张"危害大一个量级；若连紧急空间也不可用，则返回 `STFS_ERR_SAFEPATH_EVENT_LOG_EXHAUSTED`。

---

## 11. 引导流程（条件能力）

### 11.1 三阶段状态机

```
阶段一：UEFI 固件
  └── 加载 EFI 驱动
  └── 读主总账 → 读引导文件表 → 读内核文件
  └── 加载内核到内存，跳转执行
阶段二：内核初始化
  └── EFI 驱动保留为只读转发层
阶段三：系统启动完成
  └── 用户态高级驱动加载
  └── 所有文件操作走高级驱动
```

| 阶段 | 服务者 | 能力 | 权威方 |
| :--- | :--- | :--- | :--- |
| 一 `FIRMWARE` | EFI 驱动 | 只读、单线程、无用户态 | EFI 驱动 |
| 二 `KERNEL_INIT` | EFI 驱动（只读转发层） | 只读转发 | EFI 驱动 |
| 三 `ADVANCED_DRIVER` | 用户态高级驱动 | 全功能读写 | 高级驱动（交接后） |

### 11.2 阶段转移是所有权交接

**阶段三不能只是"加载了就接管"**，必须有原子交接动作：

```c
stfs_status_t boot_handover(stfs_handle_t volume,
                            const stfs_boot_handover_options_t *opts,
                            stfs_boot_handover_result_t *out);
```

- **只允许推进，不允许回退**（`target` 必须 ≥ 当前阶段）。
- **交接时递增卷级世代**（`volume_gen`），使所有缓存整体失效一次。
- **EFI 侧元数据缓存整体作废**：阶段二只允许**无缓存直读**。这彻底消除陈旧窗口——否则会出现"EFI 转发层返回陈旧元数据而高级驱动已改写元数据"的情形，即热路径返回陈旧数据的翻版。代价是阶段二每次读都要过总账/日志，但阶段二本身是短暂时段，值得。

### 11.3 引导路径必须零恢复依赖

阶段一只有：主总账 → 引导文件表 → 内核文件。**绝不能依赖用户态恢复流程**（重放、检查点、跨文件区分发都需要用户态）。

因此对 EFI 侧 API 的硬性能力上限：

- 总账的校验和验证与副总账降级（设计稿 §9.1 前两级）必须能在**纯固件环境、无分配器、无日志重放**下完成。
- `ledger_parse` / `boot_table_parse` 必须在**固定偏移 + 固定结构体 + 校验和**的前提下工作，不得要求扫描或重建索引。
- `from_secondary` 字段显式表达"已从主总账降级到副总账"，使固件侧也能如实上报。

---

## 12. 数据面（L3）：共享内存 ring 与批量提交

### 12.1 内存布局

| 结构 | 大小 | 说明 |
| :--- | :--- | :--- |
| `stfs_ring_header_t` | **64** 字节 | 恰好一个缓存行，避免头部跨行 |
| `stfs_ring_slot_t` | **128** 字节 | 槽位头部 |
| 槽位载荷 | **3968** 字节 | `4096 − 128` |
| 槽位总计 | **4096** 字节 | 整页，便于按页映射 |

```c
STFS_STATIC_ASSERT(sizeof(stfs_ring_slot_t) + STFS_RING_PAYLOAD_MAX == STFS_RING_SLOT_SIZE, ...);
STFS_STATIC_ASSERT(sizeof(stfs_ring_header_t) == 64, ...);
STFS_STATIC_ASSERT(STFS_RING_SLOT_SIZE % _Alignof(stfs_ring_slot_t) == 0, ...);  /* 数组步长 */
```

最后一条断言尤其重要：若槽位大小不能被槽位对齐整除，**生产者与消费者会错位**。

### 12.2 槽位状态机：唯一的同步点

```c
typedef enum stfs_slot_state {
    STFS_SLOT_FREE      = 0x00,  /* 空闲，可被生产者占用 */
    STFS_SLOT_WRITING   = 0x01,  /* 内容不完整，不可读 */
    STFS_SLOT_COMMITTED = 0x02,  /* 内容完整可见 */
    STFS_SLOT_ACKED     = 0x03,  /* 消费者已确认消费 */
    STFS_SLOT_ABORTED   = 0xFE   /* 生产者已回退，内容不可读 */
} stfs_slot_state_t;
```

**正确性前提（必须写进实现注释）**：

1. **只有 `state == COMMITTED` 的槽位才是可见的已提交结果**；`COMMITTED` 之前的内容一律不可读。这不是优化，是防止读到撕裂的元数据。
2. 生产者以 **release 语义**发布 `COMMITTED`；消费者以 **acquire 语义**读取。
3. `acked_seq` **可跳跃**：批量提交允许乱序完成，因此 `acked_seq` 是"已确认的最高序号"而非"连续的确认数"。

### 12.3 客户端 API

```c
uint64_t window_id;  /* ... */
/* 对应 index.d.ts 的 BatchBuffer */
submit(envelope) -> Seq   /* 提交一批操作 */
poll(seq) -> Reply | null /* 非阻塞读取响应 */
ack(seq)                  /* 推进 acked_seq，释放槽位 */
outstanding() -> count    /* 背压 */
```

**为什么热路径也用同一个 `Envelope`**：热路径不是另一套接口，而是同一语义的零拷贝 + 批量化形态。否则"两套语义同步维护"的漂移是必然的。

---

## 13. 并发、崩溃一致性与保证等级

> ✅ **v1.2.0 追认**：本节两条原本是**推断**（设计稿未明确给出并发模型与锁粒度），
> 现已由实现侧落地并逐条验收 ⇒ **转为规范**。追认依据：L3 的"单生产者 / 单消费者 ring"
> 与"只有 `COMMITTED` 槽位可见"已落地并验收（实现仓 `80/test/test_ring.c`；`AC-80.7` **顺序半**、
> `AC-80.9`、`AC-80.10`）；L4 的五条禁令本就是**编译期常量**；L2 的事务/检查点语义已落地（`40`/`50`）。
> **仍未追认的只剩**：`AC-80.7` 的**并发半**与 `AC-80.8` 的**弱内存序** —— 必须在弱内存序架构
> （如 ARM）上验，x86_64 通过**不构成证据**；这属真机/人工项，见 §18.4。

### 13.1 并发模型（v1.2.0 已追认）

| 层 | 模型 | 理由 |
| :--- | :--- | :--- |
| L4 安全路径 | **单线程、无锁** | 零复杂状态机；运行于固件/早期内核，无调度器保证 |
| L3 数据面 | 单生产者 / 单消费者环形队列 | ring 语义即如此；多生产者需另加原子分配协议 |
| L2 契约层 | 多客户端、按主体并发 | 最小责任主体天然是**并发控制单元** |

**值得指出的一点**：最小责任主体同时解决了"保护域"问题——每个主体可以有独立的持有者/所有者，权限检查因此可以是**按主体**的，而不需要一把全局锁。这是责任最小化原则的一个顺带收益。

### 13.2 崩溃一致性保证等级（v1.2.0 已追认）

| 操作类别 | 保证 |
| :--- | :--- |
| 单文件写（`TXN_SCOPE_FILE`） | 原子：要么全可见，要么全不可见 |
| 多文件写（`TXN_SCOPE_MULTI_FILE`） | 原子，但**可能进入跨文件区**（延迟更高） |
| 目录重命名（`TXN_SCOPE_STRUCTURAL`） | 原子（这是 POSIX 与 Win32 都要求的语义） |
| 元数据 + 数据（`TXN_SCOPE_METADATA`） | 默认等级 |
| 快照创建 | 原子 |
| 后台操作（分发、整理、回收） | **非原子、可中断、可续作**；崩溃后由恢复流程接管 |

### 13.3 陈旧性的边界（哪些缓存可以信）

由"最小责任主体 + 世代号"推出的唯一判据：

> 缓存条目 `(subject, gen)` 有效 ⇔ `subject.gen` 未变 **且** 该条目仅由**已提交事务**产生。

设计稿 §6.4 "缓存只缓存已提交事务的元数据"与此一致。**卷的 `mounted_at_seq` 作为全局基准点**，用于判断"我的整体视图是否已经过时到需要整体重整"（而非用于逐个条目校验）。

---

## 14. OS 集成映射（L3 之外）

### 14.1 Windows（WinFsp / Dokany）

| Win32 语义 | StFS 映射 | 注意点 |
| :--- | :--- | :--- |
| `CreateFile` | `file_open` | `FILE_SHARE_*` ↔ `STFS_SHARE_*`；`OPEN_ALWAYS` 等区分用 `flags` |
| `ReadFile` / `WriteFile` | `file_read` / `file_write` | 段模型可直接映射 |
| `GetFileInformationByHandle` | `file_get_attr` | `ntfs_attrs` 裸透传 |
| `FindFirstFile` / `FindNextFile` | `dir_enum` + `stfs_cursor_t` | 游标由调用方持有 |
| `MoveFileEx` | `dir_rename` | `on_conflict` ↔ `MOVEFILE_REPLACE_EXISTING` |
| `DeviceIoControl` | `file_ioctl` | 操作码命名空间需按 GUID 划分 |
| IRP 缓存 | 翻译层缓存 | 必须遵循 §8 主体失效规则 |
| 设备名 `CON`/`NUL`/`COM1`… | `STFS_RESERVED_NAMES` | 必须在路径校验层拦截 |
| 大小写不敏感查找 | `STFS_CAP_CASE_INSENSITIVE` + `VolFeature` | 需同时支持**保留大小写**（`CASE_PRESERVING`） |
| 备用数据流（ADS） | 未在本次范围 | ⚠️ 若需兼容 msi/浏览器等，需列入后续 |

### 14.2 POSIX

| POSIX 语义 | StFS 映射 | 注意点 |
| :--- | :--- | :--- |
| `open` / `O_CREAT` / `O_EXCL` / `O_TRUNC` | `file_open` + `FileFlag` | |
| `unlink` 后仍可读 | `STFS_FILE_FLAG_DELETE_ON_CLOSE` | 延迟释放语义（设计稿 §7.3）天然支持 |
| `read` / `pread` / `write` / `pwrite` | `file_read` / `file_write`（显式 `offset`） | |
| `stat` / `fstat` | `file_get_attr` | 需映射到 `struct stat`（注意：**不**复用该名称） |
| `readdir` | `dir_enum` | |
| `rename` | `dir_rename` | 原子性见 §13.2 |
| `link` / `symlink` | `dir_link` | `symbolic` 参数区分 |
| `fsync` / `fdatasync` | `volume_flush` | `sync` 参数区分 |
| `ftruncate` | `file_truncate` | |
| `errno` 映射 | `Err` 负值域 → 正值 errno | 需一张固定映射表 |
| 稀疏文件 | 需确认是否支持 | ⚠️ 未在本次范围 |

**errno 映射示例**：`STFS_ERR_NOT_FOUND → ENOENT`、`ALREADY_EXISTS → EEXIST`、`NOT_DIR → ENOTDIR`、`IS_DIR → EISDIR`、`DIR_NOT_EMPTY → ENOTEMPTY`、`ACCESS_DENIED → EACCES`、`READ_ONLY → EROFS`、`NO_SPACE → ENOSPC`、`BUSY → EBUSY`、`CROSS_VOLUME → EXDEV`、`NAME_INVALID → EINVAL`、`PATH_TOO_LONG → ENAMETOOLONG`。

### 14.3 UEFI（EFI 驱动）

| 设计稿要求 | StFS 映射 |
| :--- | :--- |
| `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL` | 由 EFI 驱动实现，内部转调 L4 安全路径 |
| `OpenVolume()` | `ledger_parse` → 得到根日志区 |
| `Open()` | L4 只读路径解析（固定深度 ≤ 16） |
| `Read()` | `kernel_read` / `sector_read` |
| 复用"主总账 → 引导文件表 → 内核文件" | `ledger_parse` → `boot_table_parse` → `kernel_read` |

**能力上限**：只读、单线程、零分配、零递归、100ms 硬超时。**不属 L4 域的操作返回 `STFS_ERR_SAFEPATH_FORBIDDEN`**。

---

## 15. 常量与布局（已编译验证）

以下数值**不是文档描述，而是编译期断言锁定的事实**。验证程序：[`verify/verify_layout.c`](verify/verify_layout.c)、[`verify/verify_align.c`](verify/verify_align.c)；编译方式见 §17。

### 15.1 规范常量

| 常量 | 值 | 性质 |
| :--- | :--- | :--- |
| `STFS_ABI_MAJOR` / `STFS_ABI_MINOR` | 1 / 2 | 版本（`v1.1.0` 起为 1.2：尾部追加了副本地址，见 §15.3 与 [CHANGELOG.md](CHANGELOG.md)） |
| `STFS_SAFEPATH_IO_TIMEOUT_MS` | **100** | 契约 |
| `STFS_SAFEPATH_MAX_DEPTH` | **16** | 契约（调用深度，非数据分层） |
| `STFS_SAFEPATH_EVENT_SIZE` | **64** | 契约（定长事件记录；入参结构与盘上记录的映射契约见 §7.3） |
| `STFS_RING_SLOT_SIZE` | **4096** | 契约 |
| `STFS_RING_SLOT_HEADER_SIZE` | **128** | 契约 |
| `STFS_RING_PAYLOAD_MAX` | **3968** | 派生 |
| `STFS_PATH_MAX_BYTES` | 32768 | 契约 |
| `STFS_NAME_MAX_BYTES` | 255 | 契约 |
| `STFS_MBR_TYPE_BYTE` | **`0x7F`** | 分区表标识（§16.1 已裁定） |
| `STFS_GPT_TYPE_GUID` | **`13073c46-c0da-4696-817f-6d12902515e3`** | 分区表标识（§16.1 已裁定） |

### 15.2 魔数（ASCII 小端读作 u64）

| 魔数 | 值 | 来源 |
| :--- | :--- | :--- |
| `STFS_ENVELOPE_MAGIC` | `0x31564E4553465453` | `"STFSENV1"` |
| `STFS_RING_MAGIC` | `0x3146554253465453` | `"STFSBUF1"` |
| `STFS_BOOT_TABLE_MAGIC` | `0x3142544253465453` | `"STFSBTB1"` |

### 15.3 关键结构体布局（x86_64，`_Alignof` 全部为 8）

| 结构体 | 大小 | 结构体 | 大小 |
| :--- | ---: | :--- | ---: |
| `stfs_subject_t` | 40 | `stfs_window_result_t` | 56 |
| `stfs_id_version_t` | 16 | `stfs_safe_context_t` | 24 |
| `stfs_envelope_t` | 48 | `stfs_safe_io_result_t` | 32 |
| `stfs_reply_head_t` | 40 | `stfs_safe_ledger_result_t` | 80 |
| `stfs_ring_header_t` | 64 | `stfs_safe_boot_table_result_t` | 112 |
| `stfs_ring_slot_t` | 128 | `stfs_safepath_v1_t` | 64 |
| `stfs_volume_info_t` | 184 | `stfs_api_v1_t` | 624 |
| `stfs_kernel_v1_t` | 208 | — | — |
| `stfs_file_attrs_t` | 152 | `stfs_subject_map_t` | 104 |
| `stfs_volume_format_options_t` | 104 | `stfs_volume_format_result_t` | 64 |
| `stfs_library_info_t` | 64 | `stfs_alloc_entry_t` | 64 |
| `stfs_discard_options_t` | 24 | `stfs_discard_result_t` | 32 |
| `stfs_alloc_walk_options_t` | 32 | `stfs_alloc_walk_result_t` | 64 |
| `stfs_discard_range_t` | 16 | `stfs_file_extent_t` | 40 |
| `stfs_stream_info_t` | 32 | `stfs_stream_enum_options_t` | 32 |
| `stfs_stream_enum_result_t` | 16 | `stfs_extent_query_options_t` | 40 |
| `stfs_extent_query_result_t` | 16 | `stfs_quota_t` | 80 |
| `stfs_send_options_t` | 32 | `stfs_send_chunk_t` | 40 |
| `stfs_recv_options_t` | 24 | `stfs_recv_result_t` | 16 |
| `stfs_lock_range_t` | 40 | `stfs_place_hint_t` | 24 |

> 完整清单由 `verify_layout.exe` 输出，共 **57** 个结构体（v1.2.0 新增
> `stfs_volume_format_options_t` / `stfs_volume_format_result_t` 两个；
> `stfs_volume_info_t` 168 → **184** 为**尾部追加**；v1.8.0 新增 discard 三个 + alloc_walk 三个）。
>
> **v1.3.0（MINOR）**：`stfs_volume_open_options_t` 64 → **80**（尾部追加 `ctx_storage`/`ctx_size`/`reserved3`：把 per-volume 上下文存储交还调用方），
> `stfs_api_v1_t` 448 → **464**（表尾追加 `txn_commit_ex`/`txn_abort_ex` 两个带卷的事务形态）。
>
> **v1.6.0（MINOR）**：`stfs_volume_open_options_t` 80 → **88**（尾部追加 `host_alloc`：写路径宿主分配回调通道，见 §6.8）。
>
> **v1.4.0（MINOR，v1.7.1 补记）**：`stfs_volume_format_options_t` 64 → **88**（尾部追加设备与上下文双通道
> `device_desc`/`device_desc_size`/`ctx_storage`/`ctx_size`）。上表原写 56 是**过期值**，已按实测改正。
>
> **v1.8.0（MINOR）**：`stfs_volume_format_options_t` 88 → **104**（尾部追加 `uuid16`/`uuid_flags`/`reserved3`）、
> `stfs_library_info_t` 48 → **56**（尾部追加 `volume_ctx_bytes`）、`stfs_api_v1_t` 464 → **480**
> （表尾追加 `discard`/`alloc_walk`）、新增四个结构体（discard 两个 + alloc_walk 两个）。
> 另：`stfs_safe_io_result_t` 在 v1.7.1 补了显式保留字（MSVC 28 B vs GCC 32 B 的跨编译器不一致），现两编译器都是 32。

### 15.4 编写期发现并修正的布局缺陷

| 结构体 | 初稿断言 | 编译器实际 | 处置 |
| :--- | ---: | ---: | :--- |
| `stfs_subject_t` | 32 | **40** | 断言改为 40，文档同步 |
| `stfs_envelope_t` | 32 | **48** | 断言改为 48，`struct_size` 语义同步 |
| `stfs_ring_slot_t` | 128 | **112** | 补 2 个保留字段填满 128 |
| `stfs_safe_io_result_t` 对齐 | — | **4**（其余为 8） | 统一强制 `STFS_ALIGN8` |

**这四项都不是笔误，而是"人工推算 ABI 布局必然出错"的实例。** 因此本设计的立场是：**布局必须由编译器断言锁定，而不是由文档描述**。

---

## 16. 分区表标识：已裁定

设计稿 §2.4 建议的取值存在两处与既有事实的冲突。**均已换为经权威表核实可用的值**，并在 `stfs.h` 中以静态断言锁定。

### 16.1 裁定结果

| 项 | 设计稿原建议 | 问题 | **裁定值** |
| :--- | :--- | :--- | :--- |
| MBR 类型字节 | `0x8E` | **已被占用 = Linux LVM** | **`0x7F`** |
| GPT 类型 GUID | Microsoft 基本数据 | **会被 Windows 自动挂载并提示格式化** | **`13073c46-c0da-4696-817f-6d12902515e3`**（随机 v4） |

### 16.2 取证方法与依据

取证源：**util-linux 2.42.3 官方源码**（经阿里云 Debian 镜像获取，国内可达）。

| 文件 | 内容 | 实测规模 |
| :--- | :--- | :--- |
| `include/pt-mbr-partnames.h` | MBR 类型字节权威表 | 已分配 **101** 个值 |
| `include/pt-gpt-partnames.h` | GPT 类型 GUID 权威表 | 已分配 **224** 个 GUID |

**事实 1：`0x8E` 确实被占用**

权威表中该条目为：

```
{0x8e, N_("Linux LVM")},
```

**后果**：Linux 侧的分区探测（`blkid`、`lsblk`、`systemd` 的 LVM 自动激活）会把它误认为 **LVM 物理卷**，可能触发自动激活尝试——与"操作系统看到后不自动挂载"的目标直接相悖。

**事实 2：`EBD0A0A2-B9E5-4433-87C0-68B6B72699C7` 是 Microsoft 基本数据**

权威表中该条目为：

```
DEF_GUID("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", N_("Microsoft basic data")),
```

**后果**：这正是"会被 Windows 自动挂载并提示格式化"的那个 GUID。Windows 会弹出"需要格式化才能使用"对话框，用户误点即造成数据丢失。

### 16.3 为什么选 `0x7F`

权威表在 `0x80` 之前存在一段天然空隙：

```
... 0x66-0x6F 未分配 | 0x70 DiskSecure Multi-Boot | 0x71-0x74 未分配
    0x75 PC/IX       | 0x76-0x7F 未分配          | 0x80 Old Minix（密集区起点）
```

选 `0x7F` 的三条理由：

1. **权威表中完全未出现**（未分配），且是 `0x80` 密集分配块之前的**最后一个**未分配值——紧贴边界，便于在十六进制视图中辨识。
2. **不落入 Linux 探测常用的类型区间**：`0x80`–`0x8E` 整段都是系统类型（旧 Minix、Linux swap、Linux、Linux extended、Linux plaintext、Linux LVM），本值刻意在其之前。
3. **避开有歧义历史的值**：例如 `0x90` 在部分资料中被列为历史用途，`0x7F` 则始终未分配。

> 完整的未分配区间清单由 [`verify/select_ids.py`](verify/select_ids.py) 打印（155 个未分配值），可随时复核以及改选其他值。

### 16.4 为什么 GPT 用随机 v4 GUID

GPT 类型 GUID 空间为 128 位，**无需查表即可避免冲突**：随机生成 v4 UUID（122 位有效随机）并与权威表 224 个已知 GUID 比对确认无冲突即可。

裁定值 `13073c46-c0da-4696-817f-6d12902515e3` 已机械校验：

| 校验项 | 结果 |
| :--- | :--- |
| 格式 8-4-4-4-12 | ✓ |
| 版本位 = 4 | ✓ |
| 变体位 ∈ {8,9,a,b}（RFC 4122） | ✓ |
| 与权威表 224 个 GUID 冲突 | 无 |
| 是否为 Microsoft 基本数据 | 否 |
| 是否为 Linux filesystem(0FC63DAF-…) | 否 |

**为什么自定义 GUID 能达到"不自动挂载"**：Windows 对未知 GUID 的分区默认不自动挂载、也不提示格式化；而基本数据 GUID 恰恰是它认得并会主动处理的那个。

### 16.5 已加入的静态断言

为防止将来有人把值改回冲突项，`stfs.h` 中已锁定：

```c
STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE != 0x8E, "0x8E 是 Linux LVM，不可用作本文件系统类型");
STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE != 0xEE, "0xEE 是 GPT 保护分区，不可占用");
STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE != 0xEF, "0xEF 是 EFI 系统分区，不可占用");
```

### 16.6 翻译层职责边界（已由裁定 1 解决）

设计稿 §1.2 称"翻译层只做转译，不做策略判断"，但 §6.1（同簇取类型标记）、§6.3（程序块直读 + 校验）、§6.4（只读元数据缓存与批量失效）都要求翻译层做实际工作。

**裁定 1 已收敛**：翻译层按"保持性能的完整工作量"处理，边界改按**"是否在热路径上"**划分。因此原则应改写为：

> **翻译层不做需要跨事务全局视图的策略。**

缓存失效这种局部策略当然要做。此项已无冲突，记录在此以便追溯。

---

## 17. 验证方式

头文件与类型声明不是"写出来就算数"——它们必须被**编译器**约束。本设计的四个验证维度：

| # | 验证 | 工具 | 覆盖什么 |
| :- | :--- | :--- | :--- |
| 1 | C11 布局与契约常量 | `zig cc -std=c11 -Wall -Wextra -Werror` | **50 个结构体**布局、18 处静态断言、契约常量、魔数 |
| 2 | C11 全量对齐断言 | 同上 | 每个跨边界结构体 8 字节对齐、槽位步长自洽 |
| 3 | C++17 可编译性 | `zig c++ -x c++ -std=c++17 -c` | 头文件双语言可用（`class_` 等关键字规避） |
| 4 | TypeScript 类型检查 | `tsc --strict --noEmit` | `.d.ts` 能被真实消费者使用 |

```bash
# 1 + 2：C11 布局、契约常量、全量对齐
zig cc -std=c11 -Wall -Wextra -Werror -I.. verify/verify_layout.c -o verify_layout && ./verify_layout
zig cc -std=c11 -Wall -Wextra -Werror -I.. verify/verify_align.c   -o verify_align_c && ./verify_align_c

# 3：C++17 可编译性
zig c++ -x c++ -std=c++17 -c -I.. verify/verify_align.c -o verify_align_cpp.o

# 4：TypeScript 类型检查（strict + noUncheckedIndexedAccess + exactOptionalPropertyTypes）
cd verify/ts && tsc -p tsconfig.json

# 附加：三方一致性自检（113 项）
python verify/consistency_check.py
```

**当前状态**：四项全部通过（`-Wall -Wextra -Werror` 零错误零告警；`tsc` 在 `strict` 下零错误）。

**验证程序做了什么**（不只是"能编译"）：

- `verify_layout.c`：断言契约常量（100ms / 16 层 / 4096 槽位 / 3968 载荷），按 ASCII 小端反算校验三个魔数，并打印全部结构体的大小与对齐供人核对。
- `verify_align.c`：对**每一个**结构体逐一断言 `_Alignof == 8` 且 `sizeof % 8 == 0`；断言"槽位头部 + 载荷 == 4096"、"引导文件表恰好 4 项"、"槽位大小能被槽位对齐整除（否则数组步长错位）"。
- `verify/ts/type-consumer.ts`：以真实调用形态使用 `.d.ts`——包括三种失败的区分、两段式写入结果、能力位与卷属性位不可混用、空窗口判定、安全路径的受限操作集。

**建议纳入 CI**：任何结构体字段变更都必须让这些断言仍然成立，否则编译失败。这是把"ABI 兼容"从口头承诺变成机器约束的唯一办法。

> **实现记录**：以上断言在编写期确实发挥了作用——它抓出了 3 处结构体尺寸错误与 1 处对齐不一致（§15.4），以及一批跨文件命名漂移。这些问题的共同点是**人工审阅看不出来**，只有编译器会报错。

---

## 18. 已裁定 / 已排除 / 触发条件（v1.2.0 重写）

### 18.1 已追认（原「需你确认的推断项」）

| # | 项 | 结论 | 追认依据（实现侧已落地并逐条验收） |
| :- | :--- | :--- | :--- |
| 1 | 并发模型与锁粒度（§13.1） | **L4 单线程无锁；L3 单生产者 / 单消费者；L2 多客户端、按主体并发**（**不**引入显式锁语义） | `80` 的 ring 状态门（`AC-80.7` **顺序半**、`AC-80.9`、`AC-80.10`）；L4 五条禁令本就是编译期常量；`40`/`50` 的事务与检查点已落地 |
| 2 | 崩溃一致性保证等级（§13.2） | 见该表（单文件/多文件/结构改名原子、后台操作非原子可续作） | `40` 的事务与 `50` 的恢复/检查点按该等级落地并验收 |

> 分区表标识（原第 3、4 项）**已裁定**，见 §16.1。
> **未追认的两项**属真机/人工项，见 §18.4。

### 18.2 排除清单（**只剩一项**）

> **设计裁定（2026-11-11）**：全量整库，**不做延后/排除**；唯一例外 = **SSD 混合加速**（NAND/SLC 缓存）。
> 本节此前是「五项排除」，v1.9.0 起只剩下一行 —— 其余四族全部补全为**完整契约**（见 §21）。

| 项 | 处置 |
| :--- | :--- |
| **NAND 可选缓存 / SSD 混合加速**（设计稿 §十四 / 开发包 `C0`） | ⛔ **排除（唯一一项）**。理由：专利风险（设计稿 §14.5「专利规避」与 §17.6 明写这一层是规避设计对象；设计裁定（2026-11-11）：这一层涉专利风险，**只预留、不定义 API**）。三个面（`STFS_CAP_NAND_CACHE` / `STFS_VOLATTR_HAS_NAND_CACHE` / `STFS_FEATURE_NAND_CACHE`）**只预留不置位**；实现侧探测恒返回「不可用」；**不定义 API** |

**已被移出本节、改为完整契约的四族**（v1.9.0，见 §21）：NTFS 备用数据流（ADS）→ `STFS_CAP_ADS`；
稀疏文件 → `STFS_CAP_SPARSE_FILES` + `extent_query`；配额 → `STFS_CAP_QUOTA` + `quota_get/set`；
send-recv → `STFS_CAP_SENDRECV` + `send_begin/read/end` + `recv_stream`；SMB-CIFS 锁 → `STFS_CAP_CIFS_SEMANTICS` + `file_lock/unlock`；
**SSD 语义化放置 / ZNS-FDP / Zone TRIM** → `STFS_CAP_SSD_SEMANTIC_PLACEMENT` + `place_hint` + `discard`（这一族此前被误读成「SSD 整体排除」，
设计口径（2026-11-11）纠正：**SSD 是优化后可用项，只有混合加速禁止**）。

### 18.3 能力位与 API 的对应关系（v1.9.0 起：**一一对应**）

每个 `STFS_CAP_*` 都有对应的 API 面（或明确属实现内部、不对外）：

| 能力位 | API 面 |
| :--- | :--- |
| `STFS_CAP_SNAPSHOTS` / `SUBVOLUMES` / `SNAPSHOT_CLONE` | `snapshot_*` / `subvol_*` |
| `STFS_CAP_COMPRESSION` / `ENCRYPTION` / `DEDUP` | `stfs_file_attrs_patch_t` 的对应位（策略由核心执行） |
| `STFS_CAP_QUOTA` | `quota_get` / `quota_set`（v1.9.0） |
| `STFS_CAP_SENDRECV` | `send_begin/read/end` + `recv_stream`（v1.9.0） |
| `STFS_CAP_CIFS_SEMANTICS` | `file_lock` / `file_unlock`（v1.9.0） |
| `STFS_CAP_ADS` | `stream_enum` / `stream_remove` + `file_open_options.stream_name`（v1.9.0） |
| `STFS_CAP_SPARSE_FILES` | `extent_query` + `write_options.sparse`（v1.9.0） |
| `STFS_CAP_SSD_SEMANTIC_PLACEMENT` | `place_hint`（v1.9.0） |
| `STFS_CAP_DISCARD` | `discard`（v1.8.0） |
| `STFS_CAP_DEVICE_HEALTH_MONITOR` / `BAD_SECTOR_BITMAP` | `device_health` / `bad_sector_report` |
| `STFS_CAP_CROSSFILE_REGION` / `PROGRAM_FOLDERS` | 内部实现面（对外只见 `vol_attrs` 与 `dir_set_program_folder`） |
| `STFS_CAP_NAND_CACHE` | **无 API（唯一排除项）** |

### 18.4 仍未具备的真机 / 人工项（**不在本仓范围**）

| 项 | 为什么必须人工 / 真机 |
| :--- | :--- |
| `AC-80.7` **并发半**、`AC-80.8`（release/acquire） | 必须在**弱内存序架构**（ARM 等）上验；x86_64 通过**不构成证据** |
| 真实挂载、实机引导（`AC-A0.6` 真机半 / `.7` 卷侧半 / `.8` 整条） | 需要"有完整系统的**大虚拟环境**"（Windows + Linux 客户机）或真机 |

> 逐条归属、器具与红线口径见 meta 仓 `StFS开发包/交接报告/` 下的
> `一期收口-人工项清单.md` 与 `API缺口审计与裁定.md`。

---

## 19. v1.2.0 追加：磁盘格式版本族与卷格式化（MINOR）

> **性质**：**尾部追加结构体字段 + 新增操作码** ⇒ 按本仓变更边界表 = **MINOR**。
> `struct_size` 机制保证旧调用方仍可工作（新字段/新成员在旧 `struct_size` 之外）。
> **函数表成员一律追加在表尾**：插到"卷"分组会移动其后所有成员的偏移 ⇒ 那是 **MAJOR**。

### 19.1 为什么上收"磁盘格式版本族"

**缺口（实际化证据）**：磁盘格式版本原先在**四个包里各定义一份、各起一个名**：

```
20-兼容层与安全路径/stfs_disk_layout.h:48     #define STFS_DISK_FORMAT_VERSION     1u
30-存储抽象层/stfs_storage_layout.h:55        #define STFS_STORAGE_FORMAT_VERSION  2u
40-元数据引擎/stfs_meta_layout.h:55           #define STFS_META_FORMAT_VERSION     1u
50-日志体系与恢复/stfs_journal_layout.h:82    #define STFS_JOURNAL_FORMAT_VERSION  1u
```

而**本文件里一个都没有** —— `stfs_volume_info_t` 原先只有 `vol_attrs` 位、**没有任何版本字段**。
更直接的矛盾：本文件既有的契约（`stfs_safe_ledger_result_t` 一节）已写着"与
`stfs_disk_layout.h` 的推导规则**不一致即判损坏**（**布局演进必须走 `version`**，
不得静默漂移）"—— **它引用的那个 `version`，API 里读不到**；外部消费者
（Windows 驱动 / 卷管理工具）只能盲挂。

**裁定（就近原则 + 实际化）**：
- **就近**：四个版本的**值**仍由各层拥有、可**各自独立演进**；API **不接管**任何一层的演进逻辑；
- **实际化**：但"**对外可读的名字 + 一次问全的查询面**"必须单一来源 ⇒ 本文件定义
  `STFS_FORMAT_VERSION_{DISK,STORAGE,META,JOURNAL}`，并让 `stfs_volume_info_t`
  **尾部**追加四个同名字段（挂载/查询时回填盘上真值）；
- **0 一律非法**（0 = 未格式化 / 头部损坏，须与"版本 1"可区分），由静态断言把住。

### 19.2 为什么补"卷格式化"

**缺口**：58 个操作码里**没有任何创建 / 格式化操作**（只有 `DIR_CREATE` / `SNAPSHOT_CREATE` /
`SUBVOL_CREATE`）；而 `AC-A0.8` 明确要求"系统能经**驱动的分区管理模块**做原生管理
（创建 / 移除 / 调整 / **格式化**）"，`D0-卷与分区管理` 整包为此存在，
`40` 也已有内部的 `stfs_meta_ledger_format()`。

**裁定**：
- **格式化进 API**：`STFS_OP_VOLUME_FORMAT = 0x0105` +
  `stfs_volume_format_options_t` / `stfs_volume_format_result_t` +
  函数表**尾部**追加 `volume_format`；
- **分区不进 API**：分区表项是**存储栈与工具**的事，不属 FS 契约；
  API 只提供分区表标识（`STFS_MBR_TYPE_BYTE` = `0x7F`、`STFS_GPT_TYPE_GUID`）；
- **不属 L4 安全路径**：格式化需要分配与策略，与快照 / 去重 / 压缩 / RAID / 跨文件区分发 /
  块级整理同类 ⇒ 在 L4 入口上返回 `STFS_ERR_SAFEPATH_FORBIDDEN`。

### 19.3 v1.2.0 的两条勘误

| # | 勘误 | 依据 |
| :-: | :--- | :--- |
| **C1** | `stfs_boot_handover_result_t::volume_gen` 原写"使**所有**缓存整体失效一次"，与 §5/§8.1"缓存有效性**只**由 `(kind, a, b) + 世代号` 决定、**不是**按卷级或全局事务号"**矛盾**（两条不能同真）。现明确：`volume_gen` = **VOLUME 这一责任主体**的世代，效力 = "**以 VOLUME 主体为键**的条目全部失效一次"；与 `mounted_at_seq` 的分工见 §13.3 | 判据本体是 §8.1；§13.3 已给出同一结论 |
| **C2** | 交接后 `authority` 取哪个枚举值，本文件原先**未定**。现写明：交给阶段二 ⇒ `STFS_AUTHORITY_HANDOVER_PENDING`（"移交进行中（窗口内），**仍为源侧**"）；交给阶段三 ⇒ `STFS_AUTHORITY_LOCAL` | §9.4「归属判定的权威不对称层级」+ §11.2「阶段转移是所有权交接」 |

### 19.4 本版**没有**上收的面（就近原则，登记备查）

| 面 | 所有者（就近） | 为什么不上收 |
| :--- | :--- | :--- |
| `80` 的提交闸门（`stfs_tl_cache_stage/commit/stage_abort`）、热路径（`stfs_tl_hot_*`） | `80` | 外部消费者为零：调用方走 `file_write` + `txn_commit`；`read_options.bypass_cache` 已在 API |
| `80` 的 ring **槽位操作**（`stfs_tl_ring_*`） | `80` | **有意分工**：API 的 §7 只声明 ring 的**内存布局**（`stfs_ring_slot_t` / 槽位状态机 / `STFS_RING_SLOT_SIZE`），由绑定层直接操作槽位 |
| `90` 的文件类型识别与放置策略（`stfs_prog_*`） | `90` | `dir_set_program_folder` 操作与 `STFS_PROGRAM_FOLDER_*` 常量**已在 API**；策略由核心内部执行 |
| `30` 的几何与区域划分（`stfs_st_zone_plan` / `stfs_st_cluster_is_bad`） | `30` | `50` 消费并核验；`bad_sector_report` / `STFS_CAP_BAD_SECTOR_BITMAP` 已在 API |
| `70` 的分配与回收引擎（`stfs_alloc_*` / `reserve_*` / `delayed_release`） | `70` | `STFS_OP_DEFRAG` / `COMPACT` / `RECLAIM` 已在 API；`reserved_bytes` 字段已在上收的块结构里 |
| `60`/`70` 的**私有状态码**（`STFS_XF_ERR_*` / `STFS_BLK_ERR_*`） | `60`/`70` | 外部只见通用 `STFS_ERR_*` 与 `STFS_VOLATTR_*`；私有码改由所有者维护 |
| UEFI 平台面（`STFS_EFI_*`） | `20`（`safepath_uefi_types.h`） | 平台面不是 FS 契约；该头 **13/13** 规范常量已由字面量断言锁住 |

---

## 21. v1.9.0 追加：六族补全（MINOR）

> **性质**：尾部追加字段 / 表尾追加成员 / 新增操作码与结构体 ⇒ **MINOR（ABI 1.8 → 1.9）**。
> **依据**：设计裁定（2026-11-11）「全量整库，不做延后/排除；唯一例外 = SSD 混合加速」。
> §18.2 原有五项排除，其中四项（ADS / 稀疏 / 配额 / send-recv / CIFS 锁 / SSD 放置）在本版全部补成完整契约。

### 21.1 六族的语义出处（**照平台惯例，不发明新轮子**）

| 族 | 惯例来源 | 本仓落地 |
| :--- | :--- | :--- |
| 备用数据流（ADS） | NTFS `file:stream:$DATA` | `file_open_options.stream_name` + `stream_enum` / `stream_remove` + `STFS_CAP_ADS` |
| 稀疏文件 | POSIX 空洞语义 + 可观察的 extent 分布 | `write_options.sparse` + `extent_query`（`STFS_EXTENT_DATA/HOLE/UNWRITTEN`）+ `STFS_CAP_SPARSE_FILES` |
| 配额 | 用量/上限按**本 FS 的天然粒度**（责任主体 subject，不是 uid） | `quota_get` / `quota_set` + `stfs_quota_t` + `STFS_CAP_QUOTA` |
| send / recv | btrfs send/receive 的流式复制 | `send_begin` / `send_read` / `send_end` / `recv_stream` + `STFS_CAP_SENDRECV` |
| 字节范围锁 | SMB/CIFS 与 POSIX fcntl 的同构面 | `file_lock` / `file_unlock` + `stfs_lock_range_t` + `STFS_CAP_CIFS_SEMANTICS` |
| SSD 语义化放置 | ZNS / FDP 的热度与顺序性提示（**不含**混合加速） | `place_hint` + `stfs_place_hint_t` + `STFS_CAP_SSD_SEMANTIC_PLACEMENT`（TRIM 面见 v1.8.0 的 `discard`） |

### 21.2 契约要点（会被踩的地方）

- **ADS**：`stream_name` 省略 ⇒ 默认流；实现不支持 ADS 时**打开默认流照常成功**（不得因为不认识这个通道就失败）。
  `stfs_stream_info_t.name` 与 `dir_entry.name` 同一借用规则。
- **稀疏**：`HOLE` 与 `UNWRITTEN` **不是一回事**（前者不占簇、后者已预留）；`extent_query` 是稀疏语义的**唯一观察面**，
  没有它就只是"写了零"而不是"可声明的空洞"。
- **配额**：`limit_*` = 0 表示无限制；超出硬限制 ⇒ `STFS_ERR_QUOTA_EXCEEDED`（-71，**v1.0.0 起就在错误码表里，一直没人用**）。
- **send/recv**：`proto_version` 必须为 1；`send_read` 的 `end` 标志表示流结束；`recv_stream` 接收**完整序列化流**
  （调用方负责拼装，实现不做跨调用状态机——这保持"零动态分配"纪律）。
- **锁**：`length == 0` 表示到文件末尾；`STFS_LOCK_NO_FAIL` 只探测不获取；冲突且未 `WAIT` ⇒ `STFS_ERR_TXN_CONFLICT`。
- **放置**：`place_hint` 是**提示不是保证**（实现可忽略并如实回填）；`STFS_PLACE_*` 与卷属性/能力位正交。

### 21.3 与"唯一权威面"的关系

`alloc_walk`（v1.8.0）是分配器唯一权威的**对外证明面**；本版**没有**再加第二条枚举路径。
`extent_query` 是**文件视图**（按文件偏移），不是空间视图 —— 两者正交，不可互相替代：
"这个文件的空洞在哪" ≠ "这个卷的哪些簇空闲"。

### 21.4 布局

`stfs_api_v1_t` 480 → **576**（表尾 12 个成员）；`stfs_file_open_options_t` 64 → **80**（`stream_name` 通道）；
`stfs_write_options_t` 56 → **64**（`sparse`）；`stfs_alloc_walk_result_t` 48 → **56**（`incomplete`/`skipped_ranges`）；
结构体 **57 → 70**；操作码 **61 → 73**；接口函数指针 **68 → 80**；静态断言 **27 → 40**。

---

## 附录 A：符号冲突扫描结果

| 检查项 | 结果 |
| :--- | :--- |
| `stfs_` / `STFS_` 前缀与 libc / POSIX 冲突 | 无（前缀隔离） |
| 与 Windows SDK 宏冲突 | 无（不定义 `FILE_*` / `DEVICE_*` / `ERROR_*`） |
| 与 NTFS 元数据名冲突 | 无（保留名清单显式声明，不改写） |
| 与 Node core 模块冲突 | 无（`index.d.ts` 用 `Stfs` 命名空间） |
| 与 DOM / WHATWG 冲突 | 无；`Access`/`Share` 仅在命名空间内出现 |
| 与 TypeScript lib 冲突 | 无 |
| 导出符号数量 | **2**（`stfs_query_interface`、`stfs_library_info`），其余经函数指针表 |
| 全局宏定义 | 仅 `stfs_` / `STFS_` 前缀；无通用标识符 `#define` |

## 附录 B：文件清单

| 文件 | 用途 |
| :--- | :--- |
| [`stfs.h`](stfs.h) | **C ABI 单一事实源**；73 个结构体、51 个错误码、74 个操作码、110 个接口函数指针、44 个静态断言 |
| [`index.d.ts`](index.d.ts) | 绑定层（N-API / WASM）类型声明；`tsc --strict` 通过 |
| [`API-设计文档.md`](API-设计文档.md) | 本文档 |
| [`README.md`](README.md) | 仓库首页概览 |
| [`LICENSE`](LICENSE) | Apache-2.0 |
| [`.github/workflows/verify.yml`](.github/workflows/verify.yml) | CI：把 ABI 断言变成机器约束 |
| [`verify/verify_layout.c`](verify/verify_layout.c) | 布局、契约常量、魔数验证 |
| [`verify/verify_align.c`](verify/verify_align.c) | 全量对齐断言 + C/C++ 双语言验证 |
| [`verify/consistency_check.py`](verify/consistency_check.py) | 三方一致性自检（125 项） |
| [`verify/select_ids.py`](verify/select_ids.py) | 分区表标识选定与取证（对照 util-linux 权威表） |
| [`verify/ts/type-consumer.ts`](verify/ts/type-consumer.ts) | `.d.ts` 的真实消费者（类型检查用） |
| [`verify/ts/tsconfig.json`](verify/ts/tsconfig.json) | 类型检查配置（strict 全开） |
| [`verify/probe_align.c`](verify/probe_align.c) | 对齐属性写法探针（保留，供移植参考） |
| [`verify/fix_closers.ps1`](verify/fix_closers.ps1) | 头文件修复脚本（保留，记录一次真实事故的处理过程） |

> `verify/fix_closers.ps1` 与 `probe_align.c` 属于**过程产物**，可删除。保留它们是因为编写期发生过一次真实的头文件损坏事故（见 §15.4 说明），脚本是当时用于确定性修复的依据——把过程留在仓库里，比事后凭记忆解释更可靠。
