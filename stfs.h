/*
 * stfs.h — StFS 对外 API（C ABI 单一事实源）
 * ============================================================================
 *
 * 本文件是 StFS 对外 API 的规范定义。`index.d.ts` 与 `API-设计文档.md`
 * 均以本文件为准；若三者出现不一致，以本文件为真。
 *
 * 覆盖的分层
 * ---------------------------------------------------------------------------
 *   L0 介质层   扇区读写 + CRC32C（无策略、无分配）
 *   L1 原语层   总账解析、引导文件表解析、日志区寻址、簇 IO
 *   L2 契约层   卷 / 文件 / 目录 / 事务 / 快照 / 子卷 / 维护 / 责任主体 / 窗口
 *   L3 数据面   共享内存 ring + 批量提交（热路径）
 *   L4 安全路径 L0+L1 的受限子集（零分配 / 零阻塞 / 零递归 / 零断言 /
 *               零复杂状态机）
 *
 *   L4 与 L2 **边界分离但语义对应**：L4 写入的数据 L2 必须能正确读取，
 *   反之亦然。无对应关系的操作（快照 / 去重 / 压缩 / RAID / 跨文件区分发 /
 *   块级整理）不属 L4 域，在 L4 入口上返回 STFS_ERR_SAFEPATH_FORBIDDEN。
 *
 * 命名与冲突规避
 * ---------------------------------------------------------------------------
 *   所有公开符号统一加 `stfs_` / `STFS_` 前缀。因此不会与下列既有名称冲突：
 *     - POSIX/libc：stat / open / read / write / dirent / flock / fsync
 *     - Windows：IRP / FILE_* / DEVICE_* / ERROR_*
 *     - NTFS 元数据名：$MFT / $LogFile / $Bitmap / $Boot
 *     本文件不定义、不改写上述任何名称，也不 #define 任何通用标识符。
 *
 * 单位约定
 * ---------------------------------------------------------------------------
 *   路径：UTF-8 字节串，长度显式，**非** NUL 终止；为与 NTFS 完全兼容
 *         需支持 WTF-8（含未配对代理对）。
 *   时间：纳秒（int64_t，Unix epoch）。
 *   容量：字节（uint64_t）。
 *   偏移：簇号（uint32_t）；区间为半开 [start, start + count)。
 *   比例：万分比整数（0..10000），避免浮点。
 *
 * 版本策略
 * ---------------------------------------------------------------------------
 *   1. 每个跨边界结构体首字段为 struct_size（由调用方填成自己编译时看到的
 *      大小）。只允许**尾部追加**字段，禁止改序 / 改宽 / 复用保留字段。
 *   2. 入口以函数指针表提供（stfs_api_v1_t），不依赖动态链接符号名，
 *      故 v1/v2 可在同一进程共存，且不占用全局符号命名空间。
 *   3. 能力用位域表达，**未知位必须被忽略**——这是向前兼容的基础。
 *   4. 跨 ABI 边界结构体一律 8 字节对齐（见 STFS_ALIGN8），避免不同编译器
 *      对同一结构体推导出不同对齐，导致共享内存与结构体数组静默错位。
 *
 * 验证
 * ---------------------------------------------------------------------------
 *   本文件中的 STFS_STATIC_ASSERT 已用 zig cc（C11）实际编译通过。
 *   布局字段变更会使编译失败，而不是在运行期静默错位。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef STFS_H
#define STFS_H

/*
 * 基础类型的来源：**只有这一处分派点**。
 *
 *   __KERNEL__  —— Linux 内核模块（kbuild）。两件实测事实逼出这一档：
 *     ① kbuild 传 `-nostdinc`，而 Ubuntu 的 `linux-headers-*` 树**不补**
 *        `-isystem $(CC -print-file-name=include)`（主线 Makefile 会补，这份不会）
 *        ⇒ `<stddef.h>` 直接 fatal error（T20 实测第一红点）；
 *     ② 即便把编译器自带头补回来，内核自己的 `<linux/types.h>` 把 `int64_t`
 *        定义成 `s64`(=long long)，而 gcc 的 `<stdint.h>` 定义成 `long`
 *        ⇒ `stdint-gcc.h:43: conflicting types for 'int64_t'`（T20 实测第二红点）。
 *     两条都不是"写法问题"，是**内核与 libc 的类型模型不同** ⇒ 内核档只能取内核的类型。
 *   __UEFI__ / 其它 —— 用户态、UEFI、Windows：标准 freestanding 头（编译器自带，不拉 libc）。
 *
 * 为什么可以接受在 ABI 头里出现 `__KERNEL__` 分支：它**不改任何布局**，
 * 只决定 `uint32_t` 这类名字从哪来；三档都必须能编译，且布局断言在每档都跑。
 * 判据：用户态 gcc/g++ 双编 + UEFI freestanding 预检 + 内核 kbuild 真编（T20）。
 */
#if defined(__KERNEL__)
#  include <linux/types.h>    /* 同时给出 uintN_t / intN_t / size_t（见该头 61/113 行） */
/*
 * 内核**不给** C99 的整数常量宏（它用自己的 `U64_C` 一族，在 <linux/const.h>）——
 * 而本头用 `UINT64_C(1) << n` 定义了 77 处能力位。不补这四行，内核档会停在
 * `implicit declaration of function 'UINT64_C'`（T20 实测第三红点）。
 * 只补本头用到的四个，语义与 <stdint.h> 一致（后缀决定类型宽度）。
 */
#  ifndef UINT64_C
#    define UINT64_C(v) v##ULL
#  endif
#  ifndef UINT32_C
#    define UINT32_C(v) v##U
#  endif
#  ifndef UINT16_C
#    define UINT16_C(v) v
#  endif
#  ifndef UINT8_C
#    define UINT8_C(v) v
#  endif
/*
 * 同理，内核也不给 C99 的**极限值宏**（它用 `U64_MAX` 一类）——而本头用 `UINT64_MAX` 做哨兵
 * （如 `STFS_CLUSTER_NONE`）。不补这几个，内核档会停在
 * `stfs.h:287: 'UINT64_MAX' undeclared`（T20 第 13 轮实测）。
 * 只补本头实际用到的；值与 C99 一致（全 1）。
 */
#  ifndef UINT64_MAX
#    define UINT64_MAX 0xFFFFFFFFFFFFFFFFULL
#  endif
#  ifndef UINT32_MAX
#    define UINT32_MAX 0xFFFFFFFFU
#  endif
#  ifndef INT64_MAX
#    define INT64_MAX 0x7FFFFFFFFFFFFFFFLL
#  endif
#  ifndef INT32_MAX
#    define INT32_MAX 0x7FFFFFFF
#  endif
#  ifndef SIZE_MAX
#    define SIZE_MAX ((size_t)-1)
#  endif
#else
#  include <stddef.h>
#  include <stdint.h>
#endif

#if defined(_WIN32)
#  define STFS_EXPORT __declspec(dllexport)
#  define STFS_IMPORT __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#  define STFS_EXPORT __attribute__((visibility("default")))
#  define STFS_IMPORT
#else
#  define STFS_EXPORT
#  define STFS_IMPORT
#endif

#ifdef __cplusplus
#  define STFS_EXTERN_C extern "C"
#else
#  define STFS_EXTERN_C extern
#endif

/* 结构体布局校验：C11 用 _Static_assert，C++ 用 static_assert，否则退化为
 * 编译期负数组（使布局漂移在编译期即失败，而不是运行期静默错位）。 */
#if defined(__cplusplus)
#  define STFS_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#  define STFS_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
#  define STFS_STATIC_ASSERT(cond, msg) \
     typedef char stfs_static_assert_##__LINE__[(cond) ? 1 : -1]
#endif

/*
 * 跨 ABI 边界结构体一律 8 字节对齐。
 *
 * 理由：结构体对齐属于 ABI 的一部分。若放任编译器按成员自然对齐推导，
 * 同一结构体在 System V AMD64 与 MSVC/Windows x64 下的 _Alignof 可能不同
 * （例如成员最大仅 4 字节的结构体，前者可能给 4、后者给 8），进而导致
 * sizeof 与数组成员步长不同——这在跨进程共享内存与跨模块传递结构体数组时
 * 是**静默错位**。统一钉死 8 字节可消除这一整类风险。
 *
 * 本文件所有结构体 typedef 均以 `} STFS_ALIGN8 <name>_t;` 收尾。
 */
#if defined(_MSC_VER)
#  define STFS_ALIGN8 __declspec(align(8))
#elif defined(__GNUC__) || defined(__clang__)
#  define STFS_ALIGN8 __attribute__((aligned(8)))
#else
#  define STFS_ALIGN8
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * 0a. 并发契约（v1.8.0 补：原先只写在 windows-driver 的注释里，等于每个平台各猜一次）
 *
 *   L4 安全路径：**单线程、无锁**（五条禁令之一：零复杂状态机）。
 *   L3 数据面  ：**单生产者 / 单消费者**（ring 的槽位状态机保证，COMMITTED 才可见）。
 *   L2 契约层  ：**多客户端、按责任主体并发**；缓存有效性只由 (kind,a,b)+gen 决定，
 *               因此不引入显式锁语义。
 *
 *   ⇒ **同一卷句柄不得被两个线程同时调用**（调用方必须自行串行化；不同卷句柄可并行）。
 *     实现可以在内部加锁，但契约不承诺它这么做——依赖"实现大概会加锁"是跨平台事故来源。
 * ========================================================================== */

/* ==========================================================================
 * 0. 版本与魔数
 * ========================================================================== */

#define STFS_ABI_MAJOR 1u
#define STFS_ABI_MINOR 25u
#define STFS_API_VERSION "1.24.0"

/* ── 磁盘格式版本族（v1.2.0 上收）──────────────────────────────────────────
 * **为什么上收**：这四个版本原先在四个包里**各定义一份、各起一个名**
 * （`20/stfs_disk_layout.h`、`30/stfs_storage_layout.h`、`40/stfs_meta_layout.h`、
 * `50/stfs_journal_layout.h`），本文件里一个都没有；而外部消费者
 * （Windows 驱动、卷管理工具）**必须**能一次问全"这卷是哪一版"，否则只能盲挂。
 * 更直接的理由：本文件既有的契约已写着"与 `stfs_disk_layout.h` 的推导规则不一致
 * **即判损坏**（布局演进必须走 `version`，不得静默漂移）"——那个 `version` 必须可读。
 *
 * **所有权（就近原则）**：值由**各层**拥有、可**各自独立演进**；本文件只收
 * "对外可读的名字与取值"，不接管任何一层的演进逻辑。
 * 各包应把自己的宏**别名**到这里的常量并加静态断言，**不再各写一个数字**。
 *
 * **取值 0 一律非法**：0 = 未格式化 / 头部损坏，与"版本 1"必须可区分。
 */
#define STFS_FORMAT_VERSION_DISK     1u  /* 主总账 / 引导表 / 卷定位（所有者：包 20） */
#define STFS_FORMAT_VERSION_STORAGE  1u  /* 簇头 / 位图分片 / 几何（所有者：包 30） */
#define STFS_FORMAT_VERSION_META     1u  /* 元数据对象与表（所有者：包 40） */
#define STFS_FORMAT_VERSION_JOURNAL  1u  /* 日志区头与条目（所有者：包 50） */

STFS_STATIC_ASSERT(STFS_FORMAT_VERSION_DISK >= 1u &&
                   STFS_FORMAT_VERSION_STORAGE >= 1u &&
                   STFS_FORMAT_VERSION_META >= 1u &&
                   STFS_FORMAT_VERSION_JOURNAL >= 1u,
                   "磁盘格式版本必须 >= 1（0 表示未格式化/损坏，必须可区分）");

/* ASCII "STFSENV1" 小端读作 u64 */
#define STFS_ENVELOPE_MAGIC   UINT64_C(0x31564E4553465453)
/* ASCII "STFSBUF1" */
#define STFS_RING_MAGIC       UINT64_C(0x3146554253465453)
/* ASCII "STFSBTB1" */
#define STFS_BOOT_TABLE_MAGIC UINT64_C(0x3142544253465453)
/* 主总账魔数，ASCII "STFSLDG1"（盘上布局见开发包 20 的 stfs_disk_layout.h；
 * safepath 的 ledger_parse 校验本值）。 */
#define STFS_LEDGER_MAGIC     UINT64_C(0x3147444C53465453)

#define STFS_RING_SLOT_SIZE        4096u
#define STFS_RING_SLOT_HEADER_SIZE 128u
#define STFS_RING_PAYLOAD_MAX      (STFS_RING_SLOT_SIZE - STFS_RING_SLOT_HEADER_SIZE)

#define STFS_PATH_MAX_BYTES 32768u
#define STFS_NAME_MAX_BYTES 255u

/* ==========================================================================
 * 0b. 分区表标识（磁盘格式层，非运行时 API 入口）
 *
 *     这两个值用于让**其他操作系统**在不解剖卷内部结构的前提下识别本分区，
 *     并做到"看到后不自动挂载、不自动格式化"。
 *
 *     取值依据（util-linux 2.42.3 权威表）：
 *       include/pt-mbr-partnames.h   已分配的 MBR 类型字节共 101 个
 *       include/pt-gpt-partnames.h   已分配的 GPT 类型 GUID 共 224 个
 *
 *     MBR 0x7F：
 *       - 该值在权威表中**完全未出现**（未分配）；
 *       - 它是 0x80 密集分配块之前的最后一个未分配值
 *         （0x70 DiskSecure Multi-Boot / 0x75 PC/IX / 0x80 Old Minix）；
 *       - 刻意避开 0x8E —— 该值是 **Linux LVM**，会让 Linux 侧的 LVM 探测
 *         逻辑误认并可能触发自动激活，与本文件系统的目标直接相悖。
 *
 *     GPT 类型 GUID：
 *       - 随机生成的 v4 UUID（122 位有效随机），已校验版本位为 4、
 *         变体位符合 RFC 4122，且与权威表 224 个已知 GUID 无冲突；
 *       - 刻意避开 EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 —— 该值是
 *         **Microsoft 基本数据**，正是会被 Windows 自动挂载并提示格式化的
 *         类型，用户误点"格式化"即造成数据丢失。
 *
 *     注意：本文件系统自身不需要读取这两个常量（它们是给别的 OS 看的）；
 *     在此定义是为了让格式定义与 API 规范同源，便于工具与测试引用。
 * ========================================================================== */

/** MBR 分区类型字节。 */
#define STFS_MBR_TYPE_BYTE 0x7Fu
/** GPT 分区类型 GUID（RFC 4122 v4，随机生成）。 */
#define STFS_GPT_TYPE_GUID "13073c46-c0da-4696-817f-6d12902515e3"

STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE != 0x8E, "0x8E 是 Linux LVM，不可用作本文件系统类型");
STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE >= 0x01 && STFS_MBR_TYPE_BYTE <= 0xFF,
                   "MBR 类型字节必须在 0x01-0xFF");
STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE != 0xEE, "0xEE 是 GPT 保护分区，不可占用");
STFS_STATIC_ASSERT(STFS_MBR_TYPE_BYTE != 0xEF, "0xEF 是 EFI 系统分区，不可占用");

/* ==========================================================================
 * 1. 安全路径规范常量（L4）
 *    这些数字是**契约**，不是实现细节，必须可被机械核对。
 * ========================================================================== */

/** 单次 I/O 硬性超时（毫秒）。超时即返回错误。 */
#define STFS_SAFEPATH_IO_TIMEOUT_MS 100u
/** 最大下探深度。注意：这是**调用/结构深度**，不是数据分层数。 */
#define STFS_SAFEPATH_MAX_DEPTH     16u
/** 事件记录定长大小（字节）。追加以定长记录为单位。 */
#define STFS_SAFEPATH_EVENT_SIZE    64u

/* ==========================================================================
 * 2. 基础类型
 * ========================================================================== */

typedef int32_t  stfs_status_t;   /* 负值为错误，0 为成功（STFS_OK） */
typedef uint64_t stfs_seq_t;      /* 单调提交序号；0 表示"无" */
typedef uint64_t stfs_gen_t;      /* 责任主体世代号；0 为非法值 */
typedef uint64_t stfs_handle_t;   /* 不透明句柄；0 为无效 */
typedef uint64_t stfs_file_id_t;
typedef uint64_t stfs_folder_id_t;
typedef uint64_t stfs_txn_id_t;
typedef uint64_t stfs_snapshot_id_t;
typedef uint64_t stfs_subvol_id_t;
typedef uint64_t stfs_cluster_t;  /* 簇号（B7：地址宽度 u32→u64；4 KiB 簇不再有 16 TiB 天花板） */

#define STFS_HANDLE_INVALID ((stfs_handle_t)0)
#define STFS_TXN_AUTO       ((stfs_txn_id_t)0)

/** 「**没有**簇 / 未知位置」的哨兵（v1.10.0）。
 *  ⚠️ **簇 0 是合法簇号**（卷首簇），绝不可再拿 0 表示「无对象」——
 *  那会让卷首簇永远无法通过回收面释放（70 的脚印面原先把 0 当哨兵，实测潜伏缺陷）。
 *  凡「无父日志区 / 无新区块 / 未知归属」一律用本值。 */
#define STFS_CLUSTER_NONE   UINT64_MAX

/** 实体 ID 与世代：带版本的双字，避免"ID 复用"造成缓存误命中。
 *
 *  ⚠️ **v1 ABI 未使用此类型**（保留）。v1 的 ID 与世代是分开传递的
 *  （如 `stfs_subject_t.gen`）；实现不得假设它出现在任何 v1 签名里。
 *  若 v1.1+ 启用，本注释需同步更新并记入变更清单。 */
typedef struct stfs_id_version {
    uint64_t   id;
    stfs_gen_t gen;
} STFS_ALIGN8 stfs_id_version_t;

/* ==========================================================================
 * 3. 错误码
 *    负值域：便于 `if (rc < 0)` 判定，且不与 errno 正数混用。
 * ========================================================================== */

#define STFS_OK                               0

/* 通用 / 生命周期 */
#define STFS_ERR_NOT_READY                   (-1)
#define STFS_ERR_BUSY                        (-2)
#define STFS_ERR_TIMEOUT                     (-3)
#define STFS_ERR_NOT_SUPPORTED               (-4)
#define STFS_ERR_VERSION_MISMATCH            (-5)
#define STFS_ERR_CORRUPT                     (-6)
#define STFS_ERR_NOT_MOUNTED                 (-7)
#define STFS_ERR_ALREADY_MOUNTED             (-8)

/* 版本协商 */
#define STFS_ERR_ABI_MISMATCH               (-10)
#define STFS_ERR_STRUCT_SIZE_INVALID        (-11)

/* 入参 */
#define STFS_ERR_INVALID_ARG                (-20)
#define STFS_ERR_INVALID_PATH               (-21)
#define STFS_ERR_INVALID_ENVELOPE           (-22)
#define STFS_ERR_INVALID_HANDLE             (-23)
#define STFS_ERR_BUFFER_TOO_SMALL           (-24)
#define STFS_ERR_PATH_TOO_LONG              (-25)
#define STFS_ERR_NAME_INVALID               (-26)
#define STFS_ERR_ALIGN_INVALID              (-27)

/* 路径 / 命名语义 */
#define STFS_ERR_NOT_FOUND                  (-40)
#define STFS_ERR_ALREADY_EXISTS             (-41)
#define STFS_ERR_NOT_DIR                    (-42)
#define STFS_ERR_IS_DIR                     (-43)
#define STFS_ERR_DIR_NOT_EMPTY              (-44)
#define STFS_ERR_NAME_CONFLICT              (-45)
#define STFS_ERR_IS_CONTAINED               (-46)
#define STFS_ERR_CROSS_VOLUME               (-47)

/* 权限 / 状态 */
#define STFS_ERR_ACCESS_DENIED              (-60)
#define STFS_ERR_READ_ONLY                  (-61)
#define STFS_ERR_NOT_BOOT_VOLUME            (-62)
#define STFS_ERR_SUBJECT_FROZEN             (-63)

/* 空间 */
#define STFS_ERR_NO_SPACE                   (-70)
#define STFS_ERR_QUOTA_EXCEEDED             (-71)
#define STFS_ERR_EMERGENCY_RESERVE_CONSUMED (-72)

/* 事务 */
#define STFS_ERR_TXN_ABORTED                (-80)
#define STFS_ERR_TXN_CONFLICT               (-81)
#define STFS_ERR_TXN_TOO_LARGE              (-82)

/* 日志 / 跨文件区 */
#define STFS_ERR_JOURNAL_FULL               (-90)
#define STFS_ERR_CROSSFILE_REGION_FULL      (-91)
#define STFS_ERR_DISTRIBUTION_PENDING       (-92)

/* 恢复 / 降级链 */
#define STFS_ERR_LEDGER_PRIMARY_CORRUPT    (-100)
#define STFS_ERR_LEDGER_SECONDARY_CORRUPT  (-101)
#define STFS_ERR_RECOVERY_REQUIRED         (-102)

/* 责任主体（缓存一致性） */
#define STFS_ERR_SUBJECT_STALE             (-110)
#define STFS_ERR_SUBJECT_UNKNOWN           (-111)

/* 安全 / 完整性（严重） */
/** 数据已写入但完整性不确定。**终局，不可重试**。 */
#define STFS_ERR_INTEGRITY_UNCERTAIN       (-120)
#define STFS_ERR_DEVICE_WRITE_PROTECTED    (-121)

/* 安全路径专属 */
/**
 * **写已成功**（经一次快速最小重试），补充工作已登记为高优先事件。
 * 虽为负值但**不是失败，更不是重发信号**：调用方**禁止**重发同一写请求
 * （重发会造成双写）；应当做的是排空高优先事件（event_drain）并确认
 * 补充完成。明细见 stfs_safe_io_result_t 与 sector_write 的返回值表。
 */
#define STFS_ERR_SAFEPATH_QUICK_RETRY_DONE  (-130)
/** 事件区（含借用紧急空间）已满，无法登记延后完成事件。终局。 */
#define STFS_ERR_SAFEPATH_EVENT_LOG_EXHAUSTED (-131)
/** 深度超限（上限 STFS_SAFEPATH_MAX_DEPTH）。 */
#define STFS_ERR_SAFEPATH_DEPTH_EXCEEDED    (-132)
/** 该操作不属 L4 域（需要策略或分配）。 */
#define STFS_ERR_SAFEPATH_FORBIDDEN         (-133)
/**
 * 追加失败：**数据已写入，但完整性不确定**。终局。
 *
 * 三种结果里最需要被区分的一类：
 *   - 数据未写入              -> 可重试
 *   - 数据可能写了一半        -> 靠 CRC32C 识别并丢弃
 *   - 数据已写入、完整性不确定 -> **不可重试**（重试会制造第二次不确定），
 *                                必须靠 CRC32C 事后核验 + 降级链处置
 * 它正是"主总账校验和不过 -> 走副总账"这条路径的具体成因。
 */
#define STFS_ERR_SAFEPATH_APPEND_UNCERTAIN  (-134)
/**
 * v1.20.0：该卷的**写租约已被别的实例持有**（盘上 owner 租约 CAS 失败）。
 *
 * 为什么单独给一个码，不复用 `STFS_ERR_ALREADY_MOUNTED`：后者的语义是"**本实例**已经挂载了"，
 * 上层对它的处置是"重复挂载 → 幂等返回/报错即可"；而租约冲突意味着**另一台机器/另一个实例正在写**，
 * 正确处置是"提示用户或降级只读"，两者混用会让上层做出相反的动作（重试 vs 退让）。
 */
#define STFS_ERR_VOLUME_LEASED              (-135)

/* ==========================================================================
 * 4. 能力与特性位
 *    全部为位域。**未知位必须被忽略**（向前兼容的基础）。
 * ========================================================================== */

/** 实现的编译期能力：此二进制是否具备该功能。 */
#define STFS_CAP_SNAPSHOTS              (UINT64_C(1) << 0)
#define STFS_CAP_SUBVOLUMES             (UINT64_C(1) << 1)
#define STFS_CAP_COMPRESSION            (UINT64_C(1) << 2)
#define STFS_CAP_ENCRYPTION             (UINT64_C(1) << 3)
#define STFS_CAP_DEDUP                  (UINT64_C(1) << 4)
#define STFS_CAP_RAID                   (UINT64_C(1) << 5)
#define STFS_CAP_NAND_CACHE             (UINT64_C(1) << 6)
#define STFS_CAP_RAID_PARITY            (UINT64_C(1) << 7)
/** 实现具备引导能力（**实现属性**，不等于卷可引导）。 */
#define STFS_CAP_BOOT                   (UINT64_C(1) << 8)
#define STFS_CAP_SAFEPATH               (UINT64_C(1) << 9)
#define STFS_CAP_SSD_SEMANTIC_PLACEMENT (UINT64_C(1) << 10)
#define STFS_CAP_DEVICE_HEALTH_MONITOR  (UINT64_C(1) << 11)
#define STFS_CAP_BAD_SECTOR_BITMAP      (UINT64_C(1) << 12)
#define STFS_CAP_CROSSFILE_REGION       (UINT64_C(1) << 13)
#define STFS_CAP_PROGRAM_FOLDERS        (UINT64_C(1) << 14)
#define STFS_CAP_DEFERRED_EVENT_LOG     (UINT64_C(1) << 15)
#define STFS_CAP_SNAPSHOT_CLONE         (UINT64_C(1) << 16)
#define STFS_CAP_SENDRECV               (UINT64_C(1) << 17)
#define STFS_CAP_QUOTA                  (UINT64_C(1) << 18)
#define STFS_CAP_CIFS_SEMANTICS         (UINT64_C(1) << 19)
#define STFS_CAP_POSIX_SEMANTICS        (UINT64_C(1) << 20)
#define STFS_CAP_CASE_INSENSITIVE       (UINT64_C(1) << 21)
#define STFS_CAP_CASE_PRESERVING        (UINT64_C(1) << 22)
#define STFS_CAP_INTEGRITY_CHECKSUMS    (UINT64_C(1) << 23)
/** v1.8.0：实现支持 TRIM/discard（设备级）。卷属性里不设对应位——它是设备能力，不是卷属性。 */
#define STFS_CAP_DISCARD                (UINT64_C(1) << 24)
/** v1.9.0：实现支持备用数据流（NTFS ADS 同构面）。 */
#define STFS_CAP_ADS                    (UINT64_C(1) << 25)
/** v1.9.0：实现支持稀疏文件（空洞不占簇，且空洞分布**对外可观察**）。 */
#define STFS_CAP_SPARSE_FILES           (UINT64_C(1) << 26)

/**
 * 卷属性：挂载时**探测**得出，不是声明。
 *
 * 关键区分（混淆二者是这类设计最常见的兼容性事故来源）：
 *   STFS_CAP_BOOT          = "此实现具备引导能力"（实现属性）
 *   STFS_VOLATTR_BOOTABLE  = "此卷可引导"（卷属性，探测得出）
 */
#define STFS_VOLATTR_BOOTABLE               (UINT64_C(1) << 0)
#define STFS_VOLATTR_HAS_SECONDARY_LEDGER   (UINT64_C(1) << 1)
#define STFS_VOLATTR_HAS_FRAGMENT_BACKUP    (UINT64_C(1) << 2)
#define STFS_VOLATTR_HAS_CROSSFILE_REGION   (UINT64_C(1) << 3)
#define STFS_VOLATTR_HAS_NAND_CACHE         (UINT64_C(1) << 4)
#define STFS_VOLATTR_HAS_JOURNAL_LAYERS     (UINT64_C(1) << 5)
#define STFS_VOLATTR_HAS_PROGRAM_FOLDERS    (UINT64_C(1) << 6)
#define STFS_VOLATTR_HAS_SNAPSHOTS          (UINT64_C(1) << 7)
#define STFS_VOLATTR_HAS_BAD_SECTOR_BITMAP  (UINT64_C(1) << 8)
/** 已从紧急保留中借出空间。 */
#define STFS_VOLATTR_EMERGENCY_RESERVE_BORROWED (UINT64_C(1) << 9)
#define STFS_VOLATTR_DIRTY_FROM_CRASH       (UINT64_C(1) << 10)
#define STFS_VOLATTR_READ_ONLY_MOUNTED      (UINT64_C(1) << 11)
/** 卷需要日志重放（上次挂载/写入未完成）。**粘住**：重放成功后才能清。
 *  与 STFS_VOLATTR_DIRTY_FROM_CRASH 是**两件事**：前者是“日志还没重放完”，后者是“上次崩了”；
 *  对 OS 而言它们合成一个问题：“这卷要不要检查”。 */
#define STFS_VOLATTR_NEEDS_REPLAY           (UINT64_C(1) << 12)

/** 可设定的卷特性（挂载后可修改的子集）。 */
#define STFS_FEATURE_COMPRESSION            (UINT64_C(1) << 0)
#define STFS_FEATURE_DEDUP                  (UINT64_C(1) << 1)
#define STFS_FEATURE_ENCRYPTION             (UINT64_C(1) << 2)
#define STFS_FEATURE_SSD_SEMANTIC_PLACEMENT (UINT64_C(1) << 3)
#define STFS_FEATURE_PROGRAM_FOLDER_AUTODETECT (UINT64_C(1) << 4)
#define STFS_FEATURE_NAND_CACHE             (UINT64_C(1) << 5)
#define STFS_FEATURE_AUTO_DEFRAG            (UINT64_C(1) << 6)
#define STFS_FEATURE_AUTO_RESERVE_RECLAIM   (UINT64_C(1) << 7)
#define STFS_FEATURE_CASE_INSENSITIVE       (UINT64_C(1) << 8)

/** 挂载标志。 */
#define STFS_MOUNT_READ_ONLY                (UINT64_C(1) << 0)
#define STFS_MOUNT_NO_REPAIR                (UINT64_C(1) << 1)
#define STFS_MOUNT_SYNCHRONOUS              (UINT64_C(1) << 2)
#define STFS_MOUNT_SKIP_RECOVERY            (UINT64_C(1) << 3)
#define STFS_MOUNT_NO_CACHE                 (UINT64_C(1) << 4)
#define STFS_MOUNT_ALLOW_DOWNGRADE_SECONDARY (UINT64_C(1) << 5)
/** v1.22.0：**可写挂载时允许建表**（空卷首挂 / 重建表）。
 *
 * 为什么必须是**显式位**而不是"非只读就自动建表"：建表是**写盘**动作。
 * 自动建会让「只读诊断工具改成 RW 打开看看」这种用法**意外写盘** —— 那是把策略推断当成了用户意图。
 * ⇒ 意图由调用方显式表达；05 把它映射到 40 的 `STFS_META_OPEN_INIT_TABLES`。
 *
 * 与 `STFS_MOUNT_READ_ONLY` 同时给 ⇒ `INVALID_ARG`（自相矛盾：只读挂载不许建表）。 */
#define STFS_MOUNT_INIT_TABLES              (UINT64_C(1) << 6)
#define STFS_MOUNT_CASE_INSENSITIVE         (UINT64_C(1) << 6)
#define STFS_MOUNT_AS_BOOT_VOLUME           (UINT64_C(1) << 7)

/* ---------------------------------------------------------------------------
 * 位域宽度契约（v1.0.1 加固）
 *
 * 所有位域族（CAP / VOLATTR / FEATURE / MOUNT / ATTR_PATCH 为 `#define` 风格；
 * ACCESS / SHARE / FILE_FLAG 为枚举风格）当前**最高位 ≤ 23**，全部落在 32 位内。
 *
 * 为什么必须编译期锁定：绑定层（JS/TS）的位运算（`&` `|` `<<`）会强制
 * 截断为 **32 位有符号整数**。而本 ABI 承诺"未知位必须被忽略"以便前向兼容——
 * 一旦将来把某个能力位加到 bit ≥ 32，绑定层会在**不报错**的情况下算错标志，
 * 表现为"能力位集体失灵"。下面的断言让这种情况在 C 编译期就失败，
 * 从而强制开启"绑定层改用 bigint"的对话。
 *
 * 若确需使用 bit ≥ 32：必须同步修改 index.d.ts 把对应字段改为 bigint，
 * 并更新本段的最高位断言。
 *
 * 下方断言覆盖 `#define` 风格的四个族；枚举风格的 ACCESS / SHARE / FILE_FLAG
 * 由 `verify/consistency_check.py` 的第 5 节机械核对（两种风格都必须守住 31 位）。
 * ------------------------------------------------------------------------- */
STFS_STATIC_ASSERT(STFS_CAP_SPARSE_FILES <= (UINT64_C(1) << 31),
                   "能力位不得超过 bit 31：绑定层位运算限 32 位，超出需改用 bigint");
STFS_STATIC_ASSERT(STFS_VOLATTR_READ_ONLY_MOUNTED <= (UINT64_C(1) << 31),
                   "卷属性位不得超过 bit 31（同上）");
STFS_STATIC_ASSERT(STFS_FEATURE_CASE_INSENSITIVE <= (UINT64_C(1) << 31),
                   "卷特性位不得超过 bit 31（同上）");
STFS_STATIC_ASSERT(STFS_MOUNT_AS_BOOT_VOLUME <= (UINT64_C(1) << 31),
                   "挂载标志位不得超过 bit 31（同上）");

/* ==========================================================================
 * 5. 责任主体（缓存一致性的唯一权威粒度）
 * ========================================================================== */

typedef enum stfs_subject_kind {
    /** 卷级：仅用于挂载/卸载等整卷结构变更。**不可**用于常规变更。 */
    STFS_SUBJECT_VOLUME           = 0,
    /** 文件：元数据、inode、簇映射。 */
    STFS_SUBJECT_FILE             = 1,
    /** 文件夹日志区：目录列表、子文件夹偏移。 */
    STFS_SUBJECT_FOLDER_LOG       = 2,
    /** 父日志条目：类型标记（普通/程序）。 */
    STFS_SUBJECT_PARENT_LOG_ENTRY = 3,
    /** extent：块空闲池归属、预留量。 */
    STFS_SUBJECT_EXTENT           = 4,
    /** 坏道位图分片。 */
    STFS_SUBJECT_BAD_SECTOR_SHARD = 5,
    /** 跨文件区条目。 */
    STFS_SUBJECT_CROSSFILE_ENTRY  = 6,
    /** 延后完成事件队列中的条目。 */
    STFS_SUBJECT_DEFERRED_EVENT   = 7
} stfs_subject_kind_t;

/**
 * @brief 最小责任主体标识（40 字节，可持久、可寻址）。
 *
 * 这是缓存一致性的**唯一**权威粒度：任何缓存条目的有效性只由
 * (kind, a, b) + gen 决定，**不由卷级或全局事务号决定**。
 * 因此一次变更只会失效它实际触及的主体，不会引发失效风暴。
 */
typedef struct stfs_subject {
    uint32_t   kind;      /* stfs_subject_kind_t */
    uint32_t   reserved0;
    /** kind 相关（v1 权威表，与开发包《10-公共约定》§6 一致）：
     *  FILE             a = FileId
     *  FOLDER_LOG       a = FolderId
     *  PARENT_LOG_ENTRY a = FolderId
     *  EXTENT           a = 起始簇
     *  BAD_SECTOR_SHARD a = 分片号
     *  CROSSFILE_ENTRY  a = 条目序号
     *  DEFERRED_EVENT   a = 受影响位置（v1：LBA） */
    uint64_t   a;
    /** b 的语义随 kind：EXTENT = 簇数；PARENT_LOG_ENTRY = 条目下标；
     *  DEFERRED_EVENT = 受影响扇数（v1）；其余 kind 为 0。 */
    uint64_t   b;
    /** 该主体当前世代。校验缓存时比较此值，不等即失效。 */
    stfs_gen_t gen;
    uint64_t   reserved1;
} STFS_ALIGN8 stfs_subject_t;

STFS_STATIC_ASSERT(sizeof(stfs_subject_t) == 40, "stfs_subject_t 必须为 40 字节");

/**
 * 主体生命周期（升降层专用）。
 *
 * 冻结语义：进入 STFS_SUBJECT_STATE_FROZEN 后**不再接受任何新增**，
 * 新写入必须返回 STFS_ERR_SUBJECT_FROZEN，**不得静默接受**——否则会出现
 * 两个都"看起来有效"的主体，这是最坏情况。
 */
typedef enum stfs_subject_state {
    STFS_SUBJECT_STATE_ACTIVE     = 0, /* 可读写，缓存可直接信任 */
    STFS_SUBJECT_STATE_FROZEN     = 1, /* 拒绝新写入；缓存按 map 转换或丢弃 */
    STFS_SUBJECT_STATE_CONVERTING = 2, /* 预算内增量转换，**可中断续作** */
    STFS_SUBJECT_STATE_DEAD       = 3  /* 必须整体丢弃 */
} stfs_subject_state_t;

/** 冻结主体的世代映射项：把旧缓存条目一次性转换到新身份。 */
typedef struct stfs_subject_map {
    uint32_t       struct_size;
    uint32_t       reserved0;
    stfs_subject_t old_subject;
    /** 新身份。a/b 为 0 且 gen 为 0 表示无法转换，只能整体丢弃。 */
    stfs_subject_t next_subject;
    uint32_t       state;      /* stfs_subject_state_t */
    uint32_t       reserved1;
    /** 转换断点（实现私有语义）。支持中断后从断点续作，不要求从头来。 */
    uint64_t       cursor;
} STFS_ALIGN8 stfs_subject_map_t;

/* ==========================================================================
 * 6. 契约层请求 / 响应外壳（跨进程，需要序列化）
 *
 *    统一外壳的意义：所有操作走同一条纪律。热路径只是"零拷贝 + 批量化"
 *    的同一语义加速形态，而不是另一套接口——这使新增操作不破坏旧实现。
 * ========================================================================== */

/** 操作码。高 8 位为平面号，便于按平面分发与版本化。 */
typedef enum stfs_opcode {
    STFS_OP_NONE = 0x0000,

    /* 平面 0x01：生命周期 */
    STFS_OP_VOLUME_OPEN    = 0x0101,
    STFS_OP_VOLUME_CLOSE   = 0x0102,
    STFS_OP_VOLUME_QUERY   = 0x0103,
    STFS_OP_VOLUME_FLUSH   = 0x0104,
    /* v1.2.0 追加（MINOR）：**58 个操作码里原先没有任何创建/格式化操作**，
     * 而 `AC-A0.8` 要求"系统能经驱动的分区管理模块做原生管理（创建 / 移除 /
     * 调整 / **格式化**）"⇒ 格式化必须有对外操作码。分区表项本身不属 FS 契约
     * （见 `STFS_MBR_TYPE_BYTE` / `STFS_GPT_TYPE_GUID`），故只补这一个。 */
    STFS_OP_VOLUME_FORMAT  = 0x0105,
    /** v1.10.0：轻量卷识别（不建上下文、不分配、不取句柄）。 */
    STFS_OP_VOLUME_IDENTIFY = 0x0106,

    /* 平面 0x02：文件数据 */
    STFS_OP_FILE_OPEN      = 0x0201,
    STFS_OP_FILE_CLOSE     = 0x0202,
    STFS_OP_FILE_READ      = 0x0203,
    STFS_OP_FILE_WRITE     = 0x0204,
    STFS_OP_FILE_SEEK      = 0x0205,
    STFS_OP_FILE_TRUNCATE  = 0x0206,
    STFS_OP_FILE_GET_ATTR  = 0x0207,
    STFS_OP_FILE_SET_ATTR  = 0x0208,
    STFS_OP_FILE_IOCTL     = 0x0209,
    /** v1.9.0：枚举某文件的备用数据流（ADS）。 */
    STFS_OP_FILE_STREAM_ENUM   = 0x020A,
    /** v1.9.0：删除某文件的备用数据流。 */
    STFS_OP_FILE_STREAM_REMOVE = 0x020B,
    /** v1.9.0：枚举文件的 extent（数据/空洞/未写）。稀疏语义的**唯一**观察面。 */
    STFS_OP_FILE_EXTENT_QUERY  = 0x020C,
    /** v1.9.0：字节范围锁（SMB/CIFS 与 POSIX fcntl 的同构面）。 */
    STFS_OP_FILE_LOCK          = 0x020D,
    STFS_OP_FILE_UNLOCK        = 0x020E,

    /* 平面 0x03：目录 */
    STFS_OP_DIR_ENUM       = 0x0301,
    STFS_OP_DIR_CREATE     = 0x0302,
    STFS_OP_DIR_REMOVE     = 0x0303,
    STFS_OP_DIR_RENAME     = 0x0304,
    STFS_OP_DIR_LINK       = 0x0305,
    STFS_OP_DIR_SET_PROGRAM_FOLDER = 0x0306,

    /* 平面 0x04：事务 / 持久化 */
    STFS_OP_TXN_BEGIN      = 0x0401,
    STFS_OP_TXN_COMMIT     = 0x0402,
    STFS_OP_TXN_ABORT      = 0x0403,
    STFS_OP_CHECKPOINT     = 0x0404,

    /* 平面 0x05：快照 / 子卷 */
    STFS_OP_SNAPSHOT_CREATE  = 0x0501,
    STFS_OP_SNAPSHOT_DESTROY = 0x0502,
    STFS_OP_SNAPSHOT_LIST    = 0x0503,
    STFS_OP_SNAPSHOT_CLONE   = 0x0504,
    STFS_OP_SUBVOL_CREATE    = 0x0505,
    STFS_OP_SUBVOL_DESTROY   = 0x0506,
    STFS_OP_SUBVOL_LIST      = 0x0507,
    /** v1.9.0：send/recv 流式复制（btrfs send/receive 同构面）。 */
    STFS_OP_SEND_BEGIN       = 0x0508,
    STFS_OP_SEND_READ        = 0x0509,
    STFS_OP_SEND_END         = 0x050A,
    STFS_OP_RECV_STREAM      = 0x050B,

    /* 平面 0x06：维护 */
    STFS_OP_FS_CHECK       = 0x0601,
    STFS_OP_DEFRAG         = 0x0602,
    STFS_OP_COMPACT        = 0x0603,
    STFS_OP_RECLAIM        = 0x0604,
    STFS_OP_EVENT_DRAIN    = 0x0605,
    STFS_OP_EVENT_ACK      = 0x0606,
    STFS_OP_BAD_SECTOR_REPORT = 0x0607,
    STFS_OP_DEVICE_HEALTH  = 0x0608,
    STFS_OP_PROGRESS_QUERY = 0x0609,
    /** v1.8.0：TRIM/discard（设备级丢弃提示）。**不属 L4**（需要设备能力协商）。 */
    STFS_OP_DISCARD        = 0x060A,
    /** v1.8.0：空闲空间枚举（分配器唯一权威的对外证明面）。 */
    STFS_OP_ALLOC_WALK     = 0x060B,
    /** v1.9.0：配额（按责任主体计量）。 */
    STFS_OP_QUOTA_GET      = 0x060C,
    STFS_OP_QUOTA_SET      = 0x060D,
    /** v1.9.0：SSD 语义化放置提示（ZNS/FDP 同构面；**不属 L4**）。 */
    STFS_OP_PLACE_HINT     = 0x060E,

    /* 平面 0x07：责任主体 / 缓存一致性 */
    STFS_OP_SUBJECT_QUERY      = 0x0701,
    STFS_OP_SUBJECT_GEN_MAP    = 0x0702,
    STFS_OP_SUBJECT_INVALIDATE = 0x0703,
    STFS_OP_SUBJECT_FREEZE     = 0x0704,
    STFS_OP_SUBJECT_HANDOVER   = 0x0705,

    /* 平面 0x08：窗口（移交裁定 / 歧义消解） */
    STFS_OP_WINDOW_BEGIN   = 0x0801,
    STFS_OP_WINDOW_COMMIT  = 0x0802,
    STFS_OP_WINDOW_STATUS  = 0x0803,

    /* 平面 0x09：引导（仅可引导卷） */
    STFS_OP_BOOT_TABLE_READ = 0x0901,
    STFS_OP_BOOT_HANDOVER   = 0x0902,
    STFS_OP_BOOT_STAGE      = 0x0903,

    /* 平面 0x0A：安全路径（L4，不跨 IPC，仅本地调用） */
    STFS_OP_SAFE_SECTOR_READ      = 0x0A01,
    STFS_OP_SAFE_SECTOR_WRITE     = 0x0A02,
    STFS_OP_SAFE_VERIFY           = 0x0A03,
    STFS_OP_SAFE_LEDGER_PARSE     = 0x0A04,
    STFS_OP_SAFE_BOOT_TABLE_PARSE = 0x0A05,
    STFS_OP_SAFE_KERNEL_READ      = 0x0A06,
    STFS_OP_SAFE_EVENT_APPEND     = 0x0A07
} stfs_opcode_t;

/** @brief 契约层请求外壳。定长 48 字节头 + 变长载荷。 */
typedef struct stfs_envelope {
    uint64_t      magic;       /* = STFS_ENVELOPE_MAGIC */
    uint32_t      struct_size; /* = 48 + payload_len，用于跨版本大小协商 */
    uint32_t      opcode;      /* stfs_opcode_t */
    uint64_t      flags;       /* 按 opcode 解释；未知位必须被忽略 */
    stfs_txn_id_t txn_id;      /* STFS_TXN_AUTO 表示自动分配 */
    uint64_t      session_id;  /* 会话/连接 ID，多客户端区分 */
    uint32_t      payload_len;
    uint32_t      reserved0;
} STFS_ALIGN8 stfs_envelope_t;

STFS_STATIC_ASSERT(sizeof(stfs_envelope_t) == 48, "stfs_envelope_t 必须为 48 字节");

/** @brief 契约层响应外壳头。 */
typedef struct stfs_reply_head {
    uint64_t      magic;
    uint32_t      struct_size;
    uint32_t      opcode;
    stfs_status_t status;
    uint32_t      affected_count; /* 本次操作实际触及的责任主体数量 */
    stfs_seq_t    commit_seq;     /* 经批量提交则返回其序号；否则 0 */
    uint64_t      reserved0;
} STFS_ALIGN8 stfs_reply_head_t;

STFS_STATIC_ASSERT(sizeof(stfs_reply_head_t) == 40, "stfs_reply_head_t 必须为 40 字节");

/* ==========================================================================
 * 7. 数据面：共享内存 ring + 批量提交（热路径）
 *
 *    正确性前提：只有 state == COMMITTED 的槽位才是可见的已提交结果；
 *    COMMITTED 之前的内容一律不可读（防止读到撕裂的元数据）。
 * ========================================================================== */

/** 槽位状态：生产者与消费者之间的唯一同步点。 */
typedef enum stfs_slot_state {
    STFS_SLOT_FREE      = 0x00, /* 空闲，可被生产者占用 */
    STFS_SLOT_WRITING   = 0x01, /* 内容不完整，**不可读** */
    STFS_SLOT_COMMITTED = 0x02, /* 内容完整可见；生产者以 release 语义发布 */
    STFS_SLOT_ACKED     = 0x03, /* 消费者已确认消费 */
    STFS_SLOT_ABORTED   = 0xFE  /* 生产者已回退；内容不可读 */
} stfs_slot_state_t;

/** @brief ring 头部。 */
typedef struct stfs_ring_header {
    uint64_t   magic;          /* = STFS_RING_MAGIC */
    uint32_t   struct_size;    /* 本结构体大小，用于版本协商 */
    uint16_t   abi_major;
    uint16_t   abi_minor;
    uint32_t   capacity;       /* 槽位总数，必须是 2 的幂 */
    uint32_t   slot_size;      /* 通常为 STFS_RING_SLOT_SIZE */
    uint64_t   total_bytes;    /* header + capacity * slot_size */
    uint64_t   head;           /* 生产者已分配到的槽位下标（单调） */
    stfs_seq_t committed_seq;  /* 生产者已提交的最高序号（单调） */
    stfs_seq_t acked_seq;      /* 消费者已确认最高序号；**可跳跃** */
    uint32_t   free_slots;     /* 近似值，用于背压 */
    uint32_t   flags;
} STFS_ALIGN8 stfs_ring_header_t;

/**
 * @brief ring 槽位头部（恰好 128 字节）。其后紧跟
 *        payload[STFS_RING_PAYLOAD_MAX]。
 *
 * 槽位总大小恒为 STFS_RING_SLOT_SIZE（4096）。
 */
typedef struct stfs_ring_slot {
    uint64_t   index;       /* 期望的槽位下标，用于检测 ring 包装错误 */
    stfs_seq_t seq;         /* 生产者分配的序号（单调唯一） */
    uint32_t   state;       /* stfs_slot_state_t */
    uint32_t   opcode;      /* stfs_opcode_t */
    uint32_t   payload_len; /* 上限 STFS_RING_PAYLOAD_MAX */
    uint32_t   crc32c;      /* 提交时必须置位，用于校验槽位完整性 */
    uint64_t   session_id;  /* 提交该批次的会话 ID */
    uint64_t   hit_mask;    /* 第 i 位表示条目 i 是否命中缓存 */
    /* 保留区：恰好填满 128 字节头部。新增字段只能从此处取用，
     * 以保证槽位总大小恒为 STFS_RING_SLOT_SIZE。 */
    uint64_t   reserved0;
    uint64_t   reserved1;
    uint64_t   reserved2;
    uint64_t   reserved3;
    uint64_t   reserved4;
    uint64_t   reserved5;
    uint64_t   reserved6;
    uint64_t   reserved7;
    uint64_t   reserved8;
    uint64_t   reserved9;
} STFS_ALIGN8 stfs_ring_slot_t;

STFS_STATIC_ASSERT(sizeof(stfs_ring_slot_t) == STFS_RING_SLOT_HEADER_SIZE,
                   "stfs_ring_slot_t 必须为 128 字节（槽位头部）");
STFS_STATIC_ASSERT(sizeof(stfs_ring_header_t) == 64,
                   "stfs_ring_header_t 必须为 64 字节（单缓存行）");

/* 结构体初始化宏：把 struct_size 填成"调用方编译时看到的大小"。
 * 实现在读取时若发现 struct_size 小于自身版本，只解释已知前缀字段。 */
#define STFS_SUBJECT_MAP_INIT \
    { (uint32_t)sizeof(stfs_subject_map_t), 0u, \
      { 0u, 0u, 0, 0, 0, 0 }, { 0u, 0u, 0, 0, 0, 0 }, 0u, 0u, 0 }

/* ==========================================================================
 * 8. 枚举：文件 / 目录 / 事务 / 快照 / 维护
 * ========================================================================== */

typedef enum stfs_boot_stage {
    STFS_BOOT_STAGE_FIRMWARE        = 0, /* 阶段一：UEFI 固件，EFI 驱动只读服务 */
    STFS_BOOT_STAGE_KERNEL_INIT     = 1, /* 阶段二：EFI 驱动保留为只读转发层 */
    STFS_BOOT_STAGE_ADVANCED_DRIVER = 2, /* 阶段三：用户态高级驱动为权威方 */
    STFS_BOOT_STAGE_NOT_BOOT_VOLUME = 255 /* 本卷不承担系统引导 */
} stfs_boot_stage_t;

typedef enum stfs_access {
    STFS_ACCESS_NONE       = 0,
    STFS_ACCESS_READ       = 1 << 0,
    STFS_ACCESS_WRITE      = 1 << 1,
    STFS_ACCESS_EXECUTE    = 1 << 2,
    STFS_ACCESS_DELETE     = 1 << 3,
    STFS_ACCESS_APPEND     = 1 << 4,
    STFS_ACCESS_READ_ATTR  = 1 << 5,
    STFS_ACCESS_WRITE_ATTR = 1 << 6
} stfs_access_t;

typedef enum stfs_share {
    STFS_SHARE_NONE   = 0,
    STFS_SHARE_READ   = 1 << 0,
    STFS_SHARE_WRITE  = 1 << 1,
    STFS_SHARE_DELETE = 1 << 2,
    /** 与全部现有及未来打开者共享。 */
    STFS_SHARE_ALL    = (1 << 0) | (1 << 1) | (1 << 2)
} stfs_share_t;

typedef enum stfs_file_flag {
    STFS_FILE_FLAG_NONE            = 0,
    STFS_FILE_FLAG_CREATE          = 1 << 0,
    /** 与 CREATE 同义（CreateDirectory）。 */
    STFS_FILE_FLAG_DIRECTORY       = 1 << 0,
    STFS_FILE_FLAG_EXCLUSIVE       = 1 << 1,
    STFS_FILE_FLAG_TRUNCATE        = 1 << 2,
    STFS_FILE_FLAG_NO_FOLLOW       = 1 << 3,
    STFS_FILE_FLAG_DELETE_ON_CLOSE = 1 << 4,
    STFS_FILE_FLAG_PROGRAM_FILE    = 1 << 5,
    STFS_FILE_FLAG_BYPASS_CACHE    = 1 << 6
} stfs_file_flag_t;

/** dir_create 的 program_folder_set 取值：未显式指定（忽略 program_folder，继承父级）。 */
#define STFS_PROGRAM_FOLDER_INHERIT  0u
/** dir_create 的 program_folder_set 取值：显式设置（值取 program_folder 参数，
 *  可为 0 = 显式声明"不是程序文件夹"，覆盖继承）。 */
#define STFS_PROGRAM_FOLDER_EXPLICIT 1u

/** 文件类型标记（由三层识别规则得出）。 */
typedef enum stfs_file_class {
    STFS_FILECLASS_UNKNOWN        = 0,
    STFS_FILECLASS_REGULAR        = 1, /* 第三层：无法识别 */
    STFS_FILECLASS_PROGRAM        = 2, /* 扩展名与文件头一致 */
    STFS_FILECLASS_HEADER_DECIDED = 3, /* 扩展名与文件头不一致，按文件头 */
    STFS_FILECLASS_USER_FORCED    = 4, /* 用户显式标记覆盖自动识别 */
    STFS_FILECLASS_DIRECTORY      = 5,
    STFS_FILECLASS_SYMLINK        = 6,
    STFS_FILECLASS_REPARSE_POINT  = 7
} stfs_file_class_t;

typedef enum stfs_compression {
    STFS_COMPRESSION_NONE    = 0,
    STFS_COMPRESSION_LZ4     = 1,
    STFS_COMPRESSION_ZSTD    = 2,
    STFS_COMPRESSION_DEFLATE = 3,
    STFS_COMPRESSION_VENDOR  = 255
} stfs_compression_t;

typedef enum stfs_encryption {
    STFS_ENCRYPTION_NONE    = 0,
    STFS_ENCRYPTION_AES_XTS = 1,
    STFS_ENCRYPTION_AES_GCM = 2,
    STFS_ENCRYPTION_VENDOR  = 255
} stfs_encryption_t;

typedef enum stfs_dedup_state {
    STFS_DEDUP_NOT_DEDUPED = 0,
    STFS_DEDUP_DEDUPED     = 1, /* 实际数据位于其他主体的 extent */
    STFS_DEDUP_IN_PROGRESS = 2  /* 尚未收敛，缓存需谨慎 */
} stfs_dedup_state_t;

typedef enum stfs_verify_mode {
    STFS_VERIFY_NONE              = 0, /* 仅当卷未启用完整性校验时允许 */
    STFS_VERIFY_CRC32C            = 1,
    /* 2 = **读侧可选升级**（不是默认）：读时若遇**设备读错误**（不是校验不符）且该簇**应有数据**，
     * 用一次整簇写触发固件重映射。三道边界（30 的实现，2026-11-13 收窄后）：
     *   ① 只对「设备读错误」生效 —— 簇头 CRC 不符**永不修**（直接 CORRUPT）；
     *   ② **未写簇不修**（该簇从未写过，"读错"不构成介质坏道证据；不写盘、不登记位图）；
     *   ③ 本层不查分配状态 ⇒ **调用方必须自己确认该簇应有数据**再传本模式；
     * 默认口径是「**写入**触发修复」（写失败 ⇒ 登记坏簇），与本模式是两件事，别混。
     * 普通读一律用 STFS_VERIFY_CRC32C：本模式会让「读」产生写，代价与风险由调用方承担。 */
    STFS_VERIFY_CRC32C_AND_REPAIR = 2
} stfs_verify_mode_t;

typedef enum stfs_write_mode {
    STFS_WRITE_DEFAULT         = 0, /* 按块内预留增长规则 */
    STFS_WRITE_IN_PLACE_ONLY   = 1, /* 不允许迁移；空间不足即失败 */
    STFS_WRITE_ALLOW_MIGRATION = 2, /* 允许占用间隔与块内迁移 */
    STFS_WRITE_ALLOW_SPLIT     = 3, /* 允许拆 extent */
    STFS_WRITE_APPEND          = 4
} stfs_write_mode_t;

typedef enum stfs_conflict_policy {
    STFS_CONFLICT_FAIL      = 0,
    STFS_CONFLICT_REPLACE   = 1,
    STFS_CONFLICT_KEEP_BOTH = 2,
    STFS_CONFLICT_MERGE     = 3
} stfs_conflict_policy_t;

typedef enum stfs_txn_scope {
    STFS_TXN_SCOPE_FILE       = 0,
    STFS_TXN_SCOPE_MULTI_FILE = 1, /* 可能进入跨文件区 */
    STFS_TXN_SCOPE_METADATA   = 2, /* 默认 */
    STFS_TXN_SCOPE_STRUCTURAL = 3
} stfs_txn_scope_t;

typedef enum stfs_checkpoint_scope {
    STFS_CHECKPOINT_TREE_TOP_DOWN  = 0, /* 默认：按树形层级自上而下 */
    STFS_CHECKPOINT_TOP_LAYER_ONLY = 1,
    STFS_CHECKPOINT_ALL            = 2
} stfs_checkpoint_scope_t;

typedef enum stfs_clone_mode {
    STFS_CLONE_FULL = 0, /* 全量拷贝（迁入时天然紧凑） */
    STFS_CLONE_COW  = 1  /* 共享 extent，写时复制 */
} stfs_clone_mode_t;

typedef enum stfs_check_level {
    STFS_CHECK_LEDGER   = 0,
    STFS_CHECK_METADATA = 1,
    STFS_CHECK_FULL     = 2
} stfs_check_level_t;

typedef enum stfs_repair_policy {
    STFS_REPAIR_REPORT = 0,
    STFS_REPAIR_SAFE   = 1,
    STFS_REPAIR_FORCE  = 2
} stfs_repair_policy_t;

typedef enum stfs_seek_whence {
    STFS_SEEK_SET          = 0,
    STFS_SEEK_CURRENT      = 1,
    STFS_SEEK_END          = 2,
    STFS_SEEK_DATA_CLUSTER = 3 /* 按簇号直接寻址，用于诊断与恢复工具 */
} stfs_seek_whence_t;

typedef enum stfs_bad_sector_action {
    STFS_BADSECTOR_MARK_ONLY       = 0, /* 仅登记位图，分配器将跳过 */
    STFS_BADSECTOR_WRITE_TO_REPAIR = 1, /* 触发固件重映射 */
    STFS_BADSECTOR_MIGRATE         = 2  /* 登记并触发数据迁移 */
} stfs_bad_sector_action_t;

/**
 * 延后完成事件类型。约定：**低位为 1 者为高优先**。
 *
 * 由安全路径登记（唯一偏离"每次调用独立"的操作，显式列出）。
 * 必须跨崩溃存续、必须优先排空、必须可观察积压量。
 */
typedef enum stfs_event_kind {
    STFS_EVENT_NONE                           = 0,
    /** 安全路径快速重试成功，但补充工作未做。**高优先**。 */
    STFS_EVENT_QUICK_RETRY_SUPPLEMENT_PENDING = 1,
    /** 追加失败：数据已写入但完整性不确定。**高优先**。 */
    STFS_EVENT_APPEND_UNCERTAIN_PENDING       = 3,
    STFS_EVENT_CROSSFILE_DISTRIBUTION_PENDING = 4,
    STFS_EVENT_RESERVE_RECLAIM_PENDING        = 6,
    STFS_EVENT_DEFRAG_PENDING                 = 8,
    STFS_EVENT_BAD_SECTOR_MIGRATION_PENDING   = 10
} stfs_event_kind_t;

#define STFS_EVENT_IS_HIGH_PRIORITY(k) ((((uint32_t)(k)) & 1u) != 0u)

typedef enum stfs_authority {
    STFS_AUTHORITY_LOCAL             = 0, /* 无分发行为，主体自身即权威 */
    STFS_AUTHORITY_CROSSFILE_REGION  = 1,
    STFS_AUTHORITY_TARGET_FOLDER_LOG = 2,
    STFS_AUTHORITY_HANDOVER_PENDING  = 3  /* 移交进行中（窗口内），**仍为源侧** */
} stfs_authority_t;

/* ==========================================================================
 * 9. 控制面结构体
 * ========================================================================== */

/* v1.6.0 tail-append (MINOR): 写路径宿主分配回调通道；NULL => 只读挂载（如实 NOT_SUPPORTED，不自建分配器）。 */
typedef struct stfs_host_alloc_fns {
    uint32_t      struct_size;
    uint32_t      reserved0;
    void         *cookie;
    stfs_status_t (*alloc_clusters)(void *cookie, uint32_t count, uint32_t purpose, stfs_cluster_t *out_cluster);
    stfs_status_t (*free_clusters)(void *cookie, stfs_cluster_t cluster, uint32_t count);
    int64_t       (*now_ns)(void *cookie);

    /* --- v1.23.0 尾部追加（MINOR）：**可选**回报面 ----------------------------
     * 两个都是"有就问、没有就如实说不知道"的回调：
     *   NULL ⇒ 实现侧不问（40 的 `space_reported = 0` / 簇状态查询返 `NOT_SUPPORTED`），
     *   **不猜**成"零已用"或"全空闲" —— "不知道"与"零"必须可区分。
     *
     * 为什么必须进公开面：这两个事实（已用字节 / 每簇状态）**只有分配器自己知道**，
     * 而集成层正是持有分配器的那一层。此前它们只能经 40 的 `stfs_meta_host_fns_t`
     * 传进去 —— 那要求集成层 `#include "meta.h"`，正是"驱动零包内头"要消灭的最后一笔。
     *
     * 兼容口径（**加性**）：旧调用方按旧 `struct_size` 自述 ⇒ 实现侧只要求
     * `struct_size >= STFS_HOST_ALLOC_FNS_MIN_BYTES`（= `offsetof(space_used)`），
     * 尾部两字段**不读**（等同 NULL）。**不许**要求调用方必须给到最新尺寸 ——
     * 那是把"加字段"变成"破坏性变更"。 */
    stfs_status_t (*space_used)(void *cookie, uint64_t *out_used_bytes,
                                uint64_t *out_emergency_used_bytes);
    /** 逐簇占用状态：`0 = FREE / 1 = DELAYED / 2 = USED`（与 70 的 `stfs_cluster_state_t` 同值）。 */
    stfs_status_t (*query_states)(void *cookie, uint64_t first_cluster, uint32_t count,
                                  uint8_t *out_states);
} STFS_ALIGN8 stfs_host_alloc_fns_t;

/** 旧调用方（只填 alloc/free/now_ns 三个回调）的 `struct_size` 下限。 */
#define STFS_HOST_ALLOC_FNS_MIN_BYTES ((uint32_t)offsetof(stfs_host_alloc_fns_t, space_used))

/* --- v1.23.0 尾部追加（MINOR）：40 的 per-volume 缓冲（**一个指针，不是 7 个字段**）----
 *
 * 为什么需要：40 的挂载上下文要三块由**调用方**提供的内存（元数据暂存区 / 对象读缓冲 /
 * 批写 staging），此前集成层只能自己 `#include "meta.h"` 后逐字段写 `mctx.stage_memory = …`
 * —— 那是把 40 的内部布局变成集成层的编译期依赖（`12-驱动字段读清单` §8.4 的 9 处写）。
 * 本字段把这组缓冲也**交还给调用方**，与 `ctx_storage` / `aux_ctx_storage` 同一风格。
 *
 * 纪律：
 *   · **调用方给内存、实现不得自行分配**；某一块给 NULL 且字节数非 0 ⇒ 实现侧如实拒绝；
 *   · 某一块给 NULL 且字节数为 0 ⇒ 该缓冲不启用（**如实降级**，例如不给 io staging
 *     就退回逐簇写 —— 慢，但不错）；
 *   · 字节数由实现侧的公式给出（`stfs_kernel_v1_t::meta_mem_plan` 或各包宏），
 *     **本层不写死任何数字**。
 * 加性：追加在尾部 ⇒ 旧调用方按旧 `struct_size` 自述，实现侧不读本字段（零行为变化）。 */
typedef struct stfs_volume_meta_mem {
    uint32_t       struct_size;        /* = sizeof(stfs_volume_meta_mem_t) */
    uint32_t       reserved0;
    uint8_t       *stage;              /* 元数据暂存区；NULL = 不启用 */
    uint32_t       stage_bytes;        /* 0 = 不启用（与 stage 必须同进同退） */
    uint32_t       reserved1;
    uint8_t       *obj_scratch;        /* 对象读缓冲；NULL = 不启用 */
    uint32_t       obj_scratch_bytes;  /* 0 = 不启用 */
    uint32_t       reserved2;
    uint8_t       *io_scratch;         /* 批写 staging；NULL = 退回逐簇写 */
    uint32_t       io_scratch_bytes;   /* 0 = 不启用 */
    uint32_t       io_batch_bytes;     /* 单次批写上限（字节）；0 = 由实现侧决定 */
} STFS_ALIGN8 stfs_volume_meta_mem_t;

typedef struct stfs_volume_open_options {
    uint32_t           struct_size;
    uint32_t           reserved0;
    const char        *device;        /* UTF-8，NUL 终止（设备路径，非卷内路径） */
    uint64_t           flags;         /* STFS_MOUNT_* */
    uint64_t           features;      /* STFS_FEATURE_*；不支持的位被忽略 */
    uint32_t           cluster_size;  /* 4096/16384/65536；0 = 按总账记载 */
    uint32_t           reserved1;
    stfs_snapshot_id_t snapshot;      /* 0 = 当前活动层 */
    stfs_subvol_id_t   subvol;        /* 0 = 默认子卷 */
    uint32_t           ring_capacity; /* 0 = 不启用数据面 */
    uint32_t           reserved2;
    /* --- v1.3.0 尾部追加（MINOR）：调用方提供的 per-volume 上下文存储 -------------
     * 为什么需要它：实现侧的挂载上下文是**调用方提供内存**的（零动态分配纪律），而本结构
     * 原本没有任何位置接收它 ⇒ 集成层只能自持全局（违反"零可变对象"）或 malloc
     * （违反"无动态分配"）。本字段把存储**交还给调用方**，与 `stfs.h` 自身的
     * "上下文/游标由调用方给"风格一致。
     * `ctx_size` 必须 >= 实现侧的上下文尺寸（不足时实现侧返回 `STFS_ERR_INVALID_ARG`）。 */
    void              *ctx_storage;
    uint32_t           ctx_size;
    uint32_t           reserved3;
  const stfs_host_alloc_fns_t *host_alloc;   /* NULL => 只读挂载 */

    /* --- v1.10.0 尾部追加（MINOR）：**每卷上下文第二通道** ---------------------
     * 为什么需要：`ctx_storage` 已被 40 的卷上下文占用，而 80 的卷级实例（缓存 / 世代映射 /
     * ring 视图）**也必须每卷一份**，且 05 的纪律是「零可变全局状态」⇒ 它没有地方放。
     * 语义与 `ctx_storage` 同构：**调用方提供内存、实现不得自行分配**；
     * 尺寸由 `library_info.aux_ctx_bytes` 给出（下限）。NULL/0 = 该层不启用（如实降级）。 */
    void              *aux_ctx_storage;
    uint32_t           aux_ctx_size;
    uint32_t           reserved4;

    /* --- v1.23.0 尾部追加（MINOR）：40 的 per-volume 缓冲（见上 `stfs_volume_meta_mem_t`）----
     * NULL = 三块缓冲全不启用（旧调用方行为逐字不变）。 */
    const stfs_volume_meta_mem_t *meta_mem;
} STFS_ALIGN8 stfs_volume_open_options_t;

typedef struct stfs_volume_info {
    uint32_t      struct_size;
    uint16_t      abi_major;
    uint16_t      abi_minor;
    uint64_t      impl_caps;        /* STFS_CAP_* */
    uint64_t      vol_attrs;        /* STFS_VOLATTR_*（探测得出） */
    uint64_t      features;         /* 当前生效的 STFS_FEATURE_* */
    uint64_t      features_ignored; /* 请求但被忽略的位，供调用方感知降级 */
    uint32_t      cluster_size;
    uint32_t      boot_stage;       /* stfs_boot_stage_t */
    /** 卷**可用数据区**总字节数（v1.8.0 明确口径：= total_clusters × cluster_size，
     *  **不含**紧急保留与元数据/日志区；statfs 的 f_blocks × f_bsize 直接用它）。 */
    uint64_t      total_bytes;
    /** 卷**当前可分配**字节数（= 空闲簇 × cluster_size，**不含**延迟释放中未冷透的簇）。
     *  口径错一倍就是用户可见的错（df 与写失败会对不上），故在此写死。 */
    uint64_t      free_bytes;
    uint64_t      emergency_reserve_bytes;
    uint32_t      snapshot_count;
    uint32_t      subvol_count;
    stfs_seq_t    mounted_at_seq;   /* 缓存基准点 */
    uint8_t       uuid[16];
    char          label[64];        /* UTF-8，NUL 终止 */

    /* ── v1.2.0 尾部追加（MINOR；`struct_size` 保护旧调用方）────────────
     * 磁盘格式版本族：外部消费者靠它判"这卷我认不认得"，**不要把 0 当默认**。
     * 0 = 该层头部缺失/未格式化（与"版本 1"必须可区分）。四者各自独立演进，
     * 消费者应只接受自己认识的那一组取值。见 `STFS_FORMAT_VERSION_*`。 */
    uint32_t      format_version_disk;
    uint32_t      format_version_storage;
    uint32_t      format_version_meta;
    uint32_t      format_version_journal;
} STFS_ALIGN8 stfs_volume_info_t;

/* ── 卷格式化（v1.2.0 新增；`STFS_OP_VOLUME_FORMAT`）────────────────────
 * **不属 L4 安全路径**：需要分配与策略，与快照 / 去重 / 压缩 / RAID /
 * 跨文件区分发 / 块级整理同类 ⇒ 在 L4 入口上返回 `STFS_ERR_SAFEPATH_FORBIDDEN`。
 *
 * 为什么它必须在 API 里（而不是只由本仓工具自己调内部函数）：`AC-A0.8` 要求
 * "系统能经**驱动的分区管理模块**做原生管理（创建 / 移除 / 调整 / **格式化**）"
 * ⇒ 存在**核心之外**的真实消费者（Windows 驱动 / 卷管理工具）。
 * 分区表项本身不属 FS 契约（那是存储栈与工具的事），故本 API 只提供**格式化**，
 * 分区标识仍只用 `STFS_MBR_TYPE_BYTE` / `STFS_GPT_TYPE_GUID`。 */

/** 格式化选项标志位。与既有位族同一纪律：**最高位 ≤ 31**（绑定层 JS 位运算 32 位）。 */
#define STFS_FORMAT_ZERO_METADATA   (UINT64_C(1) << 0)  /* 显式要求清零元数据区 */
#define STFS_FORMAT_VERIFY          (UINT64_C(1) << 1)  /* 格式化后回读校验；失败即报错 */
STFS_STATIC_ASSERT(STFS_FORMAT_ZERO_METADATA <= (UINT64_C(1) << 31) &&
                   STFS_FORMAT_VERIFY <= (UINT64_C(1) << 31),
                   "STFS_FORMAT_* 是位族，最高位不得超过 31");

typedef struct stfs_volume_format_options {
    uint32_t         struct_size;
    uint32_t         reserved0;
    const char      *device;         /* UTF-8，NUL 终止（设备路径，非卷内路径） */
    uint64_t         volume_sectors; /* 卷区总扇区数（FS 扇区单位，见 STFS_ST_SECTOR_BYTES=512） */
    uint32_t         cluster_size;   /* 4096/16384/65536；0 = 实现缺省 */
    uint32_t         label_len;      /* label 的字节数（**不要求** NUL 终止） */
    const char      *label;          /* UTF-8 卷标；可为 NULL（label_len 必须为 0） */
    uint64_t         features;       /* STFS_FEATURE_*；不支持的位被忽略并如实回填 */
    uint64_t         flags;          /* STFS_FORMAT_* */

    /* --- v1.4.0 尾部追加（MINOR）：**卷格式化的设备与上下文通道** ---------------------
     * 为什么需要（2026-09-28 实测）：`device` 只是**路径**，而实现侧（`D0`/`05`，freestanding 纪律）
     * **不做设备发现**——设备描述符（`20/safepath.h` 的 `stfs_sp_device_t`：read/write/capacity）
     * 只能由**调用方**构造；且 `d0_format_volume()` 需要一个**已绑定设备、且带 scratch** 的 40 上下文
     * （scratch 按簇大小可达数十 KB ⇒ 不能放栈上）。
     * 这与 v1.3.0 为 `volume_open` 追加 `ctx_storage`/`ctx_size` **同一手法**：把存储交还给调用方。
     * 两者都可为 NULL/0：实现侧必须**如实报** `NOT_SUPPORTED`（不猜、不自行打开设备）。
     */
    void            *device_desc;       /* stfs_sp_device_t *（调用方构造；NULL = 未提供） */
    uint32_t         device_desc_size;  /* = sizeof(stfs_sp_device_t)；0 = 未提供 */
    void            *ctx_storage;       /* 40 上下文 + scratch 的整块内存（调用方提供） */
    uint32_t         ctx_size;          /* ctx_storage 的字节数；0 = 未提供 */

    /* --- v1.8.0 尾部追加（MINOR）：**卷 UUID 的调用方通道** ----------------------
     * 为什么需要（2026-11-11 实测缺陷）：实现侧没有随机源，把 UUID 由 (label, 容量)
     * **确定性派生**并**伪装成 v4**（`D0` 的 `d0_vf_uuid`）⇒ 两台不同设备同 label
     * 同容量格式化后 UUID **必然相同**，卷身份失去唯一性（挂载点/去重/快照都靠它）。
     * 契约：① 提供了 uuid16 ⇒ 实现**必须**用它（并按 RFC 4122 校验版本/变体位）；
     *       ② 未提供 ⇒ 实现可以用设备身份派生，但**不得伪装成随机 v4**；
     *          无从获得身份时**如实报** STFS_ERR_NOT_SUPPORTED，不得编造。
     */
    const uint8_t   *uuid16;            /* 16 字节 UUID；NULL = 由实现派生 */
    uint32_t         uuid_flags;        /* 保留，必须传 0 */
    uint32_t         reserved3;
} STFS_ALIGN8 stfs_volume_format_options_t;

typedef struct stfs_volume_format_result {
    uint32_t         struct_size;
    uint32_t         cluster_size;   /* 实际采用的簇大小（0 取缺省时也回填真值） */
    uint64_t         total_bytes;
    uint64_t         ledger_lba;     /* 主总账起始 LBA（自描述值，供调用方核对） */
    uint64_t         secondary_lba;  /* 副总账起始 LBA（0 = 无立足区，分区过小） */
    uint64_t         features;       /* 实际生效的 STFS_FEATURE_* */
    uint64_t         features_ignored; /* 请求但被忽略的位，供调用方感知降级 */
    uint8_t          uuid[16];
} STFS_ALIGN8 stfs_volume_format_result_t;

/** 分散/聚集缓冲描述。使用**偏移**而非指针：支持跨进程共享内存与
 *  安全路径的零分配约束。基址由对应 API 的 base 参数给出。 */
typedef struct stfs_buffer_segment {
    uint64_t offset;
    uint64_t length;
} STFS_ALIGN8 stfs_buffer_segment_t;

/** 增量续作令牌：用于遍历与长操作，**避免在实现内部保存游标**。 */
typedef struct stfs_cursor {
    uint8_t  token[32];  /* 实现私有；全 0 表示从头开始 */
    uint64_t progress;
    uint32_t more;
    uint32_t reserved0;
} STFS_ALIGN8 stfs_cursor_t;

typedef struct stfs_file_open_options {
    uint32_t       struct_size;
    uint32_t       reserved0;
    const char    *path;      /* 规范化 UTF-8 路径；与 dir+component 二选一 */
    stfs_handle_t  dir;       /* 已知父目录句柄（配合 component 避免重复解析） */
    const char    *component; /* 单个路径分量 */
    stfs_file_id_t file_id;   /* 已知文件 ID；优先于路径解析 */
    uint64_t       access;    /* STFS_ACCESS_* */
    uint64_t       share;     /* STFS_SHARE_* */
    uint64_t       flags;     /* STFS_FILE_FLAG_* */

    /* --- v1.9.0 尾部追加（MINOR）：**打开指定数据流（ADS）** ----------------------
     * 语义照 NTFS：`file:stream` 的 stream 部分。NULL/0 = 默认数据流（无名流）。
     * 未提供而实现不支持 ADS ⇒ 打开默认流照常成功（**不得**因为不认识这个通道就失败）。
     */
    const char    *stream_name;       /* UTF-8，非 NUL 终止；NULL = 默认流 */
    uint32_t       stream_name_bytes; /* 0 = 默认流 */
    uint32_t       reserved_stream;
} STFS_ALIGN8 stfs_file_open_options_t;

typedef struct stfs_file_attrs {
    uint32_t         struct_size;
    uint32_t         class_;   /* stfs_file_class_t（class 是 C++ 关键字） */
    stfs_file_id_t   file_id;
    stfs_folder_id_t folder_id;
    stfs_subject_t   subject;
    uint32_t         in_program_folder;
    uint32_t         program_file;
    uint64_t         size_bytes;
    uint64_t         alloc_bytes;
    uint64_t         reserved_bytes; /* 块内预留量 */
    uint32_t         compression;    /* stfs_compression_t */
    uint32_t         encryption;     /* stfs_encryption_t */
    uint32_t         dedup;          /* stfs_dedup_state_t */
    uint32_t         reserved1;
    int64_t          created_ns;
    int64_t          modified_ns;
    int64_t          accessed_ns;
    uint32_t         ntfs_attrs;     /* 供 OS 集成层直接透传 */
    uint32_t         crc32c;         /* 0 = 未启用 */
    uint32_t         extent_count;
    uint32_t         link_count;
} STFS_ALIGN8 stfs_file_attrs_t;

/** file_set_attr 的增量补丁：仅 mask 中置位的字段被修改。 */
#define STFS_ATTR_PATCH_SIZE_BYTES  (UINT64_C(1) << 0)
#define STFS_ATTR_PATCH_COMPRESSION (UINT64_C(1) << 1)
#define STFS_ATTR_PATCH_ENCRYPTION  (UINT64_C(1) << 2)
#define STFS_ATTR_PATCH_CREATED_NS  (UINT64_C(1) << 3)
#define STFS_ATTR_PATCH_MODIFIED_NS (UINT64_C(1) << 4)
#define STFS_ATTR_PATCH_ACCESSED_NS (UINT64_C(1) << 5)
#define STFS_ATTR_PATCH_NTFS_ATTRS  (UINT64_C(1) << 6)
/** 显式覆盖自动类型识别。 */
#define STFS_ATTR_PATCH_CLASS       (UINT64_C(1) << 7)

typedef struct stfs_file_attrs_patch {
    uint32_t   struct_size;
    uint32_t   reserved0;
    uint64_t   mask;        /* STFS_ATTR_PATCH_* */
    uint64_t   size_bytes;
    uint32_t   compression;
    uint32_t   encryption;
    int64_t    created_ns;
    int64_t    modified_ns;
    int64_t    accessed_ns;
    uint32_t   ntfs_attrs;
    uint32_t   class_;
} STFS_ALIGN8 stfs_file_attrs_patch_t;

typedef struct stfs_read_options {
    uint32_t       struct_size;
    uint32_t       reserved0;
    stfs_handle_t  handle;
    uint64_t       offset;
    uint8_t       *base;         /* 段的基址（本进程可写缓冲区起点） */
    uint32_t       segment_count;
    uint32_t       verify;       /* stfs_verify_mode_t */
    uint32_t       allow_partial;
    uint32_t       bypass_cache;
    const stfs_buffer_segment_t *segments;
} STFS_ALIGN8 stfs_read_options_t;

typedef struct stfs_read_result {
    uint32_t              struct_size;
    uint32_t              repaired;
    uint64_t              bytes_read;
    uint32_t              bad_clusters;
    uint32_t              affected_count;
    const stfs_subject_t *affected; /* 本次读取触及的主体，用于缓存填充。
                                     * **借用**实现内部存储：下次同卷调用前有效，需持有请复制 */
} STFS_ALIGN8 stfs_read_result_t;

typedef struct stfs_write_options {
    uint32_t       struct_size;
    uint32_t       reserved0;
    stfs_handle_t  handle;
    uint64_t       offset;
    const uint8_t *base;
    uint32_t       segment_count;
    uint32_t       mode;         /* stfs_write_mode_t */
    uint64_t       preallocate_bytes;
    const stfs_buffer_segment_t *segments;

    /* --- v1.9.0 尾部追加（MINOR）：**稀疏写** ----------------------------------
     * 1 = 全零区段按**空洞**记账（不分配簇）；0 = 照常分配（默认）。
     * 实现不支持稀疏 ⇒ 仍写零、如实回填（**不得**静默丢数据）。
     */
    uint32_t       sparse;
    uint32_t       reserved_sparse;
} STFS_ALIGN8 stfs_write_options_t;

typedef struct stfs_write_result {
    uint32_t              struct_size;
    uint32_t              migrated;
    uint64_t              bytes_written;
    uint64_t              deferred_pending;
    stfs_subject_t        new_subject;
    uint32_t              affected_count;
    uint32_t              reserved0;
    const stfs_subject_t *affected; /* **借用**实现内部存储：下次同卷调用前有效，需持有请复制 */
} STFS_ALIGN8 stfs_write_result_t;

/** @brief 目录枚举条目。
 *
 *  subject 是**精确缓存键**：调用方据此按最小责任主体填充/失效缓存。 */
typedef struct stfs_dir_entry {
    uint32_t         struct_size;
    uint32_t         class_;
    /** UTF-8，**非 NUL 终止**；长度见 `name_len`。
     *  **借用语义（v1.8.0 明确）**：该指针由**实现**持有，只在**本次调用返回后、下一次
     *  对该句柄/该枚举上下文调用之前**有效。调用方若要跨调用保留名字，**必须自行拷贝**。
     *  这条必须写死在契约里：驱动/VFS 的 `readdir` 会在回调期间读名字，若实现复用同一块
     *  缓冲而契约没说清，表现就是"目录项名字偶尔串"。 */
    const char      *name;
    uint32_t         name_len;
    uint32_t         program_folder;
    stfs_file_id_t   file_id;
    stfs_folder_id_t folder_id;
    uint64_t         size_bytes;
    int64_t          modified_ns;
    uint32_t         ntfs_attrs;
    uint32_t         reserved0;
    stfs_subject_t   subject;
} STFS_ALIGN8 stfs_dir_entry_t;

typedef struct stfs_dir_enum_options {
    uint32_t             struct_size;
    uint32_t             reserved0;
    stfs_handle_t        handle;
    uint64_t             filter;
    uint32_t             max_entries;    /* 必须 > 0 */
    uint32_t             want_subjects;
    const stfs_cursor_t *cursor;         /* NULL = 从头开始 */
} STFS_ALIGN8 stfs_dir_enum_options_t;

typedef struct stfs_dir_enum_result {
    uint32_t          struct_size;
    uint32_t          entry_count;
    uint32_t          affected_count;
    uint32_t          reserved0;
    stfs_dir_entry_t *entries;          /* 调用方提供的数组 */
    stfs_cursor_t     cursor;
    stfs_subject_t   *affected;
} STFS_ALIGN8 stfs_dir_enum_result_t;

typedef struct stfs_rename_options {
    uint32_t       struct_size;
    uint32_t       reserved0;
    stfs_handle_t  src_parent;
    const char    *src_name;
    stfs_handle_t  dst_parent;
    const char    *dst_name;
    uint32_t       on_conflict;        /* stfs_conflict_policy_t */
    uint32_t       allow_cross_subvol;
} STFS_ALIGN8 stfs_rename_options_t;

typedef struct stfs_checkpoint_options {
    uint32_t struct_size;
    uint32_t scope;  /* stfs_checkpoint_scope_t */
    uint32_t force;
    uint32_t wait;
} STFS_ALIGN8 stfs_checkpoint_options_t;

typedef struct stfs_progress {
    uint32_t struct_size;
    uint32_t opcode;
    uint32_t basis_points; /* 0..10000，万分比（basis point），避免浮点。v1.0.0 误名 permille */
    uint32_t cancellable;
    uint32_t cancelled;
    uint32_t reserved0;
    uint64_t done_items;
    uint64_t total_items;
    int64_t  eta_ns;
} STFS_ALIGN8 stfs_progress_t;

typedef struct stfs_fscheck_options {
    uint32_t struct_size;
    uint32_t level;   /* stfs_check_level_t */
    uint32_t policy;  /* stfs_repair_policy_t */
    uint32_t reserved0;
} STFS_ALIGN8 stfs_fscheck_options_t;

typedef struct stfs_reclaim_options {
    uint32_t struct_size;
    uint32_t waste_threshold;     /* 万分比，默认 3000 = 30% */
    uint32_t stale_days;          /* 默认 180 */
    uint32_t stale_use_threshold; /* 万分比，默认 2000 = 20% */
    uint32_t wait;
    uint32_t reserved0;
} STFS_ALIGN8 stfs_reclaim_options_t;

typedef struct stfs_defrag_options {
    uint32_t struct_size;
    uint32_t fragment_threshold;   /* 万分比 */
    uint32_t allow_large_file_move;
    /**
     * 允许迁移"内核文件"。
     * **可引导卷上此值被强制为 0**（卷级不变量）：否则冷启动阶段一按
     * 总账 LBA 直读会读到已蒸发或复用的块。
     */
    uint32_t allow_kernel_file_move;
    uint32_t wait;
    uint32_t reserved0;
} STFS_ALIGN8 stfs_defrag_options_t;

/* ── v1.8.0 尾部新增（MINOR）：**TRIM/discard 与空闲空间枚举** ----------------
 *
 * 为什么必须进 API（两条实测缺口，不是发明）：
 *   ① 30 的四个 discard 引擎入口（`stfs_st_discard_*` 一族）**跨包调用者 = 0**，
 *      驱动侧 `caps` 不含 discard 位、`discard_sectors` 回调为 NULL ⇒ 运行期 TRIM 不存在；
 *      （v1.9.2：此处原写行号，**行号会漂**——同一类过期台账已复发三次，一律改引符号名。）
 *      结构性成因是**契约里没有挂点**：库做了也没处挂。
 *   ② 40 的 alloc 枚举面（stfs_meta_alloc_walk_used）是「分配器是空闲空间唯一权威」的
 *      唯一对外证明，却不在契约里 ⇒ 只经 API 的宿主（Linux 薄层 / B0）无法做 alloc-truth 核对。
 * 两者都属「API 指空实现」的反面：**实现有、契约没有**，必须补上。
 */

/** 一段待丢弃的扇区范围（512 B 扇区单位，与 safepath 的 LBA 口径一致）。 */
typedef struct stfs_discard_range {
    uint64_t start_lba;
    uint64_t sector_count;
} STFS_ALIGN8 stfs_discard_range_t;

/** `STFS_OP_DISCARD` 的入参。 */
typedef struct stfs_discard_options {
    uint32_t                  struct_size;
    uint32_t                  range_count;
    const stfs_discard_range_t *ranges;
    /** bit0 = 同步等待设备完成；0 = 提交后即可返回（实现必须如实回填 unsupported）。 */
    uint32_t                  flags;
    uint32_t                  reserved0;
} STFS_ALIGN8 stfs_discard_options_t;

/** `STFS_OP_DISCARD` 的出参。 */
typedef struct stfs_discard_result {
    uint32_t struct_size;
    uint32_t ranges_done;
    uint64_t sectors_discarded;
    /** 设备不支持 / 超出卷范围而未丢弃的扇区数（**不静默成功**）。 */
    uint64_t sectors_skipped;
    /** 1 = 底层设备不支持 discard。此时返回 STFS_OK 但本字段为 1 —— 调用方必须能区分。 */
    uint32_t unsupported;
    uint32_t reserved0;
} STFS_ALIGN8 stfs_discard_result_t;

/** 空闲空间枚举条目的类别（与 70 的分配器码表同值域，装配层有编译期对拍）。 */
#define STFS_ALLOC_KIND_FREE     0u
#define STFS_ALLOC_KIND_USED     1u
#define STFS_ALLOC_KIND_RESERVED 2u
#define STFS_ALLOC_KIND_DELAYED  3u  /* 已释放但未冷透：**不可**被分配器发出 */
#define STFS_ALLOC_KIND_HELD     4u
#define STFS_ALLOC_KIND_BAD      5u  /* 坏道位图标记的簇 */

/** 条目的可搬性 / 闸门位（每条都对应实现侧一个已存在的闸门；缺一条执行侧就得自己猜）。 */
#define STFS_ALLOC_FLAG_KERNEL_FILE      (1u << 0) /* 内核文件：可引导卷上绝不迁移 */
#define STFS_ALLOC_FLAG_BOOTABLE_OBJECT  (1u << 1) /* 属于可引导卷的关键对象 */
#define STFS_ALLOC_FLAG_PACK_SHARED      (1u << 2) /* pack 共享簇（B2 小文件合并）：回收必须走 B10 */
#define STFS_ALLOC_FLAG_NOT_MOVABLE      (1u << 3) /* 本次不可搬（快照根/子卷根/表根等） */
#define STFS_ALLOC_FLAG_BITMAP_UNTRUSTED (1u << 4) /* 坏道位图尚未完成一轮扫描（见 STFS_VOLATTR_HAS_BAD_SECTOR_BITMAP）：
                                                    * 此时 BAD 类条目**不可信**，调用方不得据此丢弃/复用簇 */

/** `STFS_OP_ALLOC_WALK` 的单条结果（v1.8.0 定稿 **64 字节**）。
 *
 *  `owner_*` 四字段是 defrag/compact **执行侧**的前提（没有它们只能越权复刻 40 的解释权）：
 *    · `owner_file`/`owner_folder`：搬动的入参要求 file_id；目录/快照/子卷根没有 file_id，
 *      故 `owner_file == 0` 时由 `owner_folder` 或 `kind` 表达身份；
 *    · `owner_generation`：搬动要「先改父日志偏移」，改之前必须能判「我看到的还是不是那一版」，
 *      没有世代号就只能读改写、无法 fail-closed；
 *    · `owner_log_cluster`：70 的整理硬顺序是 OFFSET_UPDATE(1) < FOOTPRINT(2) < FREE_OLD(3)，
 *      偏移写进哪个日志区只有 40 知道；不给这个字段，上层就得自己走一遍树 —— 那是复刻。
 */
typedef struct stfs_alloc_entry {
    uint32_t         struct_size;   /* 调用方填成自己编译时看到的大小 */
    uint32_t         kind;          /* STFS_ALLOC_KIND_* */
    stfs_cluster_t   first_cluster;
    uint64_t         cluster_count;
    stfs_file_id_t   owner_file;      /* 0 = 不属于任何文件 */
    stfs_folder_id_t owner_folder;    /* 0 = 不属于任何目录 */
    stfs_gen_t       owner_generation;/* 0 = 无世代（空闲/坏道） */
    stfs_cluster_t   owner_log_cluster;/* 0 = 无父日志区 */
    uint32_t         flags;           /* STFS_ALLOC_FLAG_* */
    uint32_t         reserved0;
} STFS_ALIGN8 stfs_alloc_entry_t;

/** `STFS_OP_ALLOC_WALK` 的入参（游标式分页，零动态分配）。 */
typedef struct stfs_alloc_walk_options {
    uint32_t       struct_size;
    uint32_t       entry_size;     /* = sizeof(stfs_alloc_entry_t)；便于将来扩展 */
    /** **不透明续扫令牌**（0 = 从头）。**不是簇号**：实现的枚举顺序是「对象图顺序」
     *  （保留区 → 表根 → 主体表分片 → 快照递归 → 子卷递归 → 主体行），簇号**不单调**，
     *  按簇号过滤会永久漏报（CoW 会把老对象搬到高簇，行序与簇序不同调）。
     *  实现把「段号 × 段内序号」编码进本字段；调用方只负责原样回传 out->next_cursor。 */
    uint64_t       cursor;
    uint32_t       max_entries;
    uint32_t       flags;          /* bit0 = 只返回非空闲条目 */
    void          *entries;        /* 调用方数组，容量 = max_entries * entry_size */
} STFS_ALIGN8 stfs_alloc_walk_options_t;

/** `STFS_OP_ALLOC_WALK` 的出参。 */
typedef struct stfs_alloc_walk_result {
    uint32_t       struct_size;
    uint32_t       entry_count;
    uint64_t       next_cursor;    /* 0 = 已走完；否则原样回传给 opts->cursor */
    uint64_t       total_clusters;
    uint64_t       free_clusters;
    uint64_t       used_clusters;
    uint64_t       delayed_clusters;
    /** 1 = 本次枚举**不完整**（冻结视图/快照表有损坏，实现按设计少报）。
     *  ⚠️ 消费侧纪律：`incomplete != 0` ⇒ **不得**据此 seal / defrag / 回收，
     *  否则会把"少报的簇"当空闲发出去。只读用途不受影响。 */
    uint32_t       incomplete;
    /** 被跳过的分片/行数（不完整时的量化，供诊断与门禁判断）。 */
    uint32_t       skipped_ranges;
    /** 哪些**聚合计数**有效（v1.10.0）：bit0 total/used、bit1 free、bit2 delayed。
     *  实现填不出的位**必须**置 0 **且**把对应计数置 0 —— 消费侧见位为 0 时
     *  **不得**把该计数当真实值（40 只持枚举、free/delayed 是 70 的状态）。 */
    uint32_t       aggregates_valid;
    uint32_t       reserved0;
} STFS_ALIGN8 stfs_alloc_walk_result_t;

STFS_STATIC_ASSERT(sizeof(stfs_discard_range_t) == 16, "stfs_discard_range_t 必须为 16 字节");
STFS_STATIC_ASSERT(sizeof(stfs_discard_options_t) == 24, "stfs_discard_options_t 必须为 24 字节");
STFS_STATIC_ASSERT(sizeof(stfs_discard_result_t) == 32, "stfs_discard_result_t 必须为 32 字节");
STFS_STATIC_ASSERT(sizeof(stfs_alloc_entry_t) == 64, "stfs_alloc_entry_t 必须为 64 字节");
STFS_STATIC_ASSERT(sizeof(stfs_alloc_walk_options_t) == 32, "stfs_alloc_walk_options_t 必须为 32 字节");
STFS_STATIC_ASSERT(sizeof(stfs_alloc_walk_result_t) == 64, "stfs_alloc_walk_result_t 必须为 64 字节（v1.10.0 追加 aggregates_valid）");

/* ── v1.9.0 新增（MINOR）：**把"能力位已预留、API 未定义"的六族补全** -----------
 *
 * 设计裁定（2026-11-11）：全量整库，不做延后/排除；唯一例外 = SSD 混合加速（NAND/SLC 缓存）。
 * 因此原先"能力位预留 + API 未定义"的六族必须给出**完整契约**。它们的语义**全部照平台惯例**
 * （"大家都放哪咱就放哪，不发明新轮子"），不新造概念：
 *   ADS     ← NTFS 备用数据流（file:stream:$DATA）
 *   稀疏    ← POSIX 空洞语义 + 可观察的 extent 分布
 *   配额    ← 按责任主体计量的用量/上限（本 FS 的天然粒度是 subject，不是 uid）
 *   send/recv ← btrfs send/receive 的流式复制
 *   锁      ← SMB/CIFS 与 POSIX fcntl 的字节范围锁
 *   SSD 放置 ← ZNS/FDP 的"数据热度/顺序性"提示（**不含** NAND/SLC 混合加速）
 */

/* —— ① 备用数据流（ADS）—— */
/** 单个数据流的描述。`name` 是**借用指针**（同 `dir_entry.name` 的借用规则）。 */
typedef struct stfs_stream_info {
    uint32_t    struct_size;
    uint32_t    name_bytes;
    const char *name;          /* UTF-8，非 NUL 终止 */
    uint64_t    size_bytes;
    uint64_t    alloc_bytes;
} STFS_ALIGN8 stfs_stream_info_t;

typedef struct stfs_stream_enum_options {
    uint32_t             struct_size;
    uint32_t             reserved0;
    stfs_handle_t        file;
    uint32_t             start_index;   /* 分页起点（首次 0） */
    uint32_t             max_entries;
    stfs_stream_info_t  *entries;       /* 调用方数组 */
} STFS_ALIGN8 stfs_stream_enum_options_t;

typedef struct stfs_stream_enum_result {
    uint32_t struct_size;
    uint32_t entry_count;
    uint32_t next_index;      /* 0 = 已走完 */
    uint32_t reserved0;
} STFS_ALIGN8 stfs_stream_enum_result_t;

/* —— ② 稀疏文件：extent 分布的**唯一**观察面 —— */
#define STFS_EXTENT_DATA       (1u << 0)  /* 有数据 */
#define STFS_EXTENT_HOLE       (1u << 1)  /* 空洞：不占簇，读出为 0 */
#define STFS_EXTENT_UNWRITTEN  (1u << 2)  /* 已预留但未写：读出为 0，**不等于**空洞 */

/** 文件内的一段（数据 / 空洞 / 未写）。
 *
 *  ⚠️ 命名：**不叫 `stfs_extent_t`** —— 包 70 的回收面已有一个同名的「簇区间」类型
 *  （`stfs_reclaim_extent_t`，只有首簇+簇数）。两者概念不同（这里是**文件偏移视图**），
 *  同名会让任何同时 include 两个头的 TU 直接编不过（2026-11-11 实测）。 */
typedef struct stfs_file_extent {
    uint32_t       struct_size;
    uint32_t       flags;          /* STFS_EXTENT_* */
    stfs_cluster_t first_cluster;  /* HOLE 时无意义（0） */
    uint64_t       cluster_count;  /* HOLE 时为 0（空洞不占簇） */
    uint64_t       file_offset;    /* 该段在文件内的起始偏移（字节） */
    uint64_t       byte_length;
} STFS_ALIGN8 stfs_file_extent_t;

typedef struct stfs_extent_query_options {
    uint32_t       struct_size;
    uint32_t       flags;          /* 保留，必须传 0 */
    stfs_handle_t  file;
    uint64_t       start_offset;   /* 起始文件偏移（字节） */
    uint32_t       max_entries;
    uint32_t       reserved0;
    void          *entries;        /* 调用方数组，元素为 stfs_file_extent_t */
} STFS_ALIGN8 stfs_extent_query_options_t;

typedef struct stfs_extent_query_result {
    uint32_t struct_size;
    uint32_t entry_count;
    uint64_t next_offset;   /* 0 = 已走完 */
} STFS_ALIGN8 stfs_extent_query_result_t;

/* —— ③ 配额（按责任主体计量）—— */
typedef struct stfs_quota {
    uint32_t       struct_size;
    uint32_t       flags;        /* bit0 = 上限为硬限制（超出即 NO_SPACE） */
    stfs_subject_t subject;
    uint64_t       used_bytes;
    uint64_t       limit_bytes;  /* 0 = 无限制 */
    uint64_t       used_inodes;
    uint64_t       limit_inodes; /* 0 = 无限制 */
} STFS_ALIGN8 stfs_quota_t;

/* —— ④ send / recv（流式复制）—— */
typedef struct stfs_send_options {
    uint32_t          struct_size;
    uint32_t          flags;         /* 保留，必须传 0 */
    stfs_snapshot_id_t snapshot;     /* 0 = 当前活动层 */
    stfs_subvol_id_t   subvol;       /* 0 = 默认子卷 */
    uint32_t          proto_version; /* 必须为 1 */
    uint32_t          reserved0;
} STFS_ALIGN8 stfs_send_options_t;

typedef struct stfs_send_chunk {
    uint32_t struct_size;
    uint32_t flags;      /* bit0 = 流结束（此时 bytes = 0） */
    uint64_t seq;        /* 流内序号，从 0 起严格递增 */
    uint64_t bytes;      /* 本次读到的字节数 */
    void    *buf;        /* 调用方缓冲 */
    uint32_t cap;        /* buf 容量 */
    uint32_t reserved0;
} STFS_ALIGN8 stfs_send_chunk_t;

typedef struct stfs_recv_options {
    uint32_t         struct_size;
    uint32_t         flags;          /* 保留，必须传 0 */
    stfs_subvol_id_t target_subvol;  /* 0 = 默认子卷 */
    uint32_t         on_conflict;    /* stfs_conflict_policy_t */
    uint32_t         reserved0;
} STFS_ALIGN8 stfs_recv_options_t;

typedef struct stfs_recv_result {
    uint32_t struct_size;
    uint32_t entries_applied;
    uint64_t bytes_applied;
} STFS_ALIGN8 stfs_recv_result_t;

/* —— ⑤ 字节范围锁（SMB/CIFS 与 POSIX fcntl 同构）—— */
#define STFS_LOCK_EXCLUSIVE (1u << 0)  /* 独占（写锁）；0 = 共享（读锁） */
#define STFS_LOCK_WAIT      (1u << 1)  /* 冲突时等待；0 = 立即失败（TXN_CONFLICT） */
#define STFS_LOCK_NO_FAIL   (1u << 2)  /* 仅供查询：只探测不获取 */

typedef struct stfs_lock_range {
    uint32_t      struct_size;
    uint32_t      flags;       /* STFS_LOCK_* */
    stfs_handle_t file;
    uint64_t      offset;
    uint64_t      length;      /* 0 = 到文件末尾 */
    uint32_t      owner_id;    /* 锁持有者标识（进程/会话），0 = 由实现分配 */
    uint32_t      reserved0;
} STFS_ALIGN8 stfs_lock_range_t;

/* —— ⑥ SSD 语义化放置（ZNS/FDP 同构；**不含**混合加速）—— */
#define STFS_PLACE_NO_HINT    0u
#define STFS_PLACE_HOT        1u  /* 高频改写 */
#define STFS_PLACE_COLD       2u  /* 冷数据（长期不改） */
#define STFS_PLACE_SEQUENTIAL 3u  /* 顺序写为主 */
#define STFS_PLACE_APPEND     4u  /* 追加写为主（日志类） */

typedef struct stfs_place_hint {
    uint32_t      struct_size;
    uint32_t      place_class;   /* STFS_PLACE_* */
    stfs_handle_t target;        /* 文件或目录句柄（0 = 卷默认） */
    uint32_t      target_kind;   /* 0 = 卷 / 1 = 文件 / 2 = 目录 */
    uint32_t      flags;         /* 保留，必须传 0 */
} STFS_ALIGN8 stfs_place_hint_t;

STFS_STATIC_ASSERT(sizeof(stfs_stream_info_t) == 32, "stfs_stream_info_t 必须为 32 字节");
STFS_STATIC_ASSERT(sizeof(stfs_stream_enum_options_t) == 32, "stfs_stream_enum_options_t 必须为 32 字节");
STFS_STATIC_ASSERT(sizeof(stfs_stream_enum_result_t) == 16, "stfs_stream_enum_result_t 必须为 16 字节");
STFS_STATIC_ASSERT(sizeof(stfs_file_extent_t) == 40, "stfs_file_extent_t 必须为 40 字节");
STFS_STATIC_ASSERT(sizeof(stfs_extent_query_options_t) == 40, "stfs_extent_query_options_t 必须为 40 字节");
STFS_STATIC_ASSERT(sizeof(stfs_extent_query_result_t) == 16, "stfs_extent_query_result_t 必须为 16 字节");
STFS_STATIC_ASSERT(sizeof(stfs_quota_t) == 80, "stfs_quota_t 必须为 80 字节");
STFS_STATIC_ASSERT(sizeof(stfs_send_options_t) == 32, "stfs_send_options_t 必须为 32 字节");
STFS_STATIC_ASSERT(sizeof(stfs_send_chunk_t) == 40, "stfs_send_chunk_t 必须为 40 字节");
STFS_STATIC_ASSERT(sizeof(stfs_recv_options_t) == 24, "stfs_recv_options_t 必须为 24 字节");
STFS_STATIC_ASSERT(sizeof(stfs_recv_result_t) == 16, "stfs_recv_result_t 必须为 16 字节");
STFS_STATIC_ASSERT(sizeof(stfs_lock_range_t) == 40, "stfs_lock_range_t 必须为 40 字节");
STFS_STATIC_ASSERT(sizeof(stfs_place_hint_t) == 24, "stfs_place_hint_t 必须为 24 字节");

/* ==========================================================================
 * 10. 事件 / 主体 / 窗口
 * ========================================================================== */

typedef struct stfs_deferred_event {
    uint32_t       struct_size;
    uint32_t       kind;      /* stfs_event_kind_t */
    stfs_seq_t     seq;
    stfs_subject_t subject;
    uint64_t       offset;
    uint64_t       length;
    int64_t        occurred_ns;
    uint32_t       crc32c;    /* 覆盖事件记录本体，识别撕裂记录 */
    uint32_t       reserved0;
} STFS_ALIGN8 stfs_deferred_event_t;

typedef struct stfs_event_drain_options {
    uint32_t struct_size;
    uint32_t max_events;
    uint32_t high_priority_only;
    uint32_t reserved0;
} STFS_ALIGN8 stfs_event_drain_options_t;

typedef struct stfs_event_drain_result {
    uint32_t               struct_size;
    uint32_t               event_count;
    uint32_t               reserved0;
    uint32_t               reserved1;
    stfs_deferred_event_t *events;   /* 调用方提供的数组 */
    /** 剩余高优先积压量（**可观察性要求**：高优先必须可被验证）。 */
    uint64_t               high_priority_backlog;
    uint64_t               total_backlog;
} STFS_ALIGN8 stfs_event_drain_result_t;

typedef struct stfs_subject_query_result {
    uint32_t       struct_size;
    uint32_t       state;      /* stfs_subject_state_t */
    stfs_subject_t subject;
    uint32_t       authority;  /* stfs_authority_t */
    uint32_t       progress;   /* 0..10000，万分比 */
    /** 已越过半数：**仅具备移交资格**，不等于已移交。 */
    uint32_t       crossed_half;
    /** 已实际移交：权威方已切、世代已递增。窗口边界执行。 */
    uint32_t       handed_over;
} STFS_ALIGN8 stfs_subject_query_result_t;

typedef struct stfs_subject_invalidate_options {
    uint32_t       struct_size;
    uint32_t       subject_count;
    /**
     * 触发失效的变更序号（单调）。接收方据此判定重复通知——因此通知
     * **幂等、可丢失、可乱序、可重放**：漏收一条不会造成永久陈旧，
     * 收到重复也无副作用。
     */
    stfs_seq_t     since_seq;
    uint64_t       reserved0;
    const stfs_subject_t *subjects;
} STFS_ALIGN8 stfs_subject_invalidate_options_t;

typedef struct stfs_window_options {
    uint32_t struct_size;
    uint32_t wait;
    /** 本次窗口允许的最大转换预算（条目数），用于升降层转换。 */
    uint64_t convert_budget;
} STFS_ALIGN8 stfs_window_options_t;

typedef struct stfs_window_result {
    uint32_t struct_size;
    uint32_t reserved0;
    uint64_t window_id;
    /**
     * 本次窗口实际移交的主体数量。
     * **0 表示空窗口**：空窗口必须是**完全无操作**——不递增任何世代、
     * 不产生任何失效，否则会造成无意义的缓存失效风暴。
     */
    uint32_t       handed_over_count;
    uint32_t       reserved1;
    uint64_t       converted_entries;
    /** 未能转换、留待下个窗口的条目数（支持可中断续作）。 */
    uint64_t       deferred_entries;
    uint32_t       mutated_count;
    uint32_t       reserved2;
    /** 实际发生世代变化的主体。空窗口时必须 count 为 0。 */
    stfs_subject_t *mutated_subjects;
} STFS_ALIGN8 stfs_window_result_t;

/* ==========================================================================
 * 11. 安全路径（L4）
 *
 *     五条禁令：零动态分配 / 零阻塞 / 零递归 / 零断言 / 零复杂状态机。
 *     只暴露 L0+L1 的对应操作；所有缓冲区**由调用方提供**。
 * ========================================================================== */

typedef struct stfs_safe_context {
    uint32_t      struct_size;
    uint32_t      cluster_size;
    stfs_handle_t device;        /* 由宿主提供；安全路径不做设备发现 */
    uint32_t      io_timeout_ms; /* 固定 STFS_SAFEPATH_IO_TIMEOUT_MS */
    uint32_t      max_depth;     /* 固定 STFS_SAFEPATH_MAX_DEPTH */
} STFS_ALIGN8 stfs_safe_context_t;

typedef struct stfs_safe_sector_options {
    uint32_t struct_size;
    uint32_t count;      /* 扇区数（512B/扇区） */
    uint64_t lba;        /* 起始 LBA（**扇区**，非簇） */
    uint8_t *buf;        /* 调用方提供；>= count * 512 */
    uint32_t timeout_ms; /* 0 = STFS_SAFEPATH_IO_TIMEOUT_MS */
    /** 保留字段：**必须传 1**。实现固定执行一次快速最小重试（传 0 不改变
     *  行为，重试不可关闭）；v1.1 计划移除此字段。 */
    uint32_t allow_quick_retry;
} STFS_ALIGN8 stfs_safe_sector_options_t;

typedef struct stfs_safe_io_result {
    uint32_t struct_size;
    uint32_t sectors_done;
    uint32_t timed_out;
    /**
     * 已进行且完成了一次快速最小重试。
     * **写是否生效看 `quick_retry_succeeded`，不要只看本字段**：
     *   - `quick_retry_succeeded = 1` -> 写已生效，**不得重发同一写请求**（防双写铁律）；
     *   - `quick_retry_succeeded = 0` -> 两次均失败，**写未生效，此情形允许重发**。
     */
    uint32_t quick_retry_done;
    /** 快速重试是否成功。1 = 写已生效；0 = 两次均失败（**唯一**允许重发的情形）。 */
    uint32_t quick_retry_succeeded;
    /** 因重试成功而留待补充的工作是否已登记为高优先事件；
     *  在 quick_retry_succeeded = 1 而本字段 = 0 时，存在**未登记的完整性缺口**。 */
    uint32_t supplement_registered;
    uint32_t reserved0;
    /**
     * 保留（**必须传 0**）。v1.8.0 显式补齐到 **32 字节**。
     *
     * 为什么必须显式补：`STFS_ALIGN8` 在 **MSVC** 下是 `__declspec(align(8))`，
     * 它只抬对齐、**不**把 sizeof 补到对齐倍数（该结构实测 **28**）；GCC/Clang 的
     * `__attribute__((aligned(8)))` 会补到 **32**。同一份 ABI 在两种编译器下尺寸
     * 不同 ⇒ 结构体数组步长错位（正是本文件开头 §版本策略 第 4 条要消灭的那类事故）。
     * 加一个显式保留字后两编译器**都为 32**：GCC 原本就按 32 布局（偏移与总大小不变），
     * MSVC 由 28 变 32 ⇒ **编译器无关**。由下面的静态断言锁死。
     */
    uint32_t reserved1;
} STFS_ALIGN8 stfs_safe_io_result_t;

STFS_STATIC_ASSERT(sizeof(stfs_safe_io_result_t) == 32,
                   "stfs_safe_io_result_t 必须为 32 字节（MSVC 的 align(8) 不补 sizeof）");

typedef struct stfs_safe_ledger_result {
    uint32_t      struct_size;
    uint32_t      version;
    uint32_t      cluster_size;
    uint32_t      boot_entry_count;
    stfs_txn_id_t txn_id;
    /*
     * ── B7（地址宽度 u32→u64）：三个簇号宽化为 `stfs_cluster_t` ──────────────
     *
     * 盘上 `stfs_disk_ledger_t` 的三个簇号已宽化；若这里保持 `uint32_t`，值会在
     * **API 边界被静默截断** ⇒ "u64 真正到位"要求接口签名同步（本批 §3 明列"接口签名"）。
     *
     * 字段次序**有意调整**：三个 u64 簇号连续排布，`crossfile_clusters`（**簇数**，
     * 不随地址位宽变，保持 u32）与 `from_secondary` 并到一处，使结构在 8 字节对齐下
     * **零隐式填充**（沿用原次序会让 u32 之后接 u64、空出两个 4 字节洞）。80 → 88 字节。
     *
     * 这是**破坏性**（非加性）变更，`STFS_ABI_MAJOR/MINOR` 未随本批变动 ⇒ 已单列
     * 为交接报告裁定项 **R1**（连同"整批宽化后 ABI 号该怎么动"一起裁定）。
     */
    stfs_cluster_t checkpoint_cluster;
    stfs_cluster_t crossfile_start_cluster;
    stfs_cluster_t root_log_cluster;
    uint32_t      crossfile_clusters;
    uint32_t      from_secondary; /* 主总账损坏，已降级到副总账 */
    uint64_t      journal_total_bytes;
    /*
     * —— 副本地址（v1.1.0 尾部追加；MINOR 变更，`struct_size` 机制保证旧调用方仍可工作）——
     *
     * **取自盘上自描述值**（`stfs_disk_ledger_t::secondary_lba` 等），不是现场推导：
     * 上层（日志体系、只读诊断、绑定层）需要"另一份副本 / 引导表在哪"，才不必自己
     * 重算容量推导——那正是规则重复的来源（meta 仓 `10-公共约定` §14.4 / §14.5）。
     *
     * 契约：同一磁盘格式版本内，这三个值必须与 `stfs_disk_layout.h` 的推导规则一致；
     * 不一致即判**损坏**（布局演进必须走 `version`，不得静默漂移）。
     * `secondary_lba == 0` 表示该卷**无副总账立足区**（分区过小）。
     */
    uint64_t      secondary_lba;         /* 副总账区起始 LBA（0 = 无立足区） */
    uint64_t      boot_table_lba;        /* 引导文件表（主）LBA */
    uint64_t      boot_table_backup_lba; /* 引导文件表（副）LBA */
} STFS_ALIGN8 stfs_safe_ledger_result_t;

/* ── B7：布局锁定（宽化后 80 → 88 字节，零隐式填充）─────────────────────────── */
STFS_STATIC_ASSERT(sizeof(stfs_safe_ledger_result_t) == 88,
                   "stfs_safe_ledger_result_t 必须为 88 字节（B7：三个簇号 u32→u64）");
STFS_STATIC_ASSERT(offsetof(stfs_safe_ledger_result_t, checkpoint_cluster) == 24,
                   "checkpoint_cluster 偏移必须为 24");
STFS_STATIC_ASSERT(offsetof(stfs_safe_ledger_result_t, crossfile_start_cluster) == 32,
                   "crossfile_start_cluster 偏移必须为 32");
STFS_STATIC_ASSERT(offsetof(stfs_safe_ledger_result_t, root_log_cluster) == 40,
                   "root_log_cluster 偏移必须为 40");
STFS_STATIC_ASSERT(offsetof(stfs_safe_ledger_result_t, journal_total_bytes) == 56,
                   "journal_total_bytes 偏移必须为 56（零隐式填充的证据）");

typedef struct stfs_safe_boot_entry {
    uint64_t lba;
    uint64_t size_bytes;
    uint32_t crc32c;
    uint32_t role; /* 内核 / initrd / 配置 */
} STFS_ALIGN8 stfs_safe_boot_entry_t;

typedef struct stfs_safe_boot_table_result {
    uint32_t struct_size;
    uint32_t entry_count;
    uint32_t from_secondary;
    uint32_t reserved0;
    /**
     * 固定 4 个条目。
     * 可引导卷不变量：这些文件**豁免物理迁移**，否则冷启动按总账 LBA
     * 直读会读到已蒸发或复用的块。
     */
    stfs_safe_boot_entry_t entries[4];
} STFS_ALIGN8 stfs_safe_boot_table_result_t;

typedef struct stfs_safe_event_append_options {
    uint32_t       struct_size;
    uint32_t       kind; /* stfs_event_kind_t */
    stfs_subject_t subject;
    uint64_t       offset;
    uint64_t       length;
    int64_t        occurred_ns;
} STFS_ALIGN8 stfs_safe_event_append_options_t;

typedef struct stfs_safe_event_append_result {
    uint32_t   struct_size;
    uint32_t   borrowed_emergency; /* 借用了紧急保留空间 */
    stfs_seq_t seq;
} STFS_ALIGN8 stfs_safe_event_append_result_t;

/**
 * @brief 安全路径入口表。不依赖分配器、线程运行时或契约层句柄模型，
 *        以使其可在 UEFI 固件环境与早期内核中独立成立。
 */
typedef struct stfs_safepath_v1 {
    uint32_t struct_size;
    uint32_t reserved0;

    stfs_status_t (*sector_read)(const stfs_safe_context_t *ctx,
                                 const stfs_safe_sector_options_t *opts,
                                 stfs_safe_io_result_t *out);

    /**
     * 扇区写入。失败模型为**两段式**，返回值语义以下表为**唯一权威**
     * （v1.0.1 修正：快速重试成功**不**返回 STFS_OK，而是返回
     * STFS_ERR_SAFEPATH_QUICK_RETRY_DONE —— 负值在这里的含义是
     * "写已成功 + 声明重试"，不是失败）：
     *
     *   | 场景 | 返回 | out 标志 |
     *   | :--- | :--- | :--- |
     *   | 首次成功 | STFS_OK | quick_retry_done=0 |
     *   | 首次失败，重试成功，事件已登记 | STFS_ERR_SAFEPATH_QUICK_RETRY_DONE | quick_retry_done=1, quick_retry_succeeded=1, supplement_registered=1 |
     *   | 首次失败，重试成功，事件登记失败 | STFS_ERR_SAFEPATH_EVENT_LOG_EXHAUSTED 或 STFS_ERR_SAFEPATH_APPEND_UNCERTAIN | quick_retry_done=1, quick_retry_succeeded=1, supplement_registered=0 |
     *   | 两次均失败 | 终局写错误（TIMEOUT / INTEGRITY_UNCERTAIN / DEVICE_WRITE_PROTECTED / CORRUPT） | quick_retry_done=1, quick_retry_succeeded=0 |
     *
     * **防双写铁律**：除"两次均失败"（**写未生效，此情形允许重发**）外，
     * 写已生效——调用方在**任何**非 STFS_OK 返回下都**不得重发同一写请求**
     * （重发会造成双写）。收到 QUICK_RETRY_DONE 后应当做的事是排空高优先
     * 事件，而不是重写。
     *
     * 本函数的 out 在**任何**返回值下都有效（覆盖"out 仅在 STFS_OK 时
     * 有效"的全局约定——它的错误路径同样承载事实链）。
     *
     * 快速重试为**最小实现**：无分配、无日志、无状态机，剥除一切可选环节，
     * 只做那一次必要的扇区写。
     */
    stfs_status_t (*sector_write)(const stfs_safe_context_t *ctx,
                                  const stfs_safe_sector_options_t *opts,
                                  stfs_safe_io_result_t *out);

    int (*verify_crc32c)(const uint8_t *buf, size_t len, uint32_t expected);

    stfs_status_t (*ledger_parse)(const stfs_safe_context_t *ctx,
                                  stfs_safe_ledger_result_t *out);

    stfs_status_t (*boot_table_parse)(const stfs_safe_context_t *ctx,
                                      stfs_safe_boot_table_result_t *out);

    stfs_status_t (*kernel_read)(const stfs_safe_context_t *ctx,
                                 const stfs_safe_boot_entry_t *entry,
                                 uint8_t *buf, size_t buf_len,
                                 stfs_safe_io_result_t *out);

    /**
     * 追加一条定长高优先事件记录。
     *
     * 这是安全路径中**唯一**偏离"每次调用独立"的操作，属显式列出的例外。
     *
     * 失败语义：
     *   - 事件区（含借用紧急空间）满 -> STFS_ERR_SAFEPATH_EVENT_LOG_EXHAUSTED
     *     （终局）。
     *   - 追加本身失败 -> STFS_ERR_SAFEPATH_APPEND_UNCERTAIN（终局）：
     *     **数据已写入但完整性不确定**。不可重试，必须靠 CRC32C 事后核验
     *     + 降级链（主总账 -> 副总账 -> 碎片备份）处置。
     *   **绝不静默丢弃高优先事件。**
     *
     * 入参 → 盘上记录映射契约（v1；记录定长 STFS_SAFEPATH_EVENT_SIZE = 64 B，
     * 一条记录独占一个 512 B 扇区，crc32c 覆盖含隐式填充）：
     *   - kind / subject(40 B 全量) / offset —— 原样落盘；
     *   - length —— 截为 uint32 落盘（更大范围以 subject.a/b 为准）；
     *   - occurred_ns —— **不落盘**（排空时由上层重新计时）；
     *   - 本函数的入参结构（72 B）是调用形态，**不是**盘上布局；
     *     盘上记录的权威布局由开发包 20 的 stfs_disk_layout.h 定义并静态锁定。
     */
    stfs_status_t (*event_append)(const stfs_safe_context_t *ctx,
                                  const stfs_safe_event_append_options_t *opts,
                                  stfs_safe_event_append_result_t *out);
} STFS_ALIGN8 stfs_safepath_v1_t;

/* ==========================================================================
 * 12. 引导（仅当卷承担系统引导时启用）
 *
 *     三阶段状态机。阶段三接管是**所有权交接**，必须显式化，
 *     否则存在两个都自认权威的窗口。
 * ========================================================================== */

#define STFS_BOOT_HANDOVER_INVALIDATE_EFI_CACHE (UINT64_C(1) << 0)

typedef struct stfs_boot_handover_options {
    uint32_t struct_size;
    uint32_t target; /* stfs_boot_stage_t；只允许推进，不允许回退 */
    uint64_t flags;  /* STFS_BOOT_HANDOVER_INVALIDATE_EFI_CACHE */
} STFS_ALIGN8 stfs_boot_handover_options_t;

/*
 * ⚠️ **内核宏撞车（T20 真编译实测，2026-11-12）**：内核在 `<asm/current.h>` 里
 * `#define current get_current()`，于是下面这个**字段名** `current` 被展开成
 * `uint32_t get_current();` ⇒ 报"field 'get_current' declared as a function" +
 * "function declaration isn't a prototype"（两条错误其实是同一个根因，第二条是级联）。
 * 字段名属于**源码兼容**而非 ABI（布局只看类型与顺序），所以**不改名**——
 * 改名的代价是 B0 的 9 个消费点跟着改，而收益是零（布局一字不动）。
 * 用 `push_macro/pop_macro` 只在这一个结构体的定义区间内撤掉该宏，**定义完原样还原**
 * （GCC/Clang/MSVC 都支持；且本分支只在 `__KERNEL__` 下生效，用户态/UEFI 完全不受影响）。
 */
#if defined(__KERNEL__)
#  pragma push_macro("current")
#  undef current
#endif
typedef struct stfs_boot_handover_result {
    uint32_t   struct_size;
    uint32_t   previous;  /* stfs_boot_stage_t */
    uint32_t   current;   /* stfs_boot_stage_t */
    uint32_t   authority; /* stfs_authority_t */
    /** 交接时递增的**卷级世代**。
     *
     *  ⚠️ **勘误（v1.2.0）**：本字段此前写作"使**所有**缓存整体失效一次"，
     *  与同文件 §5/§8.1 的定义（缓存条目有效性**只由 `(kind, a, b) + 世代号`
     *  决定**，"**不是**按卷级或全局事务号）**矛盾** —— 两条不能同真。
     *  现按后者（判据本体）落定：
     *
     *    `volume_gen` = **VOLUME 这一责任主体**的世代。
     *    它的效力 = "**以 VOLUME 主体为键**的缓存条目全部失效一次"，
     *    **不是**"任何缓存无条件清空"。
     *
     *  与 `stfs_volume_info_t::mounted_at_seq` 的分工（设计文档 §13.3）：
     *  后者是**整体重整的基准点**（判"我的整体视图是否已过时到需要重整"），
     *  **不用于**逐个条目的有效性校验。 */
    stfs_gen_t volume_gen;
} STFS_ALIGN8 stfs_boot_handover_result_t;
#if defined(__KERNEL__)
#  pragma pop_macro("current")   /* 定义结束，把内核的 current 宏原样还回去 */
#endif

/** **交接后 `authority` 的取值契约（v1.2.0 追认）** —— 此前本文件只给了
 *  枚举值与"移交进行中（窗口内）仍为源侧"的注释，**没有**给出"交接后取哪个"：
 *
 *  | 交给 | `authority` | 含义 |
 *  | :--- | :--- | :--- |
 *  | `STFS_BOOT_STAGE_KERNEL_INIT`（阶段二） | `STFS_AUTHORITY_HANDOVER_PENDING` | 移交进行中（窗口内），**仍为源侧** |
 *  | `STFS_BOOT_STAGE_ADVANCED_DRIVER`（阶段三） | `STFS_AUTHORITY_LOCAL` | 源侧退出，高级驱动即权威 |
 *
 *  依据：设计文档 §9.4「归属判定的权威不对称层级」与 §11.2「阶段转移是所有权交接」。
 *  实现侧的单一判据点在 `stfs_b0_boot_handover()`（见 `B0-EFI只读驱动/FREEZE.md` §9.1）。 */

/* ==========================================================================
 * 13. 设备健康
 * ========================================================================== */

typedef struct stfs_device_health {
    uint32_t struct_size;
    uint32_t smart_available;
    uint32_t health_percent; /* 0..100；0 = 不可用 */
    uint32_t degraded;
    uint64_t reallocated_sectors;
    uint64_t pending_sectors;
    uint64_t uncorrectable_sectors;
    uint64_t migrations_triggered;
    /** 温度（摄氏，v1.10.0 尾部追加）。0 且 smart_available==0 ⇒ 未取得，**不是 0℃**。 */
    uint32_t temperature_celsius;
    uint32_t reserved0;
} STFS_ALIGN8 stfs_device_health_t;

/** `flush_ex` 的出参（v1.10.0）。**为什么需要**：`volume_flush(volume, sync)` 没有出参，
 *  而 Windows 驱动用它落 `FlushShards`/`FlushBarrier` —— 那是「先数据、后提交点」（R-16）
 *  在**现场唯一可读的证据**。为了形式统一而删掉证据，等于契约在逼人做假绿。 */
typedef struct stfs_flush_result {
    uint32_t struct_size;
    uint32_t shards_written;   /* 本次落盘的分片数 */
    uint64_t device_barrier;   /* 1 = 已下发设备屏障 */
    uint64_t bytes_flushed;
} STFS_ALIGN8 stfs_flush_result_t;

STFS_STATIC_ASSERT(sizeof(stfs_flush_result_t) == 24, "stfs_flush_result_t 必须为 24 字节");

/* ── v1.10.0（批次 B2a）：**卷识别 / 目录关闭 / 按 id 取属性** ----------------
 *
 * 三件都来自实测缺口（不是发明）：
 *  · 卷识别：驱动在挂载前/验卷时**只能比首扇区 4 字节 OEM**，而两块不同的 StFS 盘互换时
 *    验卷照样回 SUCCESS（D-39）。且它硬编码 OEM 常量 3 份，与「卷识别=读总账」自相矛盾。
 *  · 目录关闭：`file_close` 明确拒目录，而公开面**没有 dir_close** ⇒ 长驻挂载慢性槽泄漏
 *    （adversarial_probe 已实测「池满拿到 NO_SPACE，成因不是卷没有簇」）。
 *  · 按 id 取属性：`file_open(file_id)` 现报 NOT_SUPPORTED ⇒ VFS 的 iget/getattr 在无句柄时
 *    只能填缓存值（正是「缓存当权威」的入口）。
 */

/** 卷身份（`STFS_OP_VOLUME_IDENTIFY` 的出参）。**不建卷上下文、不分配、不取句柄**。
 *  三态：`is_stfs = 1` 是我的卷；`is_stfs = 0` **不是我的卷（不是错误，返回 OK）**；
 *  返回 `STFS_ERR_CORRUPT` = 是我的卷但坏了（必须与"不是我的"可区分）。 */
typedef struct stfs_volume_identity {
    uint32_t struct_size;
    uint32_t is_stfs;
    uint8_t  uuid[16];
    uint32_t cluster_size;
    uint32_t format_version_disk;
    uint32_t format_version_storage;
    uint32_t format_version_meta;
    uint32_t format_version_journal;
    uint64_t vol_attrs;
    uint64_t total_sectors;
} STFS_ALIGN8 stfs_volume_identity_t;

STFS_STATIC_ASSERT(sizeof(stfs_volume_identity_t) == 64,
                   "stfs_volume_identity_t 必须为 64 字节");
STFS_STATIC_ASSERT(sizeof(stfs_device_health_t) == 56, "stfs_device_health_t 必须为 56 字节");

/* ==========================================================================
 * 13b. 内核专用子表（v1.13.0，批次 B2b）
 *
 * **为什么另开一张表**：驱动要「零包内头」，但它依赖的 27 个符号里有 16 个吃
 * `stfs_blk_alloc_ctx_t` / `stfs_journal_context_t`、4 个吃句柄槽、1 个吃回调 ——
 * 把这些**实现层布局**搬进 `stfs_api_v1_t` 等于把 70/50/40 的内部结构变成 ABI。
 * ⇒ 内核路径单独一张表，**可以带自己的枚举与结构**（例如 `stfs_blk_status_t` 原样暴露，
 *   不做映射：18 个值里 12 个在 `stfs_status_t` 无对应，强行映射会静默丢语义）。
 *
 * **取表**：经主表尾部的 `kernel()` 成员（与 `safepath()` 同形），不是独立导出符号。
 *
 * **本表分批填**：
 *   已定：句柄槽 4（`void *slot` 不透明）/ 分配器 11（`void *ctx` + 暴露 5 个 blk 类型）/
 *         存储面 `st_cluster_is_bad` / meta 助手 `path_resolve` + `name_fold_eq`
 *   待 `journal_*_ex` 落地：日志 5 条
 * ⚠️ **成员逐个加，签名必须现读包根头**——不许凭印象写（今晚已因此错过两次）。
 */
#include "stfs_kernel_types.h"   /* 内核子表用到的类型（stfs_kernel_ 前缀，抄写自各包根头） */

typedef struct stfs_kernel_v1 {
    uint32_t struct_size;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t reserved0;

    /* ── ① 句柄槽（4 个符号 / 22 站点）---------------------------------------
     * **全部不透明 `void*`**：驱动实测 22 个站点全是同一三行模式
     * （`slot_of` → 判空 → `slot_free`），**零处解引用槽字段**。
     * 槽是**分配策略**（128 B 结构），进公开 ABI 就把策略变契约 ⇒ 这里只给句柄。
     * 槽数组由调用方提供（`slots`/`slot_capacity`），与「存储交还调用方」同源。 */
    /* v1.20.0：返回类型由 `void *` 改回 `void`。
     * 为什么改：40 的 `stfs_meta_slots_attach` 本来就返回 `void`，表里写成 `void *` 只能让
     * 适配器 `return NULL` —— 那是一个**没有语义的返回值**，而
     * `if (kernel->slots_attach(...) == NULL)` 会**永远失败**、`!= NULL` 会**永远成功**（更坏），
     * 且**没有任何编译期判据会红**。这与 `bytes_flushed` 恒 0 是同一族（会骗人的接口）。
     * 改成 `void` 后，误用变成**编译错误**，而不是运行期的静默错判。 */
    void (*slots_attach)(void *ctx, void *slots, uint32_t capacity);
    void *(*slot_of)(stfs_handle_t handle, stfs_handle_t volume);
    /** `subject` 是**公开类型**（`stfs_subject_t`），不泄漏 40 的槽结构。 */
    void *(*slot_alloc)(stfs_handle_t volume, uint32_t kind,
                        const stfs_subject_t *subject, stfs_cluster_t cluster);
    void (*slot_free)(void *slot);

    /* ── ② meta 助手（2 个符号）---------------------------------------------
     * `name_fold_eq`：大小写折叠比较，返回 1 = 相等。驱动用它做保留名/同名判定，
     *   自己实现一遍就是第二套折叠规则（NFKC/WTF-8 细节会漂）。 */
    uint32_t (*name_fold_eq)(const char *a, const char *b);

    /* ── ③ 存储面（1/3）：坏簇查询 ------------------------------------------
     * ⚠️ 返回 1 只表示「**已知**坏」；返回 0 **不等于**「这一簇是好的」——
     *   位图未启用/未扫完时"没有已知坏道"≠"不知道有没有坏道"（见 `STFS_ALLOC_FLAG_BITMAP_UNTRUSTED`）。 */
    stfs_status_t (*cluster_is_bad)(stfs_handle_t handle, stfs_cluster_t cluster,
                                    uint32_t *out_bad);

    /* ── ④ 分配器（11 个符号 / 14 站点）-------------------------------------
     * **ctx 不透明**（`void*`，尺寸由 `ctx_bytes` 给）：驱动只经自有缓冲取址、从不读字段。
     * 但**选项/诊断/状态三个类型必须可见**（驱动逐字段填 13 项、读 6 个 diag 字段、比较状态枚举）
     * ⇒ 见 `stfs_kernel_types.h`。
     * ⚠️ 返回类型是 `stfs_kernel_blk_status_t`（18 值），**不做映射**：表内无损、表外统一。 */
    uint64_t (*blk_alloc_ctx_bytes)(const stfs_kernel_blk_alloc_options_t *opt);
    stfs_kernel_blk_status_t (*blk_alloc_init)(void *ctx,
                                               const stfs_kernel_blk_alloc_options_t *opt);
    stfs_kernel_blk_status_t (*blk_alloc_note_extent)(void *ctx, uint64_t first_cluster,
                                                      uint64_t cluster_count);
    stfs_kernel_blk_status_t (*blk_alloc_seal)(void *ctx);
    stfs_kernel_blk_status_t (*blk_alloc_reserve)(void *ctx, uint64_t cluster_count,
                                                  uint32_t purpose, uint64_t *out_first_cluster);
    stfs_kernel_blk_status_t (*blk_alloc_release)(void *ctx, uint64_t first_cluster,
                                                  uint64_t cluster_count);
    stfs_kernel_blk_status_t (*blk_alloc_states)(const void *ctx, uint64_t first_cluster,
                                                 uint32_t count,
                                                 stfs_kernel_cluster_state_t *out_states);
    stfs_kernel_blk_status_t (*blk_alloc_space)(const void *ctx, uint64_t *out_used_clusters,
                                                uint64_t *out_total_clusters);
    stfs_kernel_blk_status_t (*blk_alloc_diag)(const void *ctx,
                                               stfs_kernel_blk_alloc_diag_t *out);
    stfs_kernel_blk_status_t (*blk_alloc_hold)(void *ctx, uint64_t first_cluster,
                                               uint64_t cluster_count, uint32_t purpose);
    stfs_kernel_blk_status_t (*blk_alloc_unhold)(void *ctx, uint64_t first_cluster,
                                                 uint64_t cluster_count);

    /* ── ⑤ 存储面（2/3）：引导默认几何 -------------------------------------
     * `segment_count == 0` 时 `stfs_st_open` 用它推导默认几何；**只是引导默认**，
     * 盘上几何仍以总账为准（"本层接受几何、校验它、按它换算"）。 */
    stfs_status_t (*geometry_default)(uint64_t partition_sectors, uint32_t cluster_size,
                                      stfs_kernel_st_geometry_t *out);

    /* ── ⑥ meta 助手（2/2）：路径解析 ---------------------------------------
     * 驱动把 Win32 路径原样交给它，**别自己分段**——分段规则（大小写折叠、WTF-8、
     * 保留名）只有一份实现点。 */
    stfs_status_t (*path_resolve)(stfs_handle_t volume, stfs_handle_t base, const char *path,
                                  stfs_kernel_path_resolve_result_t *out);

    /* ── ⑦ 日志（1/6）：构造头记录（**不需要上下文**，故无需 `_ex` 形态）----
     * 它在调用方缓冲里造一个空日志区的头记录（含 CRC，不落盘），只吃一段字节 +
     * 初始化选项 ⇒ 内核侧只需 `stfs_kernel_journal_head_init_options_t`（布局镜像）。
     * **驱动「全新卷首挂」那条路径就是它**（§13.2 第 4 个站点），别漏。 */
    stfs_status_t (*journal_head_init)(uint8_t *head, uint32_t head_bytes,
                                       const stfs_kernel_journal_head_init_options_t *init);

    /* ── ⑦ 日志（2/6～5/6）：不透明 ctx 形态（`_ex`）-------------------------
     * 为什么用 `_ex` 而不是把 `stfs_journal_context_t` 搬进来：该结构内嵌
     * **30 的存储上下文 + 40 的上下文指针**，搬进来等于把三层布局变成内核契约。
     * `_ex` 让内核只持一块**不透明内存**（尺寸由 `journal_ctx_bytes` 给）。
     * 驱动侧配套：`.state` 改由驱动自持 `opened` 标志（已落地）。 */
    uint32_t (*journal_ctx_bytes)(uint32_t cluster_size);
    stfs_status_t (*journal_open_ex)(void *jctx_mem, uint32_t jctx_bytes,
                                     const stfs_kernel_journal_open_options_t *opts,
                                     stfs_cluster_t *out_root_cluster,
                                     uint32_t *out_payload_bytes);
    void (*journal_close_ex)(void *jctx_mem);
    stfs_status_t (*journal_head_write_ex)(void *jctx_mem, stfs_cluster_t log_cluster,
                                           const uint8_t *head, uint32_t head_bytes);
    stfs_status_t (*journal_head_read_ex)(void *jctx_mem, stfs_cluster_t log_cluster,
                                          uint8_t *head_out, uint32_t head_bytes,
                                          stfs_kernel_journal_head_prefix_t *out_prefix);

    /* ── ⑦ 日志（6/6）：把 30 的**存储配置**装进不透明日志块（**必须在 open_ex 之前**）
     *
     * 为什么吃 `stfs_kernel_st_config_t` 而不是 `stfs_st_context_t`：后者把
     * **调用方配置**与 **open 填充**（magic/cluster_count/capacity_bytes/commit_seq…）
     * 混在一个结构里，整体搬进来等于把 30 的完整布局变成内核契约。
     *
     * ⚠️ 这是本表里**唯一**一个不是「包根符号直连」的成员：`cfg → stfs_st_context_t`
     * 的展开**只有一处实现点**（05 装配层的适配器）。为什么不在 30 里加
     * `st_context_init`：那会往已冻结的 30 公开面加一个新入口 + 新测试，而
     * 展开逻辑本来就只有装配层有资格写（它同时看得见 30 与内核两侧的类型）。
     * 判据：适配器展开后**逐字段**等于驱动直接填 `stfs_st_context_t` 的结果
     * （`05-API装配层/test/test_kernel_types.c` 的映射断言 + 30 的 open 回读）。 */
    stfs_status_t (*journal_attach_storage_ex)(void *jctx_mem, uint32_t jctx_bytes,
                                               const stfs_kernel_st_config_t *st_cfg);

    /* ── ⑧ 存储面（2/3）：S.M.A.R.T. 周期采样 -------------------------------
     * 为什么**只有两参**（没有 policy）：驱动永远传 NULL（实测 stfs_win.c:2355），
     * 而把 30 的 `stfs_st_smart_policy_t` 搬进契约 = 又把一个 30 类型变成 ABI
     * —— 正是这张表要避免的。将来真需要 policy 再加 `smart_poll_ex`（只增不减）。
     * `handle` 是 40 上下文里的 `stfs_handle_t storage_handle`（不透明 typedef，不是 `void *`），
     * `out` 是 **API 自己的** `stfs_device_health_t`（`storage.h:990` 已是这个类型）⇒ 零新类型。 */
    stfs_status_t (*smart_poll)(stfs_handle_t handle, stfs_device_health_t *out);

    /* ── ⑨ v1.22.0：让「驱动零包内头」可达（4 个成员，27 → 31）---------------
     *
     * 依据 `STFS-COORD/11-v1.22.0内核表方案` 与 `12-驱动字段读清单`：驱动侧还有
     * 「10 处读 40 上下文 + 2 处直连库」。这 4 个只覆盖**清单里被证明需要**的那几处。
     * 全部签名只用不透明句柄 + 本头的镜像类型 ⇒ 不破坏这张表的解耦。
     *
     * 第 5 个（`journal_replay_ex`）**本批不加**：引擎还不存在，加了只能写 NULL 桩 ——
     * 而本表契约是「成员全非 NULL」。驱动那 1 处 `replay_timed` 直连**保持为已登记债务**。 */

    /** ⑨-1 CRC32C（20 的唯一实现）。驱动用它算卷序列号 `crc32c(uuid,16)`；
     *  自己写一份哈希 = 第二份实现。 */
    uint32_t (*crc32c)(const void *data, uint32_t len);

    /** ⑨-2 卷状态（**会变**的：flags / read_only / txn_id）。
     *  ⚠️ 判据：用「拷值」实现它 ⇒ RO→RW 重开后读到**旧 flags** ⇒ 必须红。 */
    stfs_status_t (*volume_state)(stfs_handle_t volume, stfs_kernel_volume_state_t *out);

    /** ⑨-3 改卷旗标（RO→RW 重开用）。
     *  ⚠️ **白名单只有一位**：`STFS_ST_OPEN_READ_ONLY`；其它位 ⇒ `INVALID_ARG`。
     *  这是**内核特权操作**，用户态不给。建表位**不在**这里（它是挂载选项 `STFS_MOUNT_INIT_TABLES`）。 */
    stfs_status_t (*volume_set_flags)(stfs_handle_t volume, uint32_t set, uint32_t clear);

    /** ⑨-4 总账解析（卷识别的**唯一**判据）。
     *  为什么必须进表：驱动现在调 20 的 `ledger_parse`，而它吃 `stfs_safe_context_t *`
     *  ⇒ 想删 `safepath.h` 就必须有一个不吃包内类型的入口。 */
    stfs_status_t (*ledger_parse)(const stfs_kernel_device_desc_t *dev,
                                  stfs_kernel_ledger_t *out);

    /* ── ⑩ v1.23.0：把「驱动包内 include」逐组归零（6 个成员，31 → 37）-----------
     *
     * 依据 `STFS-COORD/12-驱动字段读清单` §8.4（5 笔 include = 71 处引用）与
     * `STFS-COORD/13-v1.23.0内核表增量`。**每个成员对应一组可数引用**，
     * 注释里写明"清哪一组、几处"，删不掉那组就等于没做。 */

    /** ⑩-1 把 30 的**存储配置**装进 40 的挂载上下文（**必须在 `volume_open` 之前**）。
     *  清 `storage.h` 那 12 处（驱动原先手写 `d->mctx.storage.x = …` 共 24 处写）。
     *  `ctx` = 调用方交给 `volume_open` 的 `ctx_storage`（不透明；本层只认首字段是 40 的上下文）。
     *  ⚠️ `st_cfg → stfs_st_context_t` 的展开**与 `journal_attach_storage_ex` 共用同一份**
     *  （装配层唯一实现点）—— 两处各写一份就是第二份映射表。 */
    stfs_status_t (*volume_attach_storage)(void *ctx,
                                           const stfs_kernel_st_config_t *st_cfg);

    /** ⑩-2 句柄槽池的**字节数**（`slots_bytes(0) == 0`；溢出返回 0，不截断）。
     *  清 `meta.h` 的 15 处（`sizeof(stfs_meta_handle_slot_t)` 是硬依赖：驱动要给槽数组分配内存）。
     *  与 `blk_alloc_ctx_bytes` 同型：**尺寸由实现给，调用方只提供内存**。 */
    uint64_t (*slots_bytes)(uint32_t capacity);

    /** ⑩-3 40 的 per-volume 缓冲**尺寸推导**（填 `stfs_volume_meta_mem_t` 的三个字节数）。
     *  清 `meta.h` 的 6 处 `STFS_META_*_BYTES`（两个都是**带参宏** ⇒ 走函数，不进 `consts`）。
     *  `out->struct_size` 必须由调用方填 `sizeof(stfs_kernel_meta_mem_sizes_t)`。 */
    stfs_status_t (*meta_mem_plan)(uint32_t cluster_size,
                                   stfs_kernel_meta_mem_sizes_t *out);

    /** ⑩-4 **真值常量**（15 个，来自 5 个包）。
     *  清 `storage.h`/`meta.h`/`journal.h`/`stfs_block_alloc.h`/`safepath.h` 里
     *  驱动真正用到的那 15 个宏（清单见 `stfs_kernel_consts_t` 的逐字段注释）。
     *  ⚠️ 实现侧**只许引用各包的宏**，不许在装配层写字面量（那是第二份常量；
     *  `05-API装配层/test/test_kernel_types.c` 的 `consts` 用例逐字段核）。 */
    stfs_status_t (*consts)(stfs_kernel_consts_t *out);

    /** ⑩-5 70 的 scratch **公式**：`STFS_BLK_ALLOC_SCRATCH_BYTES(total_clusters)`（2 处）。
     *  为什么是函数而不是 `consts` 的字段：它是**带参宏**（ceil(n/4)），塞进结构
     *  = 在 ABI 里存一个未求值的表达式 ⇒ 把 70 的推导规则抄第二遍。 */
    uint64_t (*blk_alloc_scratch_bytes)(uint64_t total_clusters);

    /** ⑩-6 50 的 scratch **公式**：`STFS_JOURNAL_SCRATCH_BYTES(payload_bytes)`（2 处）。
     *  同上：单一推导点仍在 50 的 `journal.h`。 */
    uint32_t (*journal_scratch_bytes)(uint32_t payload_bytes);

    /** ⑪ 日志重放（**计时面**，清 `journal.h` 的最后一笔 = B5 的最后一笔）。
     *
     *  为什么不是"给个 `replay_ex` 就够了"：驱动要读回 6 个值打诊断，而且
     *  `tree_ok` / `entries_rejected` 是 **fail-closed 判据**（重放不干净不许挂载成功）。
     *  只给函数不给**出参类型**，驱动仍要 include 50 的包根头 ⇒ B5 永远是 1 不是 0。
     *  ⇒ 出参类型是镜像（`stfs_kernel_journal_replay_diag_t`），照抄本表里
     *  `journal_head_prefix` 那条既有做法。
     *
     *  ⚠️ `jctx_mem` 是**不透明**内存（尺寸由 `journal_ctx_bytes` 给）——
     *  驱动对它**零字段读取**（判据：`grep -cE "jctx(->|[.])" == 0`），
     *  这条判据在换成出参结构之后语义不变。
     *  ⚠️ `out->struct_size` 必须由调用方填；不符即 `INVALID_ARG`（不按错的布局写）。
     *  ⚠️ **必须带 `jctx_bytes`**（与 `journal_open_ex` 同形）：那块内存是**调用方**按
     *  `journal_ctx_bytes(cluster_size)` 分配的，只有调用方知道它有多大；本层若自己重算，
     *  就要先知道"这个卷的 cluster_size 是多少"——而那需要另一个入口，且两边一旦不同源
     *  就是"用错尺寸去校验别人的内存"。**尺寸由分配它的人给**，这是本表一贯的口径。 */
    stfs_status_t (*journal_replay)(void *jctx_mem, uint32_t jctx_bytes,
                                    stfs_kernel_journal_replay_diag_t *out);

    /* v1.25.0 · 几何登记（AC-50.11「片内部分坏道只丢该片」的接线口）。
     *
     * 为什么是"不透明 ctx"形态而不是类型化入口：驱动 B5 之后对包内头**零 include**
     * ⇒ 它不认识 `stfs_journal_context_t`，只持有按 `journal_ctx_bytes()` 分配的一块内存。
     * 形态与 `journal_replay` 同源（同样带 `jctx_bytes`，理由也同源：尺寸由分配它的人给）。
     *
     * `zone_count == 0` ⇒ **库按几何给默认片数**（策略收在 50，驱动既不取常数、也不调 30；
     * 几何只有一份，在 ctx 里，由 `journal_open_ex` 回填）。
     * 失败语义：几何压住元数据 / 分区表不可信 ⇒ `INVALID_ARG`，**不许当挂载成功**
     * （带着未登记的区域表跑 = 按区降级能力静默失效）。 */
    stfs_status_t (*journal_region_set_from_geometry_ex)(void *jctx_mem, uint32_t jctx_bytes,
                                                         uint32_t zone_count);

    /* B2b 清单已收齐（§4.2 / §14.4）；v1.21.0 追加 `smart_poll`（裁定 2 的接线口）。
     * v1.23.0 追加 ⑩ 的 6 个（清包内 include 的四组 + 两个公式）。
     * 新增成员前先改清单，别边加边改注释。 */
} STFS_ALIGN8 stfs_kernel_v1_t;

STFS_STATIC_ASSERT(sizeof(stfs_kernel_v1_t) == 328,
                   "stfs_kernel_v1_t 必须为 328 字节（v1.24.0 的 320 + v1.25.0 的 "
                   "journal_region_set_from_geometry_ex）");

/* ==========================================================================
 * 14. 库信息 / 接口表
 * ========================================================================== */

typedef struct stfs_library_info {
    uint32_t    struct_size;
    uint16_t    abi_major;
    uint16_t    abi_minor;
    uint64_t    impl_caps; /* STFS_CAP_* */
    uint32_t    supports_batch;
    uint32_t    supports_safepath;
    const char *api_version;
    const char *vendor;
    const char *build;

    /* --- v1.8.0 尾部追加（MINOR）------------------------------------------------
     * volume_ctx_bytes：`volume_open` 的 `ctx_storage` **至少**要多大（字节）。
     * 为什么必须可查（2026-11-11 实测）：实现侧的卷上下文是 40 的私有类型
     * （`stfs_meta_context_t`，scratch 按簇大小可达数十 KB），而纪律禁止驱动/薄层
     * include 包内头 ⇒ 调用方**无法知道该分配多大**，只能猜或违规包含私有头。
     * 语义：这是**下限**；调用方可以给更大（实现必须忽略多余部分）。
     * 若实现不需要调用方提供上下文（自持内存的实现），本字段为 0。
     */
    uint32_t    volume_ctx_bytes;
    uint32_t    reserved1;
    /** v1.12.0：`aux_ctx_storage` **至少**要多大（字节）。
     *  ⚠️ 这条字段是**被自己的注释抓出来的**：`volume_open_options.aux_ctx_storage` 的注释
     *  写了「尺寸由 library_info.aux_ctx_bytes 给出」，而当时**没有这个字段**（lib-80-90-d0 实测抓出）。
     *  不许 include 包内头的调用方（驱动/薄层）因此无法知道该分配多大 —— 与 v1.8.0 为
     *  `ctx_storage` 补 `volume_ctx_bytes` 的理由逐字相同。
     *  **API 侧不许写死具体数值**（例如 6912）：数值只有该层（80）是事实源。 */
    uint32_t    aux_ctx_bytes;
    uint32_t    reserved2;
} STFS_ALIGN8 stfs_library_info_t;

/**
 * @brief 库接口表。
 *
 * 版本共存策略：入口以**函数指针表**提供，而不是依赖动态链接符号名。
 * 这样 v1 与 v2 可在同一进程共存，也不会占用全局符号命名空间
 * （避免与既有库冲突）。
 *
 * 所有返回 stfs_status_t 的函数，其 out 参数仅在返回 STFS_OK 时有效
 * （除非该函数文档另有说明）。**例外**：stfs_safepath_v1_t.sector_write
 * 的 out 在**任何**返回值下都有效——它的错误路径同样承载事实链。
 */
typedef struct stfs_api_v1 {
    uint32_t struct_size;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t reserved0;

    stfs_status_t (*info)(stfs_library_info_t *out);

    /* --- 卷 ---------------------------------------------------------- */
    stfs_status_t (*volume_open)(const stfs_volume_open_options_t *opts,
                                 stfs_handle_t *out_volume,
                                 stfs_volume_info_t *out_info);
    stfs_status_t (*volume_close)(stfs_handle_t volume);
    stfs_status_t (*volume_query)(stfs_handle_t volume, stfs_volume_info_t *out);
    stfs_status_t (*volume_flush)(stfs_handle_t volume, uint32_t sync);

    /* --- 文件 -------------------------------------------------------- */
    stfs_status_t (*file_open)(stfs_handle_t volume,
                               const stfs_file_open_options_t *opts,
                               stfs_handle_t *out_handle,
                               stfs_file_attrs_t *out_attrs,
                               uint32_t *out_created);
    stfs_status_t (*file_close)(stfs_handle_t handle);
    stfs_status_t (*file_read)(const stfs_read_options_t *opts,
                               stfs_read_result_t *out);
    stfs_status_t (*file_write)(const stfs_write_options_t *opts,
                                stfs_write_result_t *out);
    /** 定位。成功返回新的绝对偏移；失败返回对应 STFS_ERR_* 负值（扩展至 int64）。
     *  whence = STFS_SEEK_DATA_CLUSTER 时 offset 以簇号为单位。 */
    int64_t (*file_seek)(stfs_handle_t handle, int64_t offset, uint32_t whence);
    stfs_status_t (*file_truncate)(stfs_handle_t handle, uint64_t size,
                                   stfs_subject_t *affected,
                                   uint32_t *affected_count);
    stfs_status_t (*file_get_attr)(stfs_handle_t handle, uint32_t bypass_cache,
                                   stfs_file_attrs_t *out);
    stfs_status_t (*file_set_attr)(stfs_handle_t handle,
                                   const stfs_file_attrs_patch_t *patch,
                                   stfs_subject_t *affected,
                                   uint32_t *affected_count);
    /** 设备私有控制通道。out_buf 由调用方提供；out_len 传入容量、返回实际长度。 */
    stfs_status_t (*file_ioctl)(stfs_handle_t handle, uint32_t code,
                                const uint8_t *in_buf, uint32_t in_len,
                                uint8_t *out_buf, uint32_t *out_len);

    /* --- 目录 -------------------------------------------------------- */
    stfs_status_t (*dir_enum)(const stfs_dir_enum_options_t *opts,
                              stfs_dir_enum_result_t *out);
    stfs_status_t (*dir_create)(stfs_handle_t parent, const char *name,
                                uint32_t program_folder_set,
                                uint32_t program_folder,
                                stfs_handle_t *out_handle,
                                stfs_file_attrs_t *out_attrs);
    stfs_status_t (*dir_remove)(stfs_handle_t parent, const char *name,
                                uint32_t recursive, uint32_t mark_only,
                                stfs_subject_t *affected,
                                uint32_t *affected_count);
    stfs_status_t (*dir_rename)(const stfs_rename_options_t *opts,
                                stfs_subject_t *affected,
                                uint32_t *affected_count);
    stfs_status_t (*dir_link)(stfs_handle_t volume, stfs_handle_t target,
                              stfs_handle_t parent, const char *name,
                              uint32_t symbolic);
    stfs_status_t (*dir_set_program_folder)(stfs_handle_t handle,
                                            uint32_t is_program,
                                            uint32_t propagate,
                                            stfs_subject_t *affected,
                                            uint32_t *affected_count);

    /* --- 事务 / 持久化 ----------------------------------------------- */
    stfs_status_t (*txn_begin)(stfs_handle_t volume, uint32_t scope,
                               uint64_t max_bytes, stfs_txn_id_t *out_txn);
    stfs_status_t (*txn_commit)(stfs_txn_id_t txn, uint32_t sync,
                                stfs_seq_t *out_commit_seq,
                                stfs_subject_t *affected,
                                uint32_t *affected_count);
    stfs_status_t (*txn_abort)(stfs_txn_id_t txn);
    stfs_status_t (*checkpoint)(stfs_handle_t volume,
                                const stfs_checkpoint_options_t *opts,
                                stfs_progress_t *out);

    /* --- 快照 / 子卷 ------------------------------------------------- */
    stfs_status_t (*snapshot_create)(stfs_handle_t volume, const char *name,
                                     stfs_subvol_id_t subvol, uint32_t writable,
                                     stfs_snapshot_id_t parent,
                                     stfs_snapshot_id_t *out_id);
    stfs_status_t (*snapshot_destroy)(stfs_handle_t volume,
                                      stfs_snapshot_id_t id);
    stfs_status_t (*snapshot_list)(stfs_handle_t volume,
                                   stfs_snapshot_id_t *ids, uint32_t *count);
    stfs_status_t (*snapshot_clone)(stfs_handle_t volume,
                                    stfs_snapshot_id_t source,
                                    const char *target_subvol, uint32_t mode,
                                    stfs_progress_t *out);
    stfs_status_t (*subvol_create)(stfs_handle_t volume, const char *name,
                                   stfs_subvol_id_t parent,
                                   stfs_subvol_id_t *out_id);
    stfs_status_t (*subvol_destroy)(stfs_handle_t volume, stfs_subvol_id_t id);
    stfs_status_t (*subvol_list)(stfs_handle_t volume, stfs_subvol_id_t *ids,
                                 uint32_t *count);

    /* --- 维护 -------------------------------------------------------- */
    stfs_status_t (*fs_check)(stfs_handle_t volume,
                              const stfs_fscheck_options_t *opts,
                              stfs_progress_t *out);
    stfs_status_t (*defrag)(stfs_handle_t volume,
                            const stfs_defrag_options_t *opts,
                            stfs_progress_t *out);
    stfs_status_t (*compact)(stfs_handle_t volume,
                             const stfs_reclaim_options_t *opts,
                             stfs_progress_t *out);
    stfs_status_t (*reclaim)(stfs_handle_t volume,
                             const stfs_reclaim_options_t *opts,
                             stfs_progress_t *out);
    stfs_status_t (*event_drain)(stfs_handle_t volume,
                                 const stfs_event_drain_options_t *opts,
                                 stfs_event_drain_result_t *out);
    stfs_status_t (*event_ack)(stfs_handle_t volume, const stfs_seq_t *seqs,
                               uint32_t count);
    stfs_status_t (*bad_sector_report)(stfs_handle_t volume, uint64_t lba,
                                       uint32_t count, uint32_t action);
    stfs_status_t (*device_health)(stfs_handle_t volume,
                                   stfs_device_health_t *out);
    stfs_status_t (*progress_query)(stfs_handle_t volume, uint32_t opcode,
                                    stfs_progress_t *out);

    /* --- 责任主体 ---------------------------------------------------- */
    stfs_status_t (*subject_query)(stfs_handle_t volume,
                                   const stfs_subject_t *subject,
                                   stfs_subject_query_result_t *out);
    stfs_status_t (*subject_gen_map)(stfs_handle_t volume, stfs_seq_t since_seq,
                                     stfs_subject_map_t *maps, uint32_t *count);
    stfs_status_t (*subject_invalidate)(
        stfs_handle_t volume,
        const stfs_subject_invalidate_options_t *opts);
    stfs_status_t (*subject_freeze)(stfs_handle_t volume,
                                    const stfs_subject_t *subject);
    stfs_status_t (*subject_handover)(stfs_handle_t volume,
                                      const stfs_subject_t *subject,
                                      const stfs_subject_t *target);

    /* --- 窗口 -------------------------------------------------------- */
    stfs_status_t (*window_begin)(stfs_handle_t volume,
                                  const stfs_window_options_t *opts,
                                  uint64_t *out_window_id);
    stfs_status_t (*window_commit)(stfs_handle_t volume, uint64_t window_id,
                                   stfs_window_result_t *out);
    /** 查询**当前已开窗口**的只读状态（v1.8.0 定死语义，此前只有 begin/commit 有定义）。
     *  有开窗：OK，out->window_id = 当前窗口，计数为**此刻累计**；
     *          out->mutated_subjects 由调用方给缓冲，容量不足 ⇒ STFS_ERR_BUFFER_TOO_SMALL（不截断）。
     *  无开窗：STFS_ERR_NOT_FOUND（**不是** OK+0 —— 否则"空窗口"与"没窗口"不可区分）。 */
    stfs_status_t (*window_status)(stfs_handle_t volume,
                                   stfs_window_result_t *out);

    /* --- 引导 -------------------------------------------------------- */
    stfs_status_t (*boot_table_read)(stfs_handle_t volume,
                                     stfs_safe_boot_table_result_t *out);
    stfs_status_t (*boot_handover)(stfs_handle_t volume,
                                   const stfs_boot_handover_options_t *opts,
                                   stfs_boot_handover_result_t *out);
    stfs_status_t (*boot_stage)(stfs_handle_t volume, uint32_t *out_stage);

    /* --- 数据面 ------------------------------------------------------ */
    stfs_status_t (*batch_open)(stfs_handle_t volume, uint32_t capacity,
                                uint32_t slot_size, uint32_t may_block,
                                void **out_mapping,
                                stfs_ring_header_t **out_header);

    /* --- 安全路径 ---------------------------------------------------- */
    stfs_status_t (*safepath)(stfs_safepath_v1_t *out);

    /* --- v1.2.0 尾部追加（MINOR）--------------------------------------
     * ⚠️ **必须追加在表尾**，不能插进上面的"卷"分组：函数表成员一旦插到中间，
     * 其后所有成员的偏移都会变 —— 那是**布局变更（MAJOR）**，会把既有的
     * 编译期副本全部打断。`struct_size` 机制保证只看自己那份 minor 的旧调用方
     * 不受影响。 */
    /** 卷格式化（`STFS_OP_VOLUME_FORMAT`）。**不属 L4 安全路径**，见选项结构说明。 */
    stfs_status_t (*volume_format)(const stfs_volume_format_options_t *opts,
                                   stfs_volume_format_result_t *out);

    /* --- v1.3.0 尾部追加（MINOR）：**带卷**的事务形态 ----------------------------
     * ⚠️ 同前：必须追加在表尾。`txn_commit`/`txn_abort` 只给 `txn`，而实现侧需要卷才能
     * 定位事务（事务表在卷的上下文里）⇒ 追加 `_ex` 形态；旧形态**保留不动**。
     *
     * v1.8.0 起**取消「延后」**（设计裁定：全量整库，不做延后/排除）：旧形态语义定死为
     * "**卷由 txn 句柄隐含**"——实现必须能由 txn 反查其所属卷（txn id 在进程内唯一）。
     * 反查失败 ⇒ `STFS_ERR_INVALID_HANDLE`（不得猜成"当前唯一打开卷"）。
     * 有卷句柄的调用方应优先用 `_ex` 形态。 */
    stfs_status_t (*txn_commit_ex)(stfs_handle_t volume, stfs_txn_id_t txn, uint32_t sync,
                                   stfs_seq_t *out_commit_seq, stfs_subject_t *affected,
                                   uint32_t *affected_count);
    stfs_status_t (*txn_abort_ex)(stfs_handle_t volume, stfs_txn_id_t txn);

    /* --- v1.8.0 尾部追加（MINOR）：**实现有、契约没有**的两个面 -------------------
     * ⚠️ 同前：只能追加在表尾。 */
    /** TRIM/discard（`STFS_OP_DISCARD`）。**不属 L4**（需要设备能力协商）。
     *  设备不支持时返回 STFS_OK 且 `unsupported = 1`——**不静默成功**。 */
    stfs_status_t (*discard)(stfs_handle_t volume,
                             const stfs_discard_options_t *opts,
                             stfs_discard_result_t *out);
    /** 空闲空间枚举（`STFS_OP_ALLOC_WALK`）。**这是"分配器是空闲空间唯一权威"的
     *  唯一对外证明面**：只经 API 的宿主（Linux 薄层 / B0）靠它做 alloc-truth 核对。
     *  游标式分页、零动态分配；`next_cursor == 0` 表示走完。
     *
     *  **三条契约（v1.9.1 写明，实现侧已按此落地）**：
     *   ① **回调/页边界被拒的那一条不计入本页**，续扫时实现**必须重发**它；
     *      调用方不得把被拒条目记进页（否则"重发"与"已计入"同时发生 ⇒ 重复）。
     *   ② `max_entries` 的粒度是**项**（一个主体行可带 N 段 extent）⇒ 实现**可超发**，
     *      调用方按 `out->entry_count` 自行截断。
     *   ③ 续扫代价上界 = **最多重走一个冻结视图的 extent 数**（不是 O(N²)）。
     *
     *  **消费侧纪律**：`out->incomplete != 0` ⇒ **不得**据此 seal / defrag / 回收（只可读）。 */
    stfs_status_t (*alloc_walk)(stfs_handle_t volume,
                                const stfs_alloc_walk_options_t *opts,
                                stfs_alloc_walk_result_t *out);

    /* --- v1.9.0 尾部追加（MINOR）：**六族补全** ---------------------------------
     * ⚠️ 同前：只能追加在表尾。
     * 这六族原先是"能力位预留 + API 未定义"；设计裁定（2026-11-11）全量整库后，
     * 全部给出完整契约（语义照平台惯例，不发明新轮子）。 */
    /* ① ADS */
    stfs_status_t (*stream_enum)(stfs_handle_t volume,
                                 const stfs_stream_enum_options_t *opts,
                                 stfs_stream_enum_result_t *out);
    stfs_status_t (*stream_remove)(stfs_handle_t volume, stfs_handle_t file,
                                   const char *stream_name, uint32_t name_bytes);
    /* ② 稀疏：extent 分布的**唯一**观察面 */
    stfs_status_t (*extent_query)(stfs_handle_t volume,
                                  const stfs_extent_query_options_t *opts,
                                  stfs_extent_query_result_t *out);
    /* ③ 配额 */
    stfs_status_t (*quota_get)(stfs_handle_t volume, const stfs_subject_t *subject,
                               stfs_quota_t *out);
    stfs_status_t (*quota_set)(stfs_handle_t volume, const stfs_quota_t *quota);
    /* ④ send / recv */
    stfs_status_t (*send_begin)(stfs_handle_t volume,
                                const stfs_send_options_t *opts,
                                stfs_handle_t *out_stream);
    stfs_status_t (*send_read)(stfs_handle_t stream, stfs_send_chunk_t *chunk);
    stfs_status_t (*send_end)(stfs_handle_t stream);
    stfs_status_t (*recv_stream)(stfs_handle_t volume,
                                 const stfs_recv_options_t *opts,
                                 const void *stream_bytes, uint64_t byte_count,
                                 stfs_recv_result_t *out);
    /* ⑤ 字节范围锁 */
    stfs_status_t (*file_lock)(stfs_handle_t volume, const stfs_lock_range_t *lock);
    stfs_status_t (*file_unlock)(stfs_handle_t volume, const stfs_lock_range_t *lock);
    /* ⑥ SSD 语义化放置（**不含**混合加速） */
    stfs_status_t (*place_hint)(stfs_handle_t volume, const stfs_place_hint_t *hint);

    /* --- v1.10.0 尾部追加（MINOR）------------------------------------------------
     * ⚠️ 同前：只能追加在表尾。 */
    /** 带出参的 flush（R15）。老 `volume_flush` 保留不动（只增不减）。
     *  驱动用它取 `shards_written`/`device_barrier` —— R-16「先数据、后提交点」的现场证据。 */
    stfs_status_t (*flush_ex)(stfs_handle_t volume, uint32_t sync,
                              stfs_flush_result_t *out);
    /** 按**主体**删除（R13）。为什么不按名字：task-26 的缺陷正是「用 FCB 自含旧名直接删，
     *  别的句柄改名后又新建同名文件时会删错对象」。`flags` 保留，必须传 0。 */
    stfs_status_t (*dir_remove_subject)(stfs_handle_t volume,
                                        const stfs_subject_t *subject,
                                        uint32_t flags);
    /** 轻量卷识别（`STFS_OP_VOLUME_IDENTIFY`）：只读设备身份，**不建卷上下文**。
     *  `device_desc` 为调用方构造的设备描述符（与 format 的 device_desc 同源）。 */
    stfs_status_t (*volume_identify)(const void *device_desc, uint32_t device_desc_size,
                                     uint32_t timeout_ms, stfs_volume_identity_t *out);
    /** 关闭目录句柄（对称 `file_close`）。只释放槽，**不改盘**；
     *  对文件槽/卷句柄 ⇒ `STFS_ERR_INVALID_HANDLE`（不静默接受）。 */
    stfs_status_t (*dir_close)(stfs_handle_t volume, stfs_handle_t dir);
    /** 按 `file_id` 取属性（不开句柄、零写）。`file_id == 0` ⇒ 根目录属性。 */
    stfs_status_t (*file_query)(stfs_handle_t volume, stfs_file_id_t file_id,
                                stfs_file_attrs_t *out);
    /** 取内核专用子表（v1.13.0，与 `safepath()` 同形）。**只有内核/薄层宿主用**；
     *  用户态消费者不需要它。表本身的成员按 §4.2 分批追加。 */
    stfs_status_t (*kernel)(stfs_kernel_v1_t *out);
} STFS_ALIGN8 stfs_api_v1_t;

/* ==========================================================================
 * 15. 库入口
 * ========================================================================== */

/**
 * @brief 取得接口表。
 *
 * 当 (major, minor) 不受支持时返回 STFS_ERR_ABI_MISMATCH 并**保持 *out 不变**。
 *
 * ⚠️ **v1.8.0 起：minor 必须精确匹配**（不再接受"更小的 minor"）。
 *
 * 为什么（v1.5.0 留下的真实隐患）：v1.5.0 把 `stfs_cluster_t` 由 u32 宽化为 u64，并
 * **调整了 `stfs_safe_ledger_result_t` 的字段次序**——那是**非加性**布局变更，
 * 但 ABI 只走了 MINOR（1.4 → 1.5）。旧规则"接受更小的 minor"会让 1.4 调用方被 1.5+
 * 实现**静默接受**，随后按旧布局读写 → 读到错位的簇号/尺寸。`struct_size` 机制
 * 只在"尾部追加"时保护，**保护不了字段次序变化**。
 * ⇒ 唯一 fail-closed 的规则：**major 相同且 minor 相同才给表**；不同即 ABI_MISMATCH。
 * 需要跨 minor 兼容时，走"双表共存"（v2 表 + v1 表），不是靠接受旧 minor。
 */
STFS_EXTERN_C STFS_EXPORT stfs_status_t
stfs_query_interface(uint16_t major, uint16_t minor, const stfs_api_v1_t **out);

/** @brief 取得实现信息（不依赖任何卷句柄，可在挂载前调用）。 */
STFS_EXTERN_C STFS_EXPORT stfs_status_t
stfs_library_info(stfs_library_info_t *out);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* STFS_H */
