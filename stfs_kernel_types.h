/* stfs_kernel_types.h — 内核/薄层专用类型（与 stfs_kernel_v1_t 配套）
 *
 * ============================================================================
 * 这份头**不是**公开 API 的一部分：只有内核驱动 / 平台薄层包含它。
 * 为什么另开一份而不是让驱动包含 70/50/40 的包根头：
 *   那些头会把 **70 的分配器布局 / 50 的日志上下文 / 40 的元数据上下文** 一起带进内核，
 *   等于把三个包的内部结构变成内核契约（铁则 1/4 的反面）。
 *
 * ⚠️ **这些类型是「抄写」，不是「定义」**：权威始终在各包根头。
 * **类型名带 `stfs_kernel_` 前缀、枚举值带 `STFS_KB_`/`STFS_KCLUSTER_` 前缀** ——
 * 不带前缀就与包根头同名，任何同时包含两者的 TU 立刻 `redeclaration`（实测踩过两次）；
 * 带前缀才能让「一致性断言」把两者放进同一个 TU 逐值对照。
 *   防漂移靠**一致性断言**（`05-API装配层/test/test_kernel_types.c`）：
 *   同时包含本头与各包根头，逐字段断言 `sizeof`/`offsetof` 相同。
 *   **改了包根头而没改本头 ⇒ 那个测试会红**，这就是「一个规则只有一个实现点」的机械保证。
 *
 * 收录进度（B2b 于 v1.19.0 收齐；权威清单见 §14.4）：
 *   已收（**布局镜像**，逐字段 `sizeof`/`offsetof` 断言）：
 *     `stfs_kernel_blk_status_t` / `stfs_kernel_cluster_state_t` / `stfs_kernel_bad_query_fn`
 *     / `stfs_kernel_blk_alloc_options_t` / `stfs_kernel_blk_alloc_diag_t`
 *     / `stfs_kernel_journal_open_options_t` / `stfs_kernel_journal_head_init_options_t`
 *     / `stfs_kernel_st_segment_t` / `stfs_kernel_st_geometry_t`
 *     / `stfs_kernel_path_resolve_result_t` / `stfs_kernel_journal_head_prefix_t`
 *     / `stfs_kernel_st_smart_attr_t` / `stfs_kernel_st_host_fns_t`
 *   已收（**可配子集，不是镜像**）：
 *     `stfs_kernel_st_config_t` —— 只抄 `stfs_st_context_t` 里"调用方必须给"的字段，
 *     open 填充的运行时不变量一个都不在其中。断言方式是"逐字段映射到 ctx 的 offset"，
 *     不是 `SAME_SIZE`（两者尺寸本来就不同，硬凑相同才是骗人）。
 *   待收：无（B2b 清单已收齐；新增项须先在 §14.4 表里出现）
 *   v1.23.0（本头末尾一节，为「驱动零包内头」服务）：
 *     `stfs_kernel_device_t` + 4 个 sector-io 回调 + `STFS_KERNEL_DEVICE_MAGIC`
 *     （= 20 的 `stfs_sp_device_t` 布局镜像）/ `stfs_kernel_slot_t`（**不透明**）/
 *     `stfs_kernel_meta_mem_sizes_t` / `stfs_kernel_consts_t`（15 个真值）
 * ========================================================================== */
#ifndef STFS_KERNEL_TYPES_H
#define STFS_KERNEL_TYPES_H

/* 与 `stfs.h` 同一处分派口径（内核档取内核的类型模型，见 stfs.h 的说明）：
 * 内核的 `int64_t` 是 `s64`(=long long)，gcc 的 `<stdint.h>` 是 `long`，两者**冲突**。 */
#if defined(__KERNEL__)
#  include <linux/types.h>
#else
#  include <stdint.h>
#  include <stddef.h>
#endif

/* ⚠️ **必须**在 `stfs.h` **之后**包含（它要用 `stfs_handle_t`/`stfs_cluster_t`/`STFS_ALIGN8`）。
 * `stfs.h` 自己在 §13b 之前包含本头，所以正常路径下调用方**不需要**单独包含。 */
#ifndef STFS_ALIGN8
#  error "stfs_kernel_types.h 必须在 stfs.h 之后包含（缺 STFS_ALIGN8）"
#endif

/* ── 70 分配器：状态码（**原样暴露、不做映射**）───────────────────────────
 * 为什么不做映射：18 个值里 12 个在 `stfs_status_t` 无对应，强行映射会静默丢语义。
 * 最致命的是 `STFS_KB_ERR_NOT_HELD` —— 它在驱动里**不是错误、是信号**
 * （`WinAllocFree` 收到它就改走授权通道 hold→unhold）；映射成 INVALID_ARG 后
 * 那个分支永远进不去，区间再也无法归还，**而且失败得「很合理」，没有任何判据会红**。
 * ⇒ **表内无损、表外统一**：跨表可见的那一层由驱动在自己的回调出口翻。 */
typedef enum stfs_kernel_blk_status {
    STFS_KB_OK                  = 0,
    STFS_KB_ERR_BADARG          = 1,
    STFS_KB_ERR_IN_PLACE_ONLY   = 2,
    STFS_KB_ERR_NO_TARGET       = 3,
    STFS_KB_ERR_NOT_GROWING     = 4,
    STFS_KB_ERR_NO_FREE         = 5,
    STFS_KB_ERR_STATE           = 6,
    STFS_KB_ERR_RANGE           = 7,
    STFS_KB_ERR_SINK            = 8,
    STFS_KB_ERR_NOT_RELEASABLE  = 9,
    STFS_KB_ERR_NOT_READY       = 10,
    STFS_KB_ERR_OVERLAP         = 11,
    STFS_KB_ERR_NOT_HELD        = 12,
    STFS_KB_ERR_BAD_CLUSTER     = 13,
    STFS_KB_ERR_NO_SCRATCH      = 14,
    STFS_KB_ERR_NOT_WIRED       = 15,
    STFS_KB_ERR_OFFSET_MISMATCH = 16,
    STFS_KB_ERR_NO_FOOTPRINT    = 17
} stfs_kernel_blk_status_t;

/** 簇状态（`states` 查询的值域）。 */
typedef enum stfs_kernel_cluster_state {
    STFS_KCLUSTER_FREE    = 0,
    STFS_KCLUSTER_DELAYED = 1,
    STFS_KCLUSTER_USED    = 2
} stfs_kernel_cluster_state_t;

/** 坏簇先验判据（逐簇；返回 0 = **查不到**，**不等于「不坏」**）。 */
typedef uint8_t (*stfs_kernel_bad_query_fn)(void *cookie, uint64_t cluster, uint8_t *out_bad);

/** 分配器构造选项（驱动逐字段填 13 项）。 */
typedef struct stfs_kernel_blk_alloc_options {
    uint32_t struct_size;
    uint32_t reserved0;
    uint64_t total_clusters;
    uint64_t first_cluster;
    uint32_t cluster_size;
    uint32_t reserved1;
    uint8_t *scratch;
    uint32_t scratch_bytes;
    uint32_t reserved2;
    uint32_t flags;
    uint32_t reserved3;
    uint64_t rebuild_epoch;
    stfs_kernel_bad_query_fn is_bad_cluster;
    void *bad_cookie;
} STFS_ALIGN8 stfs_kernel_blk_alloc_options_t;

/** 分配器诊断（驱动读 6 个字段；**降级与拒发计数都必须可见**）。 */
typedef struct stfs_kernel_blk_alloc_diag {
    uint32_t struct_size;
    uint32_t sealed;
    uint64_t rebuild_epoch;
    uint64_t note_extent_count;
    uint64_t total_clusters;
    uint64_t used_clusters;
    uint64_t free_clusters;
    uint64_t held_clusters;
    uint64_t reserved_total;
    uint64_t released_total;
    uint64_t bad_marked_clusters;
    uint64_t bad_unknown_clusters;
    uint64_t reject_unknown_bad;
    uint64_t bad_skip_clusters;
    uint64_t reserve_fail_no_space;
    uint64_t last_hold_purpose;
    uint32_t degraded_no_bad;
    uint32_t flags_seen;
} STFS_ALIGN8 stfs_kernel_blk_alloc_diag_t;

/* ── 50 日志：**只收「驱动要逐字段填/读」的那两个** ------------------------
 * `stfs_journal_context_t` **不收**：它内嵌 30 的 `stfs_st_context_t` 与 40 的
 * `stfs_meta_context_t*`，搬进来就是把三层布局变成内核契约。
 * 改用 50 的 `_ex` 形态：`void *jctx_mem` + `journal_ctx_bytes()` + 出参。 */
typedef struct stfs_kernel_journal_open_options {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t cluster_size;
    uint32_t consent_degrade;
    stfs_cluster_t root_cluster;
    stfs_handle_t meta_handle;
    uint32_t reserved1;
} STFS_ALIGN8 stfs_kernel_journal_open_options_t;

/** 头记录构造参数（不落盘）。 */
typedef struct stfs_kernel_journal_head_init_options {
    uint32_t struct_size;
    uint32_t layer;
    uint32_t folder_id;
    uint32_t parent_folder_id;
    uint32_t parent_slot;
    uint32_t log_clusters;
    uint32_t entry_area_clusters;
    uint32_t data_cluster;
    uint32_t data_clusters;
    uint32_t flags;
    uint64_t generation;
} STFS_ALIGN8 stfs_kernel_journal_head_init_options_t;


/* ── 30 存储面：几何（`geometry_default` 的出参）────────────────────────── */
#define STFS_KERNEL_MAX_SEGMENTS 4u   /* 抄自 STFS_STORAGE_MAX_SEGMENTS（4） */

typedef struct stfs_kernel_st_segment {
    uint64_t start_lba;
    uint64_t sectors;
} STFS_ALIGN8 stfs_kernel_st_segment_t;

typedef struct stfs_kernel_st_geometry {
    uint32_t struct_size;
    uint32_t cluster_size;
    uint32_t segment_count;
    uint32_t bitmap_sectors;
    stfs_kernel_st_segment_t segments[STFS_KERNEL_MAX_SEGMENTS];
    uint64_t bitmap_lba;
    uint64_t partition_sectors;
} STFS_ALIGN8 stfs_kernel_st_geometry_t;

/* ── 40 路径解析：结果（驱动用它把 Win32 路径交给库解析，别自己分段）──────── */
typedef struct stfs_kernel_path_resolve_result {
    uint32_t struct_size;
    uint32_t components;
    uint32_t missing_index;
    uint32_t missing_is_leaf;
} STFS_ALIGN8 stfs_kernel_path_resolve_result_t;


/* ── 50 日志头前缀（`journal_head_read_ex` 的出参；**POD**，抄写代价低）─────
 * 字段与偏移逐一对齐 `stfs_journal_head_prefix_t`，由 test_kernel_types.c 断言。 */
typedef struct stfs_kernel_journal_head_prefix {
    uint32_t magic;
    uint16_t format_version;
    uint16_t prefix_bytes;
    uint32_t folder_id;
    uint32_t parent_folder_id;
    uint32_t parent_slot;
    uint32_t log_clusters;
    uint32_t entry_area_off;
    uint32_t entry_stride;
    uint32_t entry_capacity;
    uint32_t entry_count;
    uint32_t entry_area_clusters;
    uint32_t data_cluster;
    uint32_t data_clusters;
    uint32_t layer;
    uint32_t flags;
    uint32_t head_bytes;
    uint64_t generation;
    uint32_t reserved1;
    uint32_t reserved2;
} STFS_ALIGN8 stfs_kernel_journal_head_prefix_t;

/* ── 30 存储面：宿主胶水（**布局镜像**）────────────────────────────────────
 * 驱动要填 `cookie`/`barrier`/`smart_read`/`event_notify` 四项，故类型必须可见。
 * `stfs_subject_t` 直接复用 `stfs.h` 的（它本来就是公开面），
 * `stfs_st_smart_attr_t` 是 30 的 POD，抄成 `stfs_kernel_st_smart_attr_t`。
 * 三个回调类型**用内核侧名字重新 typedef**：函数指针类型不带前缀时与 30 包根头同名
 * 会 `redeclaration`（本头 §顶部已登记这条坑，实测踩过）。 */
typedef struct stfs_kernel_st_smart_attr {
    uint32_t id;   /* 厂商/ATA 属性 ID（如 5 / 187 / 197 / 198） */
    uint32_t sem;  /* 30 的 `stfs_st_smart_sem_t`；UNKNOWN = 由 30 按 ID 映射 */
    uint64_t raw;  /* 原始 6 字节属性值的低 48 位 */
} STFS_ALIGN8 stfs_kernel_st_smart_attr_t;

typedef stfs_status_t (*stfs_kernel_st_smart_read_fn)(void *cookie,
                                                      stfs_kernel_st_smart_attr_t *attrs,
                                                      uint32_t capacity,
                                                      uint32_t *count);
typedef stfs_status_t (*stfs_kernel_st_barrier_fn)(void *cookie, uint32_t sync,
                                                   uint32_t timeout_ms);
typedef stfs_status_t (*stfs_kernel_st_event_notify_fn)(void *cookie, uint32_t kind,
                                                        const stfs_subject_t *subject,
                                                        uint64_t offset, uint64_t length);

typedef struct stfs_kernel_st_host_fns {
    uint32_t struct_size;   /* = sizeof(stfs_kernel_st_host_fns_t) */
    uint32_t reserved0;
    void *cookie;
    stfs_kernel_st_smart_read_fn   smart_read;    /* NULL = 无 S.M.A.R.T. */
    stfs_kernel_st_barrier_fn      barrier;       /* NULL = 无设备屏障原语 */
    stfs_kernel_st_event_notify_fn event_notify;  /* NULL = 低优先事件不上报 */
    uint64_t reserved1;
} STFS_ALIGN8 stfs_kernel_st_host_fns_t;

/* ── 30 存储面：**配置**（不是 `stfs_st_context_t` 的镜像，是它的"可配子集"）──
 *
 * 为什么需要这个类型：`journal_attach_storage_ex` 要吃一份存储配置，而
 * `stfs_st_context_t` 把**调用方配置**（safe / flags / scratch / geometry / host）
 * 与**open 填充**（magic / cluster_count / capacity_bytes / commit_seq / …）
 * 混在同一个结构里。整体搬进内核 = 把 30 的完整布局变成内核契约（正是本头要避免的）。
 * 故只抄"调用方必须给的那部分"；**运行时不变量一个都不在其中**。
 *
 * 映射（由 `test_kernel_types.c` 逐字段对 `stfs_st_context_t` 的 `offsetof` 断言）：
 *
 *   cfg.device                → ctx.safe.device
 *   cfg.flags                 → ctx.flags
 *   cfg.cluster_size          → ctx.safe.cluster_size（并须等于 ctx.geometry.cluster_size）
 *   cfg.io_timeout_ms         → ctx.safe.io_timeout_ms
 *   cfg.max_depth             → ctx.safe.max_depth
 *   cfg.partition_sectors     → ctx.partition_sectors
 *   cfg.geometry              → ctx.geometry
 *   cfg.host                  → ctx.host
 *   cfg.cache_slots           → ctx.cache_slots
 *   cfg.cache_bytes           → ctx.cache_bytes（**事实大小**；0 ⇒ 有 cache_memory 时被 30 拒）
 *   cfg.cache_memory          → ctx.cache_memory
 *   cfg.cluster_scratch       → ctx.cluster_scratch
 *   cfg.cluster_scratch_bytes → ctx.cluster_scratch_bytes
 *
 * ⚠️ 展开（cfg → `stfs_st_context_t`）**只有一处实现点**：05 装配层的适配器。
 * 驱动**不要**自己拼 `stfs_st_context_t`（拼了就等于把 30 的布局又抄回内核）。 */
typedef struct stfs_kernel_st_config {
    uint32_t struct_size;        /* = sizeof(stfs_kernel_st_config_t) */
    uint32_t flags;              /* STFS_ST_OPEN_*（30 包根头；本头不重复定义值） */
    stfs_handle_t device;        /* 已绑定分区设备的 L4 句柄 */
    uint32_t cluster_size;       /* 0 = 30 的默认簇大小 */
    uint32_t io_timeout_ms;      /* 0 = 30 的默认硬性超时 */
    uint32_t max_depth;          /* 0 = 30 的默认重试深度 */
    uint64_t partition_sectors;  /* 0 → 取 geometry.partition_sectors → 再向设备探测 */
    stfs_kernel_st_geometry_t geometry;   /* segment_count == 0 → 默认几何 */
    stfs_kernel_st_host_fns_t host;
    uint32_t cache_slots;        /* 0 = 30 的默认槽数 */
    /*
     * 位图缓存**事实大小**（字节）—— 2026-11-20 由原 `reserved0` **改名**而来：
     * 类型 / 偏移 / `struct_size` 全部不变（既有装配与所有 `struct_size` 校验零改动）。
     *
     * 为什么必须给：缓存槽的跨步是**盘上格式常量**
     * （`STFS_STORAGE_BITMAP_SHARD_RECORD_BYTES` / `stfs_storage_bitmap_shard_t`），
     * 而这块内存由驱动分配。只给指针不给长度 ⇒ 算错就是**静默越界写**
     * （Windows 驱动曾把 `slots × stride` 算成 0 ⇒ 申请 0 字节 + 非 NULL 指针）。
     * 30 的 `stfs_st_open` 用本值判「够不够」，不足 ⇒ `STFS_ERR_BUFFER_TOO_SMALL`。
     *
     * 契约（**0 不是「没给」**）：`cache_memory != NULL` 时本字段必须
     * ≥ `cache_slots`（0 ⇒ 默认 8）× `STFS_STORAGE_BITMAP_SHARD_RECORD_BYTES`；
     * 传 0 ⇒ 被拒 —— 这是**故意的**：老调用方原样清零的 `reserved0` 必须暴露出来。
     */
    uint32_t cache_bytes;
    uint8_t *cache_memory;       /* 位图分片缓存（必须 8 字节对齐） */
    uint8_t *cluster_scratch;    /* 簇工作区（≥ cluster_size 字节） */
    uint32_t cluster_scratch_bytes;
    uint32_t reserved1;
} STFS_ALIGN8 stfs_kernel_st_config_t;


/* ══════════════════════════════════════════════════════════════════════
 * v1.22.0：让「驱动零包内头」可达的三个镜像结构
 *
 * 为什么是镜像而不是把包内结构搬进来：这些结构只承载**内核侧需要的少数事实**，
 * 而包内结构（40 的 `stfs_meta_context_t` / 30 的 `stfs_st_context_t` / 20 的 `stfs_safe_context_t`）
 * 各自内嵌三层布局 ⇒ 搬进来等于把布局变成内核契约。
 *
 * 纪律：**每个字段都必须在内核侧有真实读点**（见 `STFS-COORD/12-驱动字段读清单`）；
 * 不许因为"反正要用"就预先铺满 —— 字段增殖就是 ABI 成本。
 * ══════════════════════════════════════════════════════════════════════ */

/** 卷状态（**会变**的那几个）。供 `volume_state` 用。
 *
 * 为什么合成一个成员而不拆三个：三者都是"读一次卷的当前状态"，拆开只增成员数、零收益。 */
typedef struct stfs_kernel_volume_state {
    uint32_t struct_size;   /* = sizeof(stfs_kernel_volume_state_t) */
    uint32_t flags;         /* 30 的 `STFS_ST_OPEN_*` 位 */
    uint32_t read_only;     /* 1 = 当前只读（与 flags 的 READ_ONLY 位同源，这里显式给布尔） */
    uint32_t reserved0;
    uint64_t txn_id;        /* 总账事务号 */
    /* v1.23.0 追加：卷的**簇总数**（挂载期一次、之后不变）。
     * 为什么放在"状态"里而不是单开一个 `volume_geometry` 成员：它虽然不变，但同样是
     * "读一次卷的事实"，而驱动**没有第二个不碰包内头的入口**能拿到它 —— 为它单开成员
     * 要新结构 + 新适配器，这里的 `struct_size` 让它零 ABI 成本地并进来。
     * 为什么必须是 u64：4 KiB 簇下 16 TiB 就是 4.3e9 簇 > u32 上界，截断就是静默错账。 */
    uint64_t cluster_count;
    /* v1.23.0 追加：卷的**存储层句柄**（30 在 `volume_open` 内部建出，之后不变）。
     * 为什么必须给：`smart_poll` / `cluster_is_bad` 这些表成员吃的是**这个**句柄，
     * 而不是卷句柄；驱动拿不到它就得 include `meta.h` 去读 40 的上下文 —— 那正是
     * "驱动零包内头"最后挡路的一笔。它同样是"读一次卷的事实"（本结构 = 卷级事实，
     * 不是"只有会变的"；见上面 `cluster_count` 的说明）。 */
    stfs_handle_t storage_handle;
} STFS_ALIGN8 stfs_kernel_volume_state_t;

/** 设备描述（**不变**的四个不变量）。供 `ledger_parse` 的入参用。
 *
 * 这四个正是 20 的 `stfs_sp_validate_ctx` 唯一会检查的四项 ⇒ 卷识别需要的最小事实。 */
typedef struct stfs_kernel_device_desc {
    uint32_t struct_size;   /* = sizeof(stfs_kernel_device_desc_t) */
    uint32_t reserved0;
    stfs_handle_t device;   /* 已绑定分区设备的 L4 句柄 */
    uint32_t cluster_size;  /* 必须 ∈ {4096, 16384, 65536} */
    uint32_t io_timeout_ms; /* 必须等于 20 的硬性超时 */
    uint32_t max_depth;     /* 必须等于 20 的硬性重试深度 */
    uint32_t reserved1;
} STFS_ALIGN8 stfs_kernel_device_desc_t;

/** 总账解析结果 —— **`stfs_safe_ledger_result_t` 的完整布局镜像（88 B）**。
 *
 * ★2026-11-25（-11 / 栈越界根因）：本镜像原先只有 24 B（struct_size/reserved/cluster_size/txn_id），
 *   而 20 的实现入口 `stfs_sp_op_ledger_parse` 做两件事都必须按**它自己**的 88 B 布局来：
 *     ① 闸门：`out->struct_size != 0 && out->struct_size < sizeof(stfs_safe_ledger_result_t)`
 *        ⇒ 声明 24 必得 `STFS_ERR_STRUCT_SIZE_INVALID`（现场 LedgerParseRc=-11 就是这个）；
 *     ② 入口处 `memset(out, 0, sizeof(*out))` 直接按 88 B 清零 ⇒ 24 B 的栈对象被**写穿 64 B**。
 *   ⇒ 镜像**必须**与其逐字段同尺寸；否则不只是报错，而是内存破坏。
 *   ⇒ 声明 `struct_size` 时用 `sizeof(stfs_kernel_ledger_t)`（= 88）即可过闸，且不再越界。
 *
 * ⚠️ 将来要更多字段，**先改 12 号清单再改这里**；改动后必须与 20 的 88 B 断言同步。 */
typedef struct stfs_kernel_ledger {
    uint32_t struct_size;                /* = sizeof(stfs_kernel_ledger_t) */
    uint32_t version;                    /* 总账格式版本 */
    uint32_t cluster_size;               /* 真几何（由总账给出，不是入参猜的） */
    uint32_t boot_entry_count;           /* 引导表项数 */
    uint64_t txn_id;                     /* 事务号 */
    uint64_t checkpoint_cluster;         /* 检查点簇 */
    uint64_t crossfile_start_cluster;    /* 跨文件区起始簇 */
    uint64_t root_log_cluster;           /* 根日志簇 */
    uint32_t crossfile_clusters;         /* 跨文件区簇数 */
    uint32_t from_secondary;             /* 1 = 已降级到副总账 */
    uint64_t journal_total_bytes;        /* 日志区总字节数 */
    uint64_t secondary_lba;              /* 副总账区起始 LBA（0 = 无立足区） */
    uint64_t boot_table_lba;             /* 引导文件表（主）LBA */
    uint64_t boot_table_backup_lba;      /* 引导文件表（副）LBA */
} STFS_ALIGN8 stfs_kernel_ledger_t;

/* 布局锁定：与 20 的 `stfs_safe_ledger_result_t` 必须同为 88 B（见上面的根因说明）。 */
typedef char stfs_kernel_ledger_size_check[(sizeof(stfs_kernel_ledger_t) == 88) ? 1 : -1];

/* ══════════════════════════════════════════════════════════════════════
 * v1.23.0：把「驱动包内 include」逐组归零的镜像类型
 *
 * 依据 `STFS-COORD/12-驱动字段读清单` §8.4（5 笔 include = 71 处引用）与
 * `STFS-COORD/13-v1.23.0内核表增量`。本节的每一样都对应**一组可数引用**，
 * 不做"反正要用就预先铺满"。
 * ══════════════════════════════════════════════════════════════════════ */

/* ── 20 安全路径：设备描述符 + sector-io 回调（**布局镜像**，清 17 处）──────
 *
 * 为什么必须**逐字节**同布局，而不是"差不多的镜像"：
 * 20 的句柄语义是**指针即句柄** —— `(stfs_sp_device_t *)(uintptr_t)device`
 * （`30-存储抽象层/storage.c:42` 同一手法）。驱动把自己的描述符地址当
 * `stfs_handle_t` 交给库，库再按**它自己**的 `stfs_sp_device_t` 解引用那块内存。
 * 两侧布局只要差 1 字节，库读到的就是野指针 —— 这是本节唯一不能"近似"的地方。
 * 故断言是 `SAME_SIZE` + 逐字段 `SAME_OFF`（`05-API装配层/test/test_kernel_types.c`），
 * 而不是只比 `sizeof`。
 *
 * 三个回调用**内核侧名字**重新 typedef（不带前缀与 20 包根头同名 ⇒ 同时包含两者
 * 的 TU 直接 redeclaration，本头 §顶部已登记这条坑）。 */

/** 设备描述符魔数（**值与 `STFS_SP_DEVICE_MAGIC` 必须逐位相同**，小端 "SPD1"）。
 *  驱动要填它；20 的绑定闸门会核它 ⇒ 两边各写一份字面量就是第二份常量。 */
#define STFS_KERNEL_DEVICE_MAGIC 0x31445053u

typedef struct stfs_kernel_device stfs_kernel_device_t;

/** 扇区读：`*sectors_done` = 已完成前缀扇区数；`*timed_out` = 1 表示超时。
 *  契约与 20 的 `stfs_sp_read_fn` 逐字相同（超时由后端硬执行，不许无限期等）。 */
typedef stfs_status_t (*stfs_kernel_sector_read_fn)(stfs_kernel_device_t *dev, uint64_t lba,
                                                    uint32_t count, uint8_t *buf,
                                                    uint32_t timeout_ms, uint32_t *sectors_done,
                                                    uint32_t *timed_out);
/** 扇区写：同读，`buf` 为输入。 */
typedef stfs_status_t (*stfs_kernel_sector_write_fn)(stfs_kernel_device_t *dev, uint64_t lba,
                                                     uint32_t count, const uint8_t *buf,
                                                     uint32_t timeout_ms, uint32_t *sectors_done,
                                                     uint32_t *timed_out);
/** 容量（扇区）。可为 NULL ⇒ 副总账定位不可用（20 的既有语义，不是错误）。 */
typedef stfs_status_t (*stfs_kernel_sector_capacity_fn)(stfs_kernel_device_t *dev,
                                                        uint64_t *out_sectors);
/** 可选 discard。**驱动当前恒给 NULL**（`caps = 0`）；字段留着是因为它占布局。 */
typedef stfs_status_t (*stfs_kernel_sector_discard_fn)(stfs_kernel_device_t *dev, uint64_t lba,
                                                       uint32_t count, uint32_t timeout_ms);

/** 设备描述符（= `stfs_sp_device_t` 的布局镜像，64 B）。
 *
 * ⚠️ `struct_size` 必须填 **`sizeof(stfs_kernel_device_t)`**（= 64）：
 * 20 的闸门要求 `struct_size >= sizeof(stfs_sp_device_t)`，填小了会被
 * `STFS_ERR_STRUCT_SIZE_INVALID` 如实拒绝（这是**对的**，别改成"它认得我"）。
 * `flags` / `reserved1` / `reserved2` 必须为 0；`magic` 必须 = `STFS_KERNEL_DEVICE_MAGIC`。 */
struct stfs_kernel_device {
    uint32_t struct_size;                        /* = sizeof(stfs_kernel_device_t) */
    uint32_t flags;                              /* 保留，必须为 0 */
    void *cookie;                                /* 宿主私有状态（驱动填自己） */
    stfs_kernel_sector_read_fn read_sectors;
    stfs_kernel_sector_write_fn write_sectors;
    stfs_kernel_sector_capacity_fn capacity_sectors;
    uint32_t caps;                               /* STFS_SP_DEV_CAP_*；0 = 无可选能力 */
    uint32_t reserved1;                          /* 保留，必须为 0 */
    stfs_kernel_sector_discard_fn discard_sectors; /* NULL = 不支持 */
    uint32_t magic;                              /* 必须 == STFS_KERNEL_DEVICE_MAGIC */
    uint32_t reserved2;                          /* 保留，必须为 0 */
};

/* ── 50 日志：重放计时结果（**布局镜像**，清 journal.h 的最后一笔）──────────
 *
 * 为什么必须有它：驱动要读回 6 个值（entries_seen / entries_rejected / tree_ok /
 * nodes / generation / elapsed_ms）打诊断、并且 tree_ok 与 entries_rejected 是
 * **fail-closed 判据**（重放不干净就不许挂载成功）。只给一个 `_ex` 函数而不给类型，
 * 驱动仍然要 `#include "journal.h"` 才能声明出参 —— 那 B5 就永远是 1，不是 0。
 *
 * 照抄本头里 `stfs_kernel_journal_head_prefix_t` 那条既有做法：字段与偏移逐一对齐
 * 50 的 `stfs_replay_timing_t`，由 `05-API装配层/test/test_kernel_types.c` 断言。
 * 纯标量 POD ⇒ 镜像的代价最低，且不把 50 的实现细节带进内核。 */
typedef struct stfs_kernel_journal_replay_diag {
    uint32_t struct_size;      /* = sizeof(stfs_kernel_journal_replay_diag_t) */
    uint32_t entries_seen;     /* 扫到的条目总数 */
    uint32_t entries_replayed; /* 校验通过、已重放的条目数 */
    uint32_t entries_rejected; /* 校验不过的条目数（如实计数，不许静默吞） */
    uint32_t tree_ok;          /* 1 = 全部头记录与条目都校验通过 */
    uint32_t nodes;            /* 参与重放的日志区数 */
    uint32_t reserved0;
    uint32_t reserved1;
    /** 重放函数自身耗时（毫秒）。**实现层无宿主时钟** ⇒ 本包置 0，由调用方按自身时钟回填
     *  （与 50 的 `stfs_replay_timing_t::elapsed_ms` 同一条立场）。 */
    uint64_t elapsed_ms;
    /** 重放结束时的日志世代（诊断用；驱动据此判断"这次重放看到的是哪一代"）。 */
    uint64_t generation;
} STFS_ALIGN8 stfs_kernel_journal_replay_diag_t;

/* ── 40 元数据：句柄槽（**不透明**，清 meta.h 的 15 处）───────────────────
 *
 * 为什么只给不透明句柄 + 尺寸访问器（与 `blk_alloc_ctx` 完全同型）：
 * 槽是 40 的**分配策略**（`stfs_meta_handle_slot_t` 128 B，字段含主体/世代/父目录），
 * 进公开 ABI 就把策略变契约。驱动实测 **零处解引用槽字段**（22 个站点全是
 * `slot_of` → 判空 → `slot_free` 三行），它只需要两件事：
 *   ① 一块**尺寸正确**的内存（`slots_bytes(capacity)`）；
 *   ② 把这块内存交给 `slots_attach`。
 * 故槽数组的类型在内核侧是**不完整类型**：能声明指针、能算尺寸，不能解引用
 * （解引用 = 编译错误，而不是"读到一个我们以为是契约的字段"）。 */
typedef struct stfs_kernel_slot stfs_kernel_slot_t;

/* ── 40 元数据：per-volume 缓冲（**选项尾部的一个指针**，清 9 处写 + 6 处公式）─
 *
 * 为什么是"一个结构指针"而不是往挂载选项里塞 7 个字段：7 个字段会让选项结构
 * **每加一块缓冲就再长一次**；打包后加第 8 块不动选项结构。自带 `struct_size`
 * ⇒ 旧调用方零改动。
 * 纪律：**调用方给内存、实现不得分配**（与 `ctx_storage`/`aux_ctx_storage` 同源）；
 * 任何一项给 NULL 而字节数非 0 ⇒ 实现侧如实拒绝，不猜。 */
typedef struct stfs_kernel_meta_mem_sizes {
    uint32_t struct_size;      /* = sizeof(stfs_kernel_meta_mem_sizes_t) */
    uint32_t stage_bytes;      /* 40 的 STFS_META_STAGE_BYTES(payload) */
    uint32_t obj_scratch_bytes;/* 40 的 STFS_META_OBJ_SCRATCH_BYTES(payload) */
    uint32_t reserved0;
} STFS_ALIGN8 stfs_kernel_meta_mem_sizes_t;

/* ── v1.23.0 常量口径：**值走结构，公式走函数**（清约 20 处）───────────────
 *
 * 为什么值能进结构而公式不能：`consts` 搬运**值**；公式搬运**推导**。
 * 把 `STFS_BLK_ALLOC_SCRATCH_BYTES(n)` 塞进结构 = 在 ABI 里存一个**未求值的表达式**，
 * 调用方还得自己知道怎么求 —— 那就把 70/50 的推导规则抄了第二遍。
 * 故带参宏各给一个**表成员函数**（`blk_alloc_scratch_bytes` / `journal_scratch_bytes`），
 * 单一推导点仍在 70 / 50。
 *
 * ⚠️ 本结构的**唯一风险**：它把 5 个包的值搬进一处，最容易发生的是
 * 「05 顺手在装配层重新定义一个值」。纪律：**05 只许引用各包的宏，不许自己写数字**；
 * 迁移时若发现 05 里某常量是字面量而不是引用包宏 ⇒ 那是判据该咬的地方（`consts` 用例会核）。
 *
 * 只放**驱动真的用到的**（`12-驱动字段读清单` §8.4-1 的 15 个真值），不预先铺满；
 * 加项靠 `struct_size` 管得住，不动 ABI。 */
typedef struct stfs_kernel_consts {
    uint32_t struct_size;                        /* = sizeof(stfs_kernel_consts_t) */
    uint32_t st_open_read_only;                  /* 30：STFS_ST_OPEN_READ_ONLY */
    uint32_t st_bitmap_cache_slots;               /* 30：STFS_ST_BITMAP_CACHE_SLOTS */
    uint32_t storage_default_cluster_size;        /* 30：STFS_STORAGE_DEFAULT_CLUSTER_SIZE */
    uint32_t storage_cluster_head_bytes;          /* 30：STFS_STORAGE_CLUSTER_HEAD_BYTES */
    uint32_t storage_bitmap_shard_record_bytes;   /* 30：STFS_STORAGE_BITMAP_SHARD_RECORD_BYTES */
    uint32_t meta_slot_dir;                       /* 40：STFS_META_SLOT_DIR */
    uint32_t journal_scratch_head_off;            /* 50：STFS_JOURNAL_SCRATCH_HEAD_OFF */
    uint32_t journal_layer_top;                   /* 50：STFS_JOURNAL_LAYER_TOP */
    uint32_t safepath_io_timeout_ms;              /* 20：STFS_SAFEPATH_IO_TIMEOUT_MS */
    uint32_t safepath_max_depth;                  /* 20：STFS_SAFEPATH_MAX_DEPTH */
    uint32_t sp_device_magic;                     /* 20：STFS_SP_DEVICE_MAGIC */
    uint32_t blk_alloc_purpose_reclaim;           /* 70：STFS_BLK_ALLOC_PURPOSE_RECLAIM */
    uint32_t blk_alloc_purpose_normal;            /* 70：STFS_BLK_ALLOC_PURPOSE_NORMAL */
    uint32_t blk_alloc_purpose_emergency;         /* 70：STFS_BLK_ALLOC_PURPOSE_EMERGENCY */
    uint32_t blk_alloc_flag_allow_unknown_bad;    /* 70：STFS_BLK_ALLOC_FLAG_ALLOW_UNKNOWN_BAD */
} STFS_ALIGN8 stfs_kernel_consts_t;

#endif /* STFS_KERNEL_TYPES_H */
