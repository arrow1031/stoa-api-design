/**
 * StFS — 文件系统对外 API 类型声明
 * ============================================================================
 *
 * 本文件描述 StFS 的对外 API：L2 契约层（卷 / 文件 / 目录 / 事务 / 快照 /
 * 子卷 / 维护 / 责任主体 / 窗口 / 引导）、L3 数据面（ring + 批量提交）、
 * L4 安全路径（零分配受限子集）。
 *
 * 它与 `stfs.h` 一一对应：同一常量值、同一结构体布局、同一语义。
 * 二者若出现任何不一致，以 `stfs.h` 为准（它是 C ABI 的单一事实源）。
 *
 * 形态说明
 * ---------------------------------------------------------------------------
 * 本文件对应**绑定层模块**（N-API / WASM / 原生 addon），因此枚举与常量
 * 都在运行时可取（用 `enum` 而非 `const enum`，用 `const` 而非纯类型），
 * 这样绑定层可以真实导出它们，且避免 `isolatedModules` 下的 const enum 陷阱。
 *
 * 冲突规避
 * ---------------------------------------------------------------------------
 * 所有公开符号统一使用 `Stfs` 前缀（类型）与 `STFS_` 前缀（常量）。
 * 本文件**不**声明、也不扩展以下既有名称，故不与之冲突：
 *   - DOM / WHATWG：FileSystemHandle / FileSystemDirectoryHandle /
 *     FileSystemFileHandle / File / Blob / URL / Path
 *   - Node core：fs / path / Stats / Dirent / Buffer / FileHandle / Dir
 *   - TypeScript lib：Path / File
 *   注意：`Access`（DOM 全局）与 `Share` 在本命名空间内同名出现，
 *   因处于命名空间作用域内，不构成全局冲突；从模块导入时应加 `Stfs.` 限定。
 *
 * 分层对应（边界分离且可对应，类似 OSI 与 TCP 的关系）
 * ---------------------------------------------------------------------------
 *   L0 介质层   扇区读写 + CRC32C（无策略、无分配）
 *   L1 原语层   总账解析、引导文件表解析、日志区寻址、簇 IO
 *   L2 契约层   卷 / 文件 / 目录 / 事务 / 快照 / 维护（本文件主体）
 *   L3 数据面   共享内存 ring + 批量提交（热路径）
 *   L4 安全路径 L0+L1 的受限子集
 *
 *   层是分离的（不共享实现），但层间语义**对应**（共享对同一份数据的解释）：
 *   L4 写入的数据 L2 必须能正确读取，反之亦然。**无对应**的操作
 *   （快照 / 去重 / 压缩 / RAID / 跨文件区分发 / 块级整理）在文档中显式
 *   标注为"不属 L4 域"，因为它们需要策略或需要分配。
 *
 * 单位约定
 * ---------------------------------------------------------------------------
 *   路径：UTF-8 字节串，长度显式，**非** NUL 终止。
 *         为与 NTFS 完全兼容需支持 WTF-8（含未配对代理对）。
 *   时间：纳秒（bigint，Unix epoch）。
 *   容量：字节（bigint）。
 *   偏移：簇号（number，u32）；区间为半开 [start, start + count)。
 *   比例：万分比整数（0..10000），避免浮点。
 *
 * 整数宽度约定（v1.0.1 明确）
 * ---------------------------------------------------------------------------
 *   C 侧 uint64/int64 在 TS 侧的表示分三类，理由如下：
 *   1. **bigint** —— 字节偏移/长度、LBA、时间戳、容量、以及本体为 uint64
 *      的标识（`Subject.a/b`、`SubjectMap.cursor`、`session_id`、`Slot.index`）。
 *      这些值可能超过 2^53，用 number 会**静默截断**。
 *   2. **number 承载位域** —— 能力位/属性位/特性位/挂载标志/访问/共享/文件标志。
 *      当前所有位族的最高位 ≤ 23（C 侧已用静态断言锁定 ≤ 31），
 *      因此 JS 的 32 位位运算可用。**若将来有 bit ≥ 32，绑定层必须改用 bigint**。
 *   3. **number 承载有界计数** —— 事件积压量、条目数、预算、窗口 ID 等；
 *      实现须保证其值 < 2^53（这些量受磁盘容量或内存约束，留有极大余量）。
 *
 * @version 1.0.1
 * @see API-设计文档.md
 * @see 兼容层适配报告.md
 */

declare namespace Stfs {
  // ==========================================================================
  // 0. 版本与魔数
  // ==========================================================================

  /** ABI 主版本。不兼容变更时递增。 */
  const STFS_ABI_MAJOR: 1;
  /** ABI 次版本。向后兼容的追加变更时递增。 */
  const STFS_ABI_MINOR: 21;
  /** API 版本字符串。 */
  const STFS_API_VERSION: "1.21.1";

  /** 契约层请求/响应外壳魔数。ASCII "STFSENV1" 小端读作 u64 = 0x31564E4553465453。 */
  const STFS_ENVELOPE_MAGIC: 3555115015512413267n;
  /** 数据面 ring 头部魔数。ASCII "STFSBUF1" 小端读作 u64 = 0x3146554253465453。 */
  const STFS_RING_MAGIC: 3550619099581535315n;
  /** 可引导卷引导文件表魔数。ASCII "STFSBTB1" 小端读作 u64 = 0x3142544253465453。 */
  const STFS_BOOT_TABLE_MAGIC: 3549492100163064915n;
  /** 主总账魔数。ASCII "STFSLDG1" 小端读作 u64 = 0x3147444C53465453（盘上布局由开发包 20 定义）。 */
  const STFS_LEDGER_MAGIC: 3550881925810246739n;

  /** ── 磁盘格式版本族（v1.2.0 上收）──
   *  原先在四个包里各定义一份、各起一个名；对外消费者必须能一次问全"这卷是哪一版"。
   *  值由各层拥有、可各自独立演进；0 一律非法（0 = 未格式化/损坏）。 */
  const STFS_FORMAT_VERSION_DISK: 1;
  const STFS_FORMAT_VERSION_STORAGE: 1;
  const STFS_FORMAT_VERSION_META: 1;
  const STFS_FORMAT_VERSION_JOURNAL: 1;

  /** 格式化标志位（STFS_FORMAT_*）；位族最高位 ≤ 31。 */
  const STFS_FORMAT_ZERO_METADATA: 1;
  const STFS_FORMAT_VERIFY: 2;

  /** 单个 ring 槽位大小（字节）。槽位按此对齐。 */
  const STFS_RING_SLOT_SIZE: 4096;
  /** ring 槽位头部大小（字节）；头部 + 载荷 = 一个槽位。 */
  const STFS_RING_SLOT_HEADER_SIZE: 128;
  /** ring 槽位载荷上限（字节）；4096 - 128。 */
  const STFS_RING_PAYLOAD_MAX: 3968;

  // ==========================================================================
  // 1. 安全路径规范常量（L4）
  //    这些数字是**契约**，不是实现细节，必须可被机械核对。
  // ==========================================================================

  /** 安全路径单次 I/O 硬性超时（毫秒）。超时即返回错误（见两段式重试模型）。 */
  const STFS_SAFEPATH_IO_TIMEOUT_MS: 100;
  /** 安全路径最大下探深度。注意：这是**调用/结构深度**，不是数据分层数。 */
  const STFS_SAFEPATH_MAX_DEPTH: 16;
  /** 安全路径事件记录定长大小（字节）。追加以定长记录为单位。
   *  注意：入参结构 SafeEventAppendOptions（72B）大于此值——occurred_ns 不落盘、
   *  length 落盘为 uint32，映射契约见 SafePath.event_append。 */
  const STFS_SAFEPATH_EVENT_SIZE: 64;

  const STFS_PATH_MAX_BYTES: 32768;
  const STFS_NAME_MAX_BYTES: 255;

  /** MBR 分区类型字节（0x7F；0x8E 是 Linux LVM，不可用。见 API-设计文档 §16）。 */
  const STFS_MBR_TYPE_BYTE: 127;
  /** GPT 分区类型 GUID（随机 v4；不可用 Microsoft 基本数据 GUID）。 */
  const STFS_GPT_TYPE_GUID: "13073c46-c0da-4696-817f-6d12902515e3";

  // ==========================================================================
  // 2. 实体标识与世代
  //    使用 branded number 便于在 TS 层区分语义；与 C 侧 uint64_t 一一对应。
  // ==========================================================================

  /** 单调递增提交序号。0 表示"无"。对应 C: uint64_t。 */
  type Seq = number & { readonly __brand_seq?: void };
  /** 责任主体世代号。0 为非法值。对应 C: uint64_t。 */
  type Gen = number & { readonly __brand_gen?: void };
  /** 卷内文件 ID。跨重挂载/重启稳定。对应 C: uint64_t。 */
  type FileId = number & { readonly __brand_file?: void };
  /** 卷内文件夹 ID（对应一个文件夹日志区）。 */
  type FolderId = number & { readonly __brand_folder?: void };
  /** 事务 ID。0 表示自动分配。 */
  type TxnId = number & { readonly __brand_txn?: void };
  /** 快照 ID。 */
  type SnapshotId = number & { readonly __brand_snap?: void };
  /** 子卷 ID。 */
  type SubvolId = number & { readonly __brand_subvol?: void };
  /** 不透明句柄。0 为无效句柄。 */
  type Handle = number & { readonly __brand_handle?: void };

  /** 卷内规范化路径：以 '/' 起始，无 "." / ".." / 空段，无尾部 '/'。 */
  type NormalizedPath = string & { readonly __brand_path?: void };
  /** 单个路径分量（不含 '/' 与 NUL）。 */
  type PathComponent = string & { readonly __brand_component?: void };

  /** 无效句柄（值为 0）。 */
  const STFS_HANDLE_INVALID: Handle;
/** 「没有簇 / 未知位置」的哨兵（v1.10.0）。⚠️ 簇 0 是**合法**簇号，绝不可再拿 0 表示「无对象」。 */
const STFS_CLUSTER_NONE: bigint;
  /** 自动分配事务 ID（值为 0）。 */
  const STFS_TXN_AUTO: TxnId;

  /** 卷内保留名：不得用作普通文件/目录名，避免与元数据及宿主保留名冲突。 */
  const STFS_RESERVED_NAMES: readonly string[];

  /**
   * 最小责任主体标识。对应 C 侧 `stfs_subject_t`（**40 字节_Alignof 8**，
   * 已由编译期静态断言锁定）。
   *
   * 这是缓存一致性的**唯一**权威粒度：任何缓存条目的有效性只由
   * (kind, a, b) + gen 决定，**不由卷级或全局事务号决定**。
   * 因此一次变更只会失效它实际触及的主体，不会引发失效风暴。
   */
  interface Subject {
    kind: SubjectKind;
    /** kind 相关（v1 权威表，与《10-公共约定》§6 一致）：
     *  FILE=FileId；FOLDER_LOG=FolderId；PARENT_LOG_ENTRY=FolderId；
     *  EXTENT=起始簇；BAD_SECTOR_SHARD=分片号；CROSSFILE_ENTRY=条目序号；
     *  DEFERRED_EVENT=受影响位置（v1：LBA）。 */
    a: bigint;
    /** b 的语义随 kind：EXTENT=簇数；PARENT_LOG_ENTRY=条目下标；
     *  DEFERRED_EVENT=受影响扇数（v1）；其余 kind 为 0。 */
    b: bigint;
    /** 该主体当前世代。校验缓存时比较此值，不等即失效。 */
    gen: Gen;
  }

  enum SubjectKind {
    /** 卷级：仅用于挂载/卸载等整卷结构变更。**不可**用于常规变更。 */
    Volume = 0,
    /** 文件：元数据、inode、簇映射。 */
    File = 1,
    /** 文件夹日志区：目录列表、子文件夹偏移。 */
    FolderLog = 2,
    /** 父日志条目：类型标记（普通/程序）。 */
    ParentLogEntry = 3,
    /** extent：块空闲池归属、预留量。 */
    Extent = 4,
    /** 坏道位图分片。 */
    BadSectorShard = 5,
    /** 跨文件区条目。 */
    CrossFileEntry = 6,
    /** 延后完成事件队列中的条目。 */
    DeferredEvent = 7,
  }

  /**
   * 主体生命周期（升降层专用）。
   *
   * 冻结语义：进入 Frozen 后**不再接受任何新增**，新写入必须返回
   * `Err.SubjectFrozen`，**不得静默接受**——否则会出现两个都"看起来
   * 有效"的主体，这是最坏情况。
   */
  enum SubjectState {
    /** 正常：可读写，缓存可直接信任。 */
    Active = 0,
    /** 已冻结待转换：拒绝新写入；缓存按 SubjectMap 转换或丢弃。 */
    Frozen = 1,
    /** 转换中：可在预算内增量转换，**可中断续作**。 */
    Converting = 2,
    /** 已失效：不可再用，必须整体丢弃。 */
    Dead = 3,
  }

  /** 冻结主体的世代映射项：把旧缓存条目一次性转换到新身份。 */
  interface SubjectMap {
    old: Subject;
    /** 新身份。a/b 为 0 且 gen 为 0 表示无法转换，只能整体丢弃。 */
    next: Subject;
    state: SubjectState;
    /** 转换断点（实现私有语义）。支持中断后从断点续作，不要求从头来。 */
    cursor: bigint;
  }

  // ==========================================================================
  // 3. 错误码
  //    负值域，便于 C 侧 `if (rc < 0)` 判定，且不与 errno 正数混用。
  // ==========================================================================

  enum Err {
    Ok = 0,

    // --- 通用 / 生命周期 ---
    NotReady = -1,
    Busy = -2,
    Timeout = -3,
    NotSupported = -4,
    VersionMismatch = -5,
    Corrupt = -6,
    NotMounted = -7,
    AlreadyMounted = -8,

    // --- 版本协商 ---
    AbiMismatch = -10,
    StructSizeInvalid = -11,

    // --- 入参 ---
    InvalidArg = -20,
    InvalidPath = -21,
    InvalidEnvelope = -22,
    InvalidHandle = -23,
    BufferTooSmall = -24,
    PathTooLong = -25,
    NameInvalid = -26,
    AlignInvalid = -27,

    // --- 路径 / 命名语义 ---
    NotFound = -40,
    AlreadyExists = -41,
    NotDir = -42,
    IsDir = -43,
    DirNotEmpty = -44,
    NameConflict = -45,
    IsContained = -46,
    CrossVolume = -47,

    // --- 权限 / 状态 ---
    AccessDenied = -60,
    ReadOnly = -61,
    NotBootVolume = -62,
    SubjectFrozen = -63,

    // --- 空间 ---
    NoSpace = -70,
    QuotaExceeded = -71,
    EmergencyReserveConsumed = -72,

    // --- 事务 ---
    TxnAborted = -80,
    TxnConflict = -81,
    TxnTooLarge = -82,

    // --- 日志 / 跨文件区 ---
    JournalFull = -90,
    CrossFileRegionFull = -91,
    DistributionPending = -92,

    // --- 恢复 / 降级链 ---
    LedgerPrimaryCorrupt = -100,
    LedgerSecondaryCorrupt = -101,
    RecoveryRequired = -102,

    // --- 责任主体（缓存一致性） ---
    SubjectStale = -110,
    SubjectUnknown = -111,

    // --- 安全 / 完整性（严重） ---
    /** 数据已写入但完整性不确定。**终局，不可重试**。 */
    IntegrityUncertain = -120,
    DeviceWriteProtected = -121,

    // --- 安全路径专属 ---
    /**
     * 写已成功（经一次快速最小重试），补充工作已登记为高优先事件。
     * 虽为负值但**不是失败，更不是重发信号**：调用方**禁止**重发同一写请求
     * （重发会造成双写）；应当做的是排空高优先事件并确认补充完成。
     * 明细见 SafeIoResult 与 SafePath.sector_write 的返回值表。
     */
    SafePathQuickRetryDone = -130,
    /** 事件区（含借用紧急空间）已满，无法登记延后完成事件。终局。 */
    SafePathEventLogExhausted = -131,
    /** 深度超限（调用/结构深度，上限 STFS_SAFEPATH_MAX_DEPTH）。 */
    SafePathDepthExceeded = -132,
    /** 该操作不属 L4 域（需要策略或分配）。 */
    SafePathForbidden = -133,
    /**
     * 追加失败：**数据已写入，但完整性不确定**。终局。
     *
     * 这是三种结果里最需要被区分的一类：
     *   - 数据未写入            → 可重试
     *   - 数据可能写了一半      → 靠 CRC32C 识别并丢弃
     *   - 数据已写入、完整性不确定 → **不可重试**（重试会制造第二次不确定），
     *                              必须靠 CRC32C 事后核验 + 降级链处置
     * 它正是"主总账校验和不过 → 走副总账"这条路径的具体成因。
     */
    SafePathAppendUncertain = -134,
    /** v1.20.0：该卷的写租约已被别的实例持有（盘上 owner 租约 CAS 失败）。
     *  与 `AlreadyMounted` 分开：后者是"本实例已挂载"（幂等/报错即可），
     *  前者是"别人在写"（应提示或降级只读）—— 混用会让上层做出相反的动作。 */
    VolumeLeased = -135,
  }

  // ==========================================================================
  // 4. 能力与特性位
  //    全部使用位域；**未知位必须被忽略**，这是向前兼容的基础。
  // ==========================================================================

  /** 实现的编译期能力：此二进制是否具备该功能。 */
  enum ImplCap {
    None = 0,
    Snapshots = 1 << 0,
    Subvolumes = 1 << 1,
    Compression = 1 << 2,
    Encryption = 1 << 3,
    Dedup = 1 << 4,
    Raid = 1 << 5,
    NandCache = 1 << 6,
    RaidParity = 1 << 7,
    /** 实现具备引导能力（**实现属性**，不等于卷可引导）。 */
    Boot = 1 << 8,
    SafePath = 1 << 9,
    SsdSemanticPlacement = 1 << 10,
    DeviceHealthMonitor = 1 << 11,
    BadSectorBitmap = 1 << 12,
    CrossFileRegion = 1 << 13,
    ProgramFolders = 1 << 14,
    DeferredEventLog = 1 << 15,
    SnapshotClone = 1 << 16,
    SendRecv = 1 << 17,
    Quota = 1 << 18,
    CifsSemantics = 1 << 19,
    PosixSemantics = 1 << 20,
    CaseInsensitive = 1 << 21,
    CasePreserving = 1 << 22,
    IntegrityChecksums = 1 << 23,
    /** v1.8.0：实现支持 TRIM/discard（设备能力，不是卷属性）。 */
    Discard = 1 << 24,
    /** v1.9.0：备用数据流（NTFS ADS 同构面）。 */
    Ads = 1 << 25,
    /** v1.9.0：稀疏文件（空洞不占簇且分布对外可观察）。 */
    SparseFiles = 1 << 26,
  }

  /**
   * 卷属性：挂载时**探测**得出，不是声明。
   *
   * 关键区分（混淆二者是这类设计最常见的兼容性事故来源）：
   *   - `ImplCap.Boot`    = "此实现具备引导能力"（实现属性）
   *   - `VolAttr.Bootable` = "此卷可引导"（卷属性，探测得出）
   */
  enum VolAttr {
    None = 0,
    /** 卷上引导文件表有效，可被 EFI 驱动直接加载。 */
    Bootable = 1 << 0,
    HasSecondaryLedger = 1 << 1,
    HasFragmentBackup = 1 << 2,
    HasCrossFileRegion = 1 << 3,
    HasNandCache = 1 << 4,
    HasJournalLayers = 1 << 5,
    HasProgramFolders = 1 << 6,
    HasSnapshots = 1 << 7,
    HasBadSectorBitmap = 1 << 8,
    /** 已从紧急保留中借出空间。 */
    EmergencyReserveBorrowed = 1 << 9,
    DirtyFromCrash = 1 << 10,
    ReadOnlyMounted = 1 << 11,
  }

  /** 可设定的卷特性（挂载后可修改的子集）。 */
  enum VolFeature {
    None = 0,
    Compression = 1 << 0,
    Dedup = 1 << 1,
    Encryption = 1 << 2,
    SsdSemanticPlacement = 1 << 3,
    ProgramFolderAutoDetect = 1 << 4,
    NandCache = 1 << 5,
    AutoDefrag = 1 << 6,
    AutoReserveReclaim = 1 << 7,
    CaseInsensitive = 1 << 8,
  }

  enum MountFlag {
    None = 0,
    ReadOnly = 1 << 0,
    NoRepair = 1 << 1,
    Synchronous = 1 << 2,
    SkipRecovery = 1 << 3,
    NoCache = 1 << 4,
    AllowDowngradeToSecondary = 1 << 5,
    CaseInsensitive = 1 << 6,
    MountAsBootVolume = 1 << 7,
  }

  // ==========================================================================
  // 5. 契约层请求 / 响应外壳（跨进程，需要序列化）
  //
  //    统一外壳的意义：所有操作走同一条纪律，热路径只是"零拷贝 + 批量化"
  //    的同一语义的加速形态，而不是另一套接口——这使新增操作不破坏旧实现。
  // ==========================================================================

  /** 操作码。高 8 位为平面号，便于按平面分发与版本化。 */
  enum Opcode {
    None = 0,

    // 平面 0x01：生命周期
    VolumeOpen = 0x0101,
    VolumeClose = 0x0102,
    VolumeQuery = 0x0103,
    VolumeFlush = 0x0104,
    /** v1.2.0 追加：卷格式化（原先 58 个操作码里没有任何创建/格式化操作）。 */
    VolumeFormat = 0x0105,
    /** v1.10.0：轻量卷识别（不建上下文、不分配、不取句柄）。 */
    VolumeIdentify = 0x0106,

    // 平面 0x02：文件数据
    FileOpen = 0x0201,
    FileClose = 0x0202,
    FileRead = 0x0203,
    FileWrite = 0x0204,
    FileSeek = 0x0205,
    FileTruncate = 0x0206,
    FileGetAttr = 0x0207,
    FileSetAttr = 0x0208,
    FileIoctl = 0x0209,
    /** v1.9.0：ADS 枚举 / 删除、extent 枚举、字节范围锁。 */
    FileStreamEnum = 0x020a,
    FileStreamRemove = 0x020b,
    FileExtentQuery = 0x020c,
    FileLock = 0x020d,
    FileUnlock = 0x020e,

    // 平面 0x03：目录
    DirEnum = 0x0301,
    DirCreate = 0x0302,
    DirRemove = 0x0303,
    DirRename = 0x0304,
    DirLink = 0x0305,
    DirSetProgramFolder = 0x0306,

    // 平面 0x04：事务 / 持久化
    TxnBegin = 0x0401,
    TxnCommit = 0x0402,
    TxnAbort = 0x0403,
    Checkpoint = 0x0404,

    // 平面 0x05：快照 / 子卷
    SnapshotCreate = 0x0501,
    SnapshotDestroy = 0x0502,
    SnapshotList = 0x0503,
    SnapshotClone = 0x0504,
    SubvolCreate = 0x0505,
    SubvolDestroy = 0x0506,
    SubvolList = 0x0507,
    /** v1.9.0：send/recv 流式复制（btrfs send/receive 同构面）。 */
    SendBegin = 0x0508,
    SendRead = 0x0509,
    SendEnd = 0x050a,
    RecvStream = 0x050b,

    // 平面 0x06：维护
    FsCheck = 0x0601,
    Defrag = 0x0602,
    Compact = 0x0603,
    Reclaim = 0x0604,
    EventDrain = 0x0605,
    EventAck = 0x0606,
    BadSectorReport = 0x0607,
    DeviceHealth = 0x0608,
    ProgressQuery = 0x0609,
    /** v1.8.0：TRIM/discard（设备级丢弃提示）。不属 L4。 */
    Discard = 0x060a,
    /** v1.8.0：空闲空间枚举（分配器唯一权威的对外证明面）。 */
    AllocWalk = 0x060b,
    /** v1.9.0：配额（按责任主体计量）。 */
    QuotaGet = 0x060c,
    QuotaSet = 0x060d,
    /** v1.9.0：SSD 语义化放置提示（ZNS/FDP 同构；不属 L4）。 */
    PlaceHint = 0x060e,

    // 平面 0x07：责任主体 / 缓存一致性
    SubjectQuery = 0x0701,
    SubjectGenMap = 0x0702,
    SubjectInvalidate = 0x0703,
    SubjectFreeze = 0x0704,
    SubjectHandover = 0x0705,

    // 平面 0x08：窗口（移交裁定 / 歧义消解）
    WindowBegin = 0x0801,
    WindowCommit = 0x0802,
    WindowStatus = 0x0803,

    // 平面 0x09：引导（仅可引导卷）
    BootTableRead = 0x0901,
    BootHandover = 0x0902,
    BootStage = 0x0903,

    // 平面 0x0A：安全路径（L4，不跨 IPC，仅本地调用）
    SafeSectorRead = 0x0a01,
    SafeSectorWrite = 0x0a02,
    SafeVerify = 0x0a03,
    SafeLedgerParse = 0x0a04,
    SafeBootTableParse = 0x0a05,
    SafeKernelRead = 0x0a06,
    SafeEventAppend = 0x0a07,
  }

  /** 契约层请求外壳。对应 C 侧 `stfs_envelope_t`：**定长 48 字节头** + 变长载荷。 */
  interface Envelope {
    /** = STFS_ENVELOPE_MAGIC。 */
    magic: bigint;
    /** = 48 + payload_len。用于跨版本结构体大小协商。 */
    struct_size: number;
    opcode: Opcode;
    /** 操作标志，按 opcode 解释。未知位必须被忽略。 */
    flags: number;
    /** 关联事务 ID；STFS_TXN_AUTO 表示自动分配。 */
    txn_id: TxnId;
    /** 会话/连接 ID，用于多客户端区分。C 侧为 uint64。 */
    session_id: bigint;
    /** 载荷字节数。 */
    payload_len: number;
    /** 保留，必须置 0。 */
    reserved0: number;
    payload: Uint8Array;
  }

  /** 契约层响应外壳。 */
  interface Reply {
    magic: bigint;
    struct_size: number;
    /** 与请求对应的 opcode。 */
    opcode: Opcode;
    status: Err;
    /** 若请求经批量提交，返回其提交序号；否则 0。 */
    commit_seq: Seq;
    /** 本次操作实际触及的责任主体数量。 */
    affected_count: number;
    reserved0: number;
    /** 受影响主体列表（长度 = affected_count）。**变更类操作必须返回**。 */
    affected: Subject[];
    payload: Uint8Array;
  }

  // ==========================================================================
  // 6. 数据面：共享内存 ring + 批量提交（热路径）
  //
  //    正确性前提：只有 state = Committed 的槽位才是可见的已提交结果；
  //    Committed 之前的内容一律不可读（防止读到撕裂的元数据）。
  // ==========================================================================

  /** 槽位状态：生产者与消费者之间的唯一同步点。 */
  enum SlotState {
    /** 空闲，可被生产者占用。 */
    Free = 0x00,
    /** 正在写入，内容不完整，**不可读**。 */
    Writing = 0x01,
    /** 已提交，内容完整可见。生产者以 release 语义发布此状态。 */
    Committed = 0x02,
    /** 消费者已确认消费。 */
    Acked = 0x03,
    /** 已被生产者回退。内容不可读。 */
    Aborted = 0xfe,
  }

  interface RingHeader {
    /** = STFS_RING_MAGIC。 */
    magic: bigint;
    /** 本结构体大小，用于版本协商。 */
    struct_size: number;
    abi_major: number;
    abi_minor: number;
    /** 槽位总数，必须是 2 的幂。 */
    capacity: number;
    slot_size: number;
    /** header + capacity * slot_size，即映射区总字节数。 */
    total_bytes: bigint;
    /** 生产者已分配到的槽位下标（单调）。 */
    head: bigint;
    /** 生产者已提交的最高序号（单调）。 */
    committed_seq: Seq;
    /** 消费者已确认的最高序号（单调）。**可跳跃**：批量提交允许乱序完成。 */
    acked_seq: Seq;
    /** 空闲槽位数（近似值，用于背压）。 */
    free_slots: number;
    flags: number;
  }

  interface Slot {
    /** 期望的槽位下标，用于检测 ring 包装错误。C 侧为 uint64。 */
    index: bigint;
    /** 生产者分配的序号（单调唯一）。 */
    seq: Seq;
    state: SlotState;
    opcode: Opcode;
    /** 载荷字节数，上限 STFS_RING_PAYLOAD_MAX。 */
    payload_len: number;
    /** 提交时必须置位，用于 CRC32C 校验槽位完整性。 */
    crc32c: number;
    /** 提交该批次的会话 ID。C 侧为 uint64。 */
    session_id: bigint;
    /** 命中掩码：第 i 位表示条目 i 是否命中缓存。 */
    hit_mask: bigint;
    reserved0: number;
    payload: Uint8Array;
  }

  interface BatchBufferOpenOptions {
    /** 期望槽位数（2 的幂）。0 表示使用实现默认值。 */
    capacity?: number;
    /** 期望槽位大小。0 表示使用 STFS_RING_SLOT_SIZE。 */
    slot_size?: number;
    /** true 允许生产者在满时阻塞等待；false 则返回 `Err.Busy`。 */
    may_block?: boolean;
  }

  interface BatchBuffer {
    /** 提交一批操作，返回其提交序号。 */
    submit(envelope: Envelope): Seq;
    /** 撤销一个尚未提交的槽位。 */
    abort(seq: Seq): void;
    /** 读取响应外壳。返回 null 表示尚无结果（非阻塞）。 */
    poll(seq: Seq): Reply | null;
    /** 确认消费（推进 acked_seq，释放槽位）。 */
    ack(seq: Seq): void;
    /** 当前未确认的提交数量，用于背压。 */
    outstanding(): number;
    close(): void;
  }

  // ==========================================================================
  // 7. 控制面 / 数据面选项与结果
  // ==========================================================================

  /** v1.6.0 追加（MINOR）：写路径宿主分配回调；缺省 => 只读挂载（写路径如实 NOT_SUPPORTED，不自建分配器）。 */
  interface HostAllocFns {
    struct_size: number;
    cookie?: unknown;
    alloc_clusters?: (cookie: unknown, count: number, purpose: number) => { status: number; cluster: bigint };
    free_clusters?: (cookie: unknown, cluster: bigint, count: number) => number;
    now_ns?: (cookie: unknown) => bigint;
  }

  interface VolumeOpenOptions {
    /** 设备路径或块设备标识。 */
    device: string;
    flags?: MountFlag;
    /** 期望卷特性；不支持的位被忽略并在 VolumeInfo.features_ignored 中回报。 */
    features?: VolFeature;
    /** 簇大小（字节）：4096 / 16384 / 65536。0 表示按总账记载。 */
    cluster_size?: number;
    /** 只读打开时的快照 ID。0 表示当前活动层。 */
    snapshot?: SnapshotId;
    /** 子卷 ID。0 表示默认子卷。 */
    subvol?: SubvolId;
    /** 数据面 ring 期望容量（0 表示不启用数据面）。 */
    ring_capacity?: number;
    /** v1.3.0 追加：调用方提供的 per-volume 上下文存储（实现侧零动态分配，存储由调用方给）。 */
    ctx_storage?: unknown;
    /** v1.3.0 追加：`ctx_storage` 的字节数，须 >= 实现侧上下文尺寸。 */
    ctx_size?: number;
    /** v1.6.0 追加：写路径宿主分配回调；缺省 => 只读挂载。 */
    host_alloc?: HostAllocFns;
    /** v1.10.0 追加：**每卷上下文第二通道**（80 的卷级实例用；40 用 ctx_storage）。
     *  调用方提供内存、实现不得自行分配；尺寸由 LibraryInfo.aux_ctx_bytes 给（下限）。 */
    aux_ctx_storage?: unknown;
    aux_ctx_size?: number;
  }

  /**
   * 冷启动阶段（**仅当卷承担系统引导时**才有意义）。
   * 数据盘场景下该字段恒为 NotBootVolume。
   */
  enum BootStage {
    /** 阶段一：UEFI 固件。仅 EFI 驱动只读服务；零恢复依赖。 */
    Firmware = 0,
    /** 阶段二：内核初始化。EFI 驱动保留为只读转发层。 */
    KernelInit = 1,
    /** 阶段三：系统启动完成。用户态高级驱动为权威方。 */
    AdvancedDriver = 2,
    /** 本卷不承担系统引导，引导流程不参与。 */
    NotBootVolume = 255,
  }

  interface VolumeInfo {
    abi_major: number;
    abi_minor: number;
    /** 实现能力位（ImplCap）。 */
    impl_caps: number;
    /** 卷属性位（VolAttr，探测得出）。 */
    vol_attrs: number;
    /** 当前生效的特性位（VolFeature）。 */
    features: number;
    /** 请求但被忽略的特性位，供调用方感知降级。 */
    features_ignored: number;
    cluster_size: number;
    total_bytes: bigint;
    free_bytes: bigint;
    /** 紧急保留空间已用量。 */
    emergency_reserve_bytes: bigint;
    snapshot_count: number;
    subvol_count: number;
    /** 挂载时观察到的已提交序号（缓存基准点）。 */
    mounted_at_seq: Seq;
    /** 卷 UUID（16 字节）。 */
    uuid: Uint8Array;
    label: string;
    boot_stage: BootStage;

    /** ── v1.2.0 尾部追加：磁盘格式版本族 ── 0 = 该层头部缺失/未格式化。 */
    format_version_disk: number;
    format_version_storage: number;
    format_version_meta: number;
    format_version_journal: number;
  }

  /** 卷格式化选项。**不属 L4 安全路径**（需要分配与策略）。 */
  interface VolumeFormatOptions {
    /** 设备路径（UTF-8，非卷内路径）。 */
    device: string;
    /** 卷区总扇区数（FS 扇区单位，STFS_ST_SECTOR_BYTES = 512）。 */
    volume_sectors: bigint;
    /** 4096/16384/65536；0 = 实现缺省。 */
    cluster_size: number;
    label_len: number;
    label: string | null;
    /** 期望卷特性；不支持的位被忽略并在 features_ignored 中回报。 */
    features: bigint;
    /** STFS_FORMAT_* */
    format_flags: bigint;
    /** v1.8.0：调用方提供的 16 字节卷 UUID（RFC 4122）；null/省略 = 由实现派生。
     *  提供了就必须用；未提供时实现不得把确定性派生值伪装成随机 v4。 */
    uuid16?: Uint8Array | null;
  }

  interface VolumeFormatResult {
    /** 实际采用的簇大小（取缺省时也回填真值）。 */
    cluster_size: number;
    total_bytes: bigint;
    /** 主总账起始 LBA（自描述值，供调用方核对）。 */
    ledger_lba: bigint;
    /** 副总账起始 LBA（0 = 无立足区，分区过小）。 */
    secondary_lba: bigint;
    features: bigint;
    features_ignored: bigint;
    uuid: Uint8Array;
  }

  interface VolumeFormatOutcome {
    status: Err;
    result: VolumeFormatResult;
  }

  // ── v1.8.0 新增（MINOR）：TRIM/discard 与空闲空间枚举 ────────────────────

  /** 一段待丢弃的扇区范围（512 B 扇区单位）。 */
  interface DiscardRange {
    start_lba: bigint;
    sector_count: bigint;
  }

  interface DiscardOptions {
    ranges: DiscardRange[];
    /** true = 同步等待设备完成。 */
    sync?: boolean;
  }

  interface DiscardResult {
    ranges_done: number;
    sectors_discarded: bigint;
    /** 设备不支持 / 超出卷范围而未丢弃的扇区数（不静默成功）。 */
    sectors_skipped: bigint;
    /** true = 底层设备不支持 discard。此时 status 为 Ok，调用方必须看这一位。 */
    unsupported: boolean;
  }

  interface DiscardOutcome {
    status: Err;
    result: DiscardResult;
  }

  /** 空闲空间枚举条目的类别（与分配器码表同值域）。 */
  enum AllocKind {
    Free = 0,
    Used = 1,
    Reserved = 2,
    /** 已释放但未冷透：**不可**被分配器发出。 */
    Delayed = 3,
    Held = 4,
    /** 坏道位图标记的簇。 */
    Bad = 5,
  }

  /** 条目的可搬性 / 闸门位。 */
  enum AllocFlag {
    KernelFile = 1 << 0,
    BootableObject = 1 << 1,
    /** pack 共享簇（B2 小文件合并）：回收必须走 B10。 */
    PackShared = 1 << 2,
    NotMovable = 1 << 3,
  }

  interface AllocEntry {
    kind: AllocKind;
    first_cluster: bigint;
    cluster_count: bigint;
    /** 0 = 不属于任何文件。 */
    owner_file: bigint;
    /** 0 = 不属于任何目录。 */
    owner_folder: bigint;
    /** 0 = 无世代。 */
    owner_generation: bigint;
    /** 0 = 无父日志区。 */
    owner_log_cluster: bigint;
    flags: number;
  }

  interface AllocWalkOptions {
    /** **不透明续扫令牌**（0n = 从头）。不是簇号：实现按「对象图顺序」枚举，簇号不单调，
     *  按簇号过滤会永久漏报。调用方只负责原样回传上一次的 next_cursor。 */
    cursor?: bigint;
    max_entries?: number;
    /** true = 只返回非空闲条目。 */
    only_used?: boolean;
  }

  interface AllocWalkResult {
    entries: AllocEntry[];
    /** 0n = 已走完；否则原样回传给 opts.cursor。 */
    next_cursor: bigint;
    total_clusters: bigint;
    free_clusters: bigint;
    used_clusters: bigint;
    delayed_clusters: bigint;
    /** true = 本次枚举不完整（冻结视图/快照表损坏，实现按设计少报）。
     *  **消费侧纪律**：incomplete 时不得据此 seal / defrag / 回收，只可读。 */
    incomplete: boolean;
    skipped_ranges: number;
    /** v1.10.0：哪些聚合计数有效（bit0 total/used、bit1 free、bit2 delayed）。
     *  位为 0 ⇒ 对应计数**不得**当真实值（40 只持枚举，free/delayed 是 70 的状态）。 */
    aggregates_valid: number;
  }

  interface AllocWalkOutcome {
    status: Err;
    result: AllocWalkResult;
  }

  // ── v1.9.0 新增（MINOR）：六族补全（语义照平台惯例）────────────────────

  // ① 备用数据流（ADS，NTFS file:stream 同构）
  interface StreamInfo {
    /** UTF-8，非 NUL 终止；**借用指针**（有效到下次调用为止）。 */
    name: string;
    size_bytes: bigint;
    alloc_bytes: bigint;
  }
  interface StreamEnumOptions {
    file: Handle;
    start_index?: number;
    max_entries?: number;
  }
  interface StreamEnumResult {
    entries: StreamInfo[];
    /** 0 = 已走完。 */
    next_index: number;
  }
  interface StreamEnumOutcome {
    status: Err;
    result: StreamEnumResult;
  }

  // ② 稀疏：extent 分布的**唯一**观察面
  enum ExtentFlag {
    Data = 1 << 0,
    /** 空洞：不占簇，读出为 0。 */
    Hole = 1 << 1,
    /** 已预留未写：读出为 0，**不等于**空洞。 */
    Unwritten = 1 << 2,
  }
  /** 文件内的一段（数据/空洞/未写）。**不叫 Extent**：包 70 的回收面另有同名的簇区间类型。 */
  interface FileExtent {
    flags: number;
    first_cluster: bigint;
    cluster_count: bigint;
    file_offset: bigint;
    byte_length: bigint;
  }
  interface ExtentQueryOptions {
    file: Handle;
    start_offset?: bigint;
    max_entries?: number;
  }
  interface ExtentQueryResult {
    entries: FileExtent[];
    /** 0n = 已走完。 */
    next_offset: bigint;
  }
  interface ExtentQueryOutcome {
    status: Err;
    result: ExtentQueryResult;
  }

  // ③ 配额（按责任主体计量）
  interface Quota {
    /** bit0 = 硬限制（超出即 NoSpace）。 */
    flags?: number;
    subject: Subject;
    used_bytes: bigint;
    /** 0n = 无限制。 */
    limit_bytes: bigint;
    used_inodes: bigint;
    limit_inodes: bigint;
  }
  interface QuotaOutcome {
    status: Err;
    quota: Quota;
  }

  // ④ send / recv
  interface SendOptions {
    /** 0n = 当前活动层。 */
    snapshot?: bigint;
    /** 0n = 默认子卷。 */
    subvol?: bigint;
    /** 必须为 1。 */
    proto_version?: number;
  }
  interface SendChunk {
    /** true = 流结束（此时 bytes = 0）。 */
    end?: boolean;
    seq: bigint;
    bytes: bigint;
    buf: Uint8Array;
  }
  interface SendBeginOutcome {
    status: Err;
    stream: Handle;
  }
  interface RecvOptions {
    /** 0n = 默认子卷。 */
    target_subvol?: bigint;
    on_conflict?: ConflictPolicy;
  }
  interface RecvResult {
    entries_applied: number;
    bytes_applied: bigint;
  }
  interface RecvStreamOutcome {
    status: Err;
    result: RecvResult;
  }

  // ⑤ 字节范围锁（SMB/CIFS 与 POSIX fcntl 同构）
  enum LockFlag {
    /** 独占（写锁）；0 = 共享（读锁）。 */
    Exclusive = 1 << 0,
    /** 冲突时等待；0 = 立即失败（TxnConflict）。 */
    Wait = 1 << 1,
    /** 只探测不获取。 */
    NoFail = 1 << 2,
  }
  interface LockRange {
    flags?: number;
    file: Handle;
    offset: bigint;
    /** 0n = 到文件末尾。 */
    length: bigint;
    /** 0 = 由实现分配。 */
    owner_id?: number;
  }

  // ⑥ SSD 语义化放置（**不含**混合加速）
  enum PlaceClass {
    NoHint = 0,
    Hot = 1,
    Cold = 2,
    Sequential = 3,
    Append = 4,
  }
  interface PlaceHint {
    place_class: PlaceClass;
    /** 0n = 卷默认。 */
    target?: Handle;
    /** 0 = 卷 / 1 = 文件 / 2 = 目录。 */
    target_kind?: number;
  }

  enum Access {
    None = 0,
    Read = 1 << 0,
    Write = 1 << 1,
    Execute = 1 << 2,
    Delete = 1 << 3,
    Append = 1 << 4,
    ReadAttr = 1 << 5,
    WriteAttr = 1 << 6,
  }

  enum Share {
    None = 0,
    Read = 1 << 0,
    Write = 1 << 1,
    Delete = 1 << 2,
    /** 与全部现有及未来打开者共享。 */
    All = 7,
  }

  enum FileFlag {
    None = 0,
    Create = 1 << 0,
    /** 与 Create 同义（CreateDirectory）。 */
    Directory = 1 << 0,
    Exclusive = 1 << 1,
    Truncate = 1 << 2,
    /** 不跟随重解析点 / 符号链接。 */
    NoFollow = 1 << 3,
    /** 打开后立即删除（POSIX unlink-after-open 语义）。 */
    DeleteOnClose = 1 << 4,
    /** 标记为程序文件（写入父日志条目的类型标记）。 */
    ProgramFile = 1 << 5,
    /** 绕过热路径元数据缓存（诊断与一致性验证用）。 */
    BypassCache = 1 << 6,
  }

  interface FileOpenOptions {
    /** 规范化路径。与 dir + component 二选一。 */
    path?: NormalizedPath;
    /** 已知父目录句柄（配合 component 以避免重复解析）。 */
    dir?: Handle;
    component?: PathComponent;
    /** 已知文件 ID。优先于路径解析，命中则跳过路径查找。 */
    file_id?: FileId;
    access?: Access;
    share?: Share;
    flags?: FileFlag;
    /** v1.9.0：要打开的数据流名（ADS，NTFS file:stream 同构）。省略 = 默认流。 */
    stream_name?: string;
  }

  interface OpenResult {
    handle: Handle;
    file_id: FileId;
    folder_id: FolderId;
    subject: Subject;
    attrs: FileAttrs;
    /** 本次为新建（Create 语义）。 */
    created: boolean;
    /** 命中热路径元数据缓存（诊断用）。 */
    cache_hit: boolean;
  }

  /** 文件类型标记（由三层识别规则得出）。 */
  enum FileClass {
    Unknown = 0,
    /** 普通文件（第三层：无法识别）。 */
    Regular = 1,
    /** 扩展名与文件头一致，识别为程序。 */
    Program = 2,
    /** 扩展名与文件头不一致，按文件头处理。 */
    HeaderDecided = 3,
    /** 用户显式标记覆盖自动识别。 */
    UserForced = 4,
    Directory = 5,
    Symlink = 6,
    ReparsePoint = 7,
  }

  enum Compression {
    None = 0,
    Lz4 = 1,
    Zstd = 2,
    Deflate = 3,
    /** 实现私有算法，需由 ImplCap.Compression 声明。 */
    Vendor = 255,
  }

  enum Encryption {
    None = 0,
    AesXts = 1,
    AesGcm = 2,
    Vendor = 255,
  }

  enum DedupState {
    NotDeduped = 0,
    /** 已去重，实际数据位于其他主体的 extent。 */
    Deduped = 1,
    /** 去重进行中（数据尚未收敛，缓存需谨慎）。 */
    InProgress = 2,
  }

  interface FileAttrs {
    file_id: FileId;
    folder_id: FolderId;
    subject: Subject;
    class: FileClass;
    /** 位于程序文件夹子树内（继承或显式）。 */
    in_program_folder: boolean;
    program_file: boolean;
    size_bytes: bigint;
    alloc_bytes: bigint;
    /** 块内预留量。 */
    reserved_bytes: bigint;
    compression: Compression;
    encryption: Encryption;
    dedup: DedupState;
    /** 创建 / 修改 / 访问时间（纳秒，Unix epoch）。 */
    created_ns: bigint;
    modified_ns: bigint;
    accessed_ns: bigint;
    /** NTFS 兼容属性位，供 OS 集成层直接透传。 */
    ntfs_attrs: number;
    /** 文件级 CRC32C；0 表示未启用。 */
    crc32c: number;
    extent_count: number;
    link_count: number;
  }

  /**
   * 增量续作令牌：用于遍历与长操作，**避免在实现内部保存游标**
   * （这是安全路径"状态存在调用方"原则的推广形态）。
   */
  interface Cursor {
    /** 实现私有续作状态。全 0 表示从头开始。 */
    token: Uint8Array;
    /** 已完成工作量（按操作定义：字节或条目数）。 */
    progress: number;
    /** 本次调用是否还有后续。 */
    more: boolean;
  }

  /**
   * 分散/聚集缓冲描述。
   * 使用**偏移**而非指针，以支持跨进程共享内存与安全路径的零分配约束。
   */
  interface BufferSegment {
    /** 缓冲区在约定基址上的偏移；基址由调用方通过对应参数给出。 */
    offset: number;
    length: number;
  }

  enum VerifyMode {
    /** 不验证（仅当卷未启用完整性校验时允许）。 */
    None = 0,
    /** 验证簇头 CRC32C。 */
    Crc32c = 1,
    /** 验证并以失败簇重建（触发"写入触发修复"）。 */
    Crc32cAndRepair = 2,
  }

  interface FileReadOptions {
    handle: Handle;
    offset: bigint;
    segments: BufferSegment[];
    verify: VerifyMode;
    /** 数据不完整时允许返回部分读取而不报错。 */
    allow_partial?: boolean;
    /** 绕过热路径元数据缓存。 */
    bypass_cache?: boolean;
  }

  interface ReadResult {
    bytes_read: bigint;
    /** 遇到校验失败并已修复。 */
    repaired: boolean;
    bad_clusters: number;
    /** 本次读取触及的主体（用于缓存填充登记）。 */
    affected: Subject[];
  }

  enum WriteMode {
    /** 默认：按块内预留增长规则处理。 */
    Default = 0,
    /** 仅就地扩展，不允许迁移；空间不足即失败。 */
    InPlaceOnly = 1,
    /** 允许占用间隔与块内迁移。 */
    AllowMigration = 2,
    /** 允许拆 extent。 */
    AllowSplit = 3,
    /** 追加（由实现维护写指针）。 */
    Append = 4,
  }

  interface FileWriteOptions {
    handle: Handle;
    offset: bigint;
    segments: BufferSegment[];
    mode: WriteMode;
    /** 预分配提示，用于减少后续增长迁移。 */
    preallocate_bytes?: bigint;
    /** v1.9.0：全零区段按**空洞**记账（不分配簇）。实现不支持时仍写零、如实回填。 */
    sparse?: boolean;
  }

  interface WriteResult {
    bytes_written: bigint;
    /** 发生了迁移（块内迁移或 extent 拆分）。 */
    migrated: boolean;
    new_subject: Subject;
    affected: Subject[];
    /** 是否有需调用方在窗口期处理的延后工作。 */
    deferred_pending: number;
  }

  interface DirEntry {
    name: PathComponent;
    file_id: FileId;
    folder_id: FolderId;
    class: FileClass;
    size_bytes: bigint;
    modified_ns: bigint;
    ntfs_attrs: number;
    /** 该条目所属文件夹日志区主体（**精确缓存键**）。 */
    subject: Subject;
    /** 为程序文件夹（父日志条目的类型标记）。 */
    program_folder: boolean;
  }

  interface DirEnumOptions {
    handle: Handle;
    filter?: number;
    /** 单次返回上限，必须 > 0。 */
    max_entries: number;
    cursor?: Cursor;
    /** 同时返回每个条目的主体，用于精确缓存填充。 */
    want_subjects?: boolean;
  }

  interface DirEnumResult {
    entries: DirEntry[];
    cursor: Cursor;
    affected: Subject[];
  }

  interface DirCreateOptions {
    parent: Handle;
    name: PathComponent;
    /** 三态：未提供 = 继承父级；显式 true/false = 覆盖继承。
     *  C 侧对应 program_folder_set（STFS_PROGRAM_FOLDER_INHERIT/EXPLICIT）+ program_folder。 */
    program_folder?: boolean;
    /** 目录级特性。 */
    attrs?: number;
  }

  interface DirRemoveOptions {
    parent: Handle;
    name: PathComponent;
    /** true 表示即使非空也标记整棵子树待删除（后台渗透删除）。 */
    recursive?: boolean;
    /** true 则立即返回并回报已标记（默认行为）。 */
    mark_only?: boolean;
  }

  enum ConflictPolicy {
    Fail = 0,
    Replace = 1,
    KeepBoth = 2,
    Merge = 3,
  }

  interface RenameOptions {
    src_parent: Handle;
    src_name: PathComponent;
    dst_parent: Handle;
    dst_name: PathComponent;
    on_conflict: ConflictPolicy;
    /** 允许跨子卷；false 时跨子卷返回 `Err.CrossVolume`。 */
    allow_cross_subvol?: boolean;
  }

  // ==========================================================================
  // 8. 事务、检查点、快照、子卷
  // ==========================================================================

  enum TxnScope {
    /** 单文件内原子。 */
    File = 0,
    /** 跨文件原子（可能进入跨文件区）。 */
    MultiFile = 1,
    /** 元数据 + 数据一致（默认）。 */
    Metadata = 2,
    /** 目录重命名等结构变更原子。 */
    Structural = 3,
  }

  interface TxnOptions {
    scope: TxnScope;
    /** 事务大小上限（字节）；超限返回 `Err.TxnTooLarge`。 */
    max_bytes?: bigint;
    /** 提交时同步下放日志，而非批量。 */
    sync_on_commit?: boolean;
  }

  enum CheckpointScope {
    /** 按树形层级自上而下推进（默认）。 */
    TreeTopDown = 0,
    /** 仅顶层。 */
    TopLayerOnly = 1,
    /** 全部分层。 */
    All = 2,
  }

  interface CheckpointOptions {
    scope: CheckpointScope;
    /** 强制检查点（忽略 1% 日志上限）。 */
    force?: boolean;
    /** 等待完成；false 则返回进度令牌。 */
    wait?: boolean;
  }

  interface SnapshotCreateOptions {
    name: PathComponent;
    /** 要快照的子卷；0 表示默认子卷。 */
    subvol?: SubvolId;
    /** 可写快照（否则只读）。 */
    writable?: boolean;
    /** 父快照 ID，用于构建快照树。 */
    parent?: SnapshotId;
  }

  enum CloneMode {
    /** 全量拷贝（迁入时天然紧凑）。 */
    Full = 0,
    /** 共享 extent，写时复制。 */
    Cow = 1,
  }

  interface SnapshotCloneOptions {
    source: SnapshotId;
    target_subvol: PathComponent;
    mode: CloneMode;
  }

  // ==========================================================================
  // 9. 维护操作与进度
  // ==========================================================================

  interface Progress {
    opcode: Opcode;
    /** 完成比例，0..10000（万分比 / basis point，避免浮点）。v1.0.0 误名 permille。 */
    basis_points: number;
    done_items: bigint;
    total_items: bigint;
    /** 可安全取消。 */
    cancellable: boolean;
    cancelled: boolean;
    /** 预计剩余纳秒；0 表示未知。 */
    eta_ns: bigint;
  }

  enum CheckLevel {
    /** 只校验总账与引导文件表。 */
    Ledger = 0,
    /** 校验元数据（日志区头、父日志条目）。 */
    Metadata = 1,
    /** 全量校验（含文件数据 CRC32C）。 */
    Full = 2,
  }

  enum RepairPolicy {
    /** 仅报告。 */
    Report = 0,
    /** 安全修复（不丢数据的前提下修复）。 */
    Safe = 1,
    /** 强制修复（可能丢弃不可恢复的数据）。 */
    Force = 2,
  }

  interface FsCheckOptions {
    level: CheckLevel;
    policy: RepairPolicy;
  }

  interface ReclaimOptions {
    /** 触发条件：预留浪费率超过此万分比（默认 3000 = 30%）。 */
    waste_threshold?: number;
    /** 古旧定义：超过此天数未修改（默认 180）。 */
    stale_days?: number;
    /** 古旧定义：预留使用率低于此万分比（默认 2000 = 20%）。 */
    stale_use_threshold?: number;
    wait?: boolean;
  }

  interface DefragOptions {
    /** 块内碎片率触发阈值（万分比）。 */
    fragment_threshold?: number;
    /** 允许迁移大文件（>64MB 独立成块）。 */
    allow_large_file_move?: boolean;
    /**
     * 允许迁移"内核文件"。
     * **可引导卷上此值被强制为 false**（卷级不变量，见设计文档 §9.3）：
     * 否则冷启动阶段一按总账 LBA 直读会读到已蒸发或复用的块。
     */
    allow_kernel_file_move?: boolean;
    wait?: boolean;
  }

  // ==========================================================================
  // 10. 延后完成事件（高优先待办）
  //     由安全路径登记（**唯一**偏离"每次调用独立"的操作，显式列出）。
  //     必须跨崩溃存续、必须优先排空、必须可观察积压量。
  // ==========================================================================

  /** 事件类型。约定：低位为 1 者为高优先。 */
  enum EventKind {
    None = 0,
    /** 安全路径快速重试成功，但补充工作未做。**高优先**。 */
    QuickRetrySupplementPending = 1,
    /** 追加失败：数据已写入但完整性不确定。**高优先**。 */
    AppendUncertainPending = 3,
    /** 跨文件区分发未完成。 */
    CrossFileDistributionPending = 4,
    /** 预留回收待办（低优先）。 */
    ReserveReclaimPending = 6,
    /** 块级整理待办（低优先）。 */
    DefragPending = 8,
    /** 坏道迁移待办。 */
    BadSectorMigrationPending = 10,
  }

  interface DeferredEvent {
    kind: EventKind;
    /** 事件序号，单调。 */
    seq: Seq;
    /** 事件所属主体（用于精确失效与定位）。 */
    subject: Subject;
    /** 关联卷内偏移（按 kind 解释）。 */
    offset: bigint;
    length: bigint;
    occurred_ns: bigint;
    /** CRC32C（覆盖事件记录本体），用于识别撕裂记录。 */
    crc32c: number;
  }

  interface EventDrainOptions {
    max_events: number;
    high_priority_only?: boolean;
  }

  interface EventDrainResult {
    events: DeferredEvent[];
    /** 剩余高优先积压量（**可观察性要求**：高优先必须可被验证）。 */
    high_priority_backlog: number;
    total_backlog: number;
  }

  // ==========================================================================
  // 11. 责任主体与窗口（缓存一致性 / 移交裁定）
  // ==========================================================================

  /** 主体当前权威方。跨文件区分发与升降层场景专用。 */
  enum Authority {
    /** 无分发行为，主体自身即权威。 */
    Local = 0,
    /** 跨文件区条目为权威方。 */
    CrossFileRegion = 1,
    /** 目标文件夹日志区为权威方。 */
    TargetFolderLog = 2,
    /** 移交进行中（窗口内），权威方**仍为源侧**。 */
    HandoverPending = 3,
  }

  interface SubjectQueryResult {
    subject: Subject;
    state: SubjectState;
    authority: Authority;
    /** 分发进度，0..10000（万分比）。 */
    progress: number;
    /** 已越过半数：**仅具备移交资格**，不等于已移交。 */
    crossed_half: boolean;
    /** 已实际移交：权威方已切、世代已递增。窗口边界执行。 */
    handed_over: boolean;
  }

  interface SubjectInvalidateOptions {
    /**
     * 触发失效的变更序号（单调）。
     * 接收方据此判定重复通知——因此通知**幂等、可丢失、可乱序、可重放**：
     * 漏收一条不会造成永久陈旧，收到重复也无副作用。
     */
    since_seq: Seq;
    subjects: Subject[];
  }

  interface WindowOptions {
    /** 本次窗口允许的最大转换预算（条目数），用于升降层转换。 */
    convert_budget?: number;
    /** 等待窗口执行完成。 */
    wait?: boolean;
  }

  interface WindowResult {
    window_id: number;
    /**
     * 本次窗口实际移交的主体数量。
     * **0 表示空窗口**：空窗口必须是**完全无操作**——不递增任何世代、
     * 不产生任何失效，否则会造成无意义的缓存失效风暴。
     */
    handed_over_count: number;
    /** 本次成功转换的缓存条目数。 */
    converted_entries: number;
    /** 未能转换、留待下个窗口的条目数（支持可中断续作）。 */
    deferred_entries: number;
    /** 实际发生世代变化的主体。空窗口时必须为空数组。 */
    mutated_subjects: Subject[];
  }

  // ==========================================================================
  // 12. 安全路径（L4）
  //
  //     五条禁令：零动态分配 / 零阻塞 / 零递归 / 零断言 / 零复杂状态机。
  //     只暴露 L0+L1 的对应操作；不属 L4 域的操作返回 Err.SafePathForbidden。
  //     所有缓冲区**由调用方提供**，禁止隐式分配。
  // ==========================================================================

  interface SafeContext {
    /** 设备句柄（由宿主提供；安全路径不做设备发现）。 */
    device: Handle;
    /** 簇大小（字节），必须与卷记载一致。 */
    cluster_size: number;
    /** 单次 I/O 硬性超时（毫秒）。固定为 STFS_SAFEPATH_IO_TIMEOUT_MS。 */
    io_timeout_ms: number;
    /** 最大下探深度。固定为 STFS_SAFEPATH_MAX_DEPTH。 */
    max_depth: number;
  }

  interface SafeSectorReadOptions {
    /** 起始 LBA（**扇区**，非簇）。 */
    lba: bigint;
    /** 扇区数。 */
    count: number;
    /** 调用方提供的缓冲区，大小必须 >= count * 512。 */
    buf: Uint8Array;
    /** 超时（毫秒）。0 表示使用 STFS_SAFEPATH_IO_TIMEOUT_MS。 */
    timeout_ms?: number;
  }

  interface SafeSectorWriteOptions extends SafeSectorReadOptions {
    /** 是否允许一次快速最小重试。实现固定为 true，调用方不可关闭。 */
    allow_quick_retry?: boolean;
  }

  interface SafeIoResult {
    sectors_done: number;
    timed_out: boolean;
    /**
     * 已进行且完成了一次快速最小重试。
     * **写是否生效看 `quick_retry_succeeded`，不要只看本字段**：
     *   - `true`：写已生效——**不得重发同一写请求**（防双写铁律），
     *     应排空高优先事件以确认补充工作；此情形返回
     *     `Err.SafePathQuickRetryDone`（负值，但含义是"写已成功"）。
     *   - `false`：两次均失败，**写未生效——此情形允许重发**。
     */
    quick_retry_done: boolean;
    /** 快速重试是否成功。false = 两次均失败（**唯一**允许重发的情形）。 */
    quick_retry_succeeded: boolean;
    /** 因重试成功而留待补充的工作是否已登记为高优先事件；
     *  在 `quick_retry_succeeded` 为 true 而本字段为 false 时存在**未登记的完整性缺口**。 */
    supplement_registered: boolean;
  }

  interface SafeLedgerResult {
    version: number;
    cluster_size: number;
    txn_id: TxnId;
    // —— B7（地址宽度 u32→u64）——
    // 三个**簇号**由 u32 宽化为 u64，故绑定类型由 `number` 改为 `bigint`
    // （本文件约定：u32 → number，u64 → bigint；`number` 只能精确到 2^53）。
    // `crossfile_clusters` 是**簇数**、不随地址位宽变，仍为 number。
    /** 检查点位置（簇号，u64）。 */
    checkpoint_cluster: bigint;
    journal_total_bytes: bigint;
    crossfile_start_cluster: bigint;
    crossfile_clusters: number;
    /** 文件夹日志树根偏移（簇号，u64）。 */
    root_log_cluster: bigint;
    boot_entry_count: number;
    /** 来自副总账（主总账损坏已降级）。 */
    from_secondary: boolean;
    // —— 副本地址（v1.1.0 尾部追加；MINOR 变更）——
    // **取自盘上自描述值**，不是现场推导：上层需要"另一份副本 / 引导表在哪"时不必自己重算
    // 容量推导（那正是规则重复的来源，见 meta 仓 `10-公共约定` §14.4 / §14.5）。
    // 同一格式版本内必须与 `stfs_disk_layout.h` 的推导规则一致；不一致即判损坏。
    /** 副总账区起始 LBA；**0 = 无副总账立足区**（分区过小）。 */
    secondary_lba: bigint;
    /** 引导文件表（主）LBA。 */
    boot_table_lba: bigint;
    /** 引导文件表（副）LBA。 */
    boot_table_backup_lba: bigint;
  }

  interface SafeBootEntry {
    /** 内核文件起始 LBA。 */
    lba: bigint;
    size_bytes: bigint;
    crc32c: number;
    /** 用途标识（内核 / initrd / 配置）。 */
    role: number;
  }

  interface SafeBootTableResult {
    /**
     * 固定 4 个条目。
     * 可引导卷不变量：这些文件**豁免物理迁移**，否则冷启动按总账 LBA
     * 直读会读到已蒸发或复用的块。
     */
    entries: SafeBootEntry[];
    entry_count: number;
    from_secondary: boolean;
  }

  interface SafeEventAppendOptions {
    kind: EventKind;
    subject: Subject;
    offset: bigint;
    length: bigint;
    occurred_ns: bigint;
  }

  interface SafeEventAppendResult {
    seq: Seq;
    /** 借用了紧急保留空间（缺口可见性优先于空间紧张）。 */
    borrowed_emergency: boolean;
  }

  /**
   * 安全路径入口表。与 C 侧 `stfs_safepath_v1` 一一对应。
   *
   * 约束：安全路径**不依赖**分配器、线程运行时或契约层句柄模型，
   * 以使其可在 UEFI 固件环境与早期内核中独立成立。
   */
  interface SafePath {
    sector_read(ctx: SafeContext, opts: SafeSectorReadOptions): SafeIoResult;

    /**
     * 扇区写入。失败模型为**两段式**，返回值语义以下表为唯一权威
     * （v1.0.1 修正：快速重试成功**不**返回 Err.Ok）：
     *
     *   | 场景 | 返回 | out 标志 |
     *   | :--- | :--- | :--- |
     *   | 首次成功 | `Err.Ok` | quick_retry_done=0 |
     *   | 首次失败，重试成功，事件已登记 | `Err.SafePathQuickRetryDone` | quick_retry_done=1, quick_retry_succeeded=1, supplement_registered=1 |
     *   | 首次失败，重试成功，事件登记失败 | `Err.SafePathEventLogExhausted` 或 `Err.SafePathAppendUncertain` | quick_retry_done=1, quick_retry_succeeded=1, supplement_registered=0 |
     *   | 两次均失败 | 终局写错误 | quick_retry_done=1, quick_retry_succeeded=0 |
     *
     * **防双写铁律**：除"两次均失败"（**写未生效，此情形允许重发**）外，
     * 写已生效——调用方在任何非 `Err.Ok`
     * 返回下都**不得重发同一写请求**（重发会造成双写）。收到
     * `Err.SafePathQuickRetryDone` 后应当做的事是排空高优先事件，而不是重写。
     *
     * 本方法的 out（返回值）在任何返回值下都有效——它的错误路径同样承载事实链。
     *
     * 快速重试为**最小实现**：无分配、无日志、无状态机，剥除一切可选环节，
     * 只做那一次必要的扇区写。
     */
    sector_write(ctx: SafeContext, opts: SafeSectorWriteOptions): SafeIoResult;

    verify_crc32c(buf: Uint8Array, expected: number): boolean;

    ledger_parse(ctx: SafeContext, out: SafeLedgerResult): Err;

    boot_table_parse(ctx: SafeContext, out: SafeBootTableResult): Err;

    kernel_read(ctx: SafeContext, entry: SafeBootEntry, buf: Uint8Array): SafeIoResult;

    /**
     * 追加一条定长高优先事件记录。
     *
     * 这是安全路径中**唯一**偏离"每次调用独立"的操作，属显式列出的例外。
     *
     * 失败语义：
     *   - 事件区（含借用紧急空间）满 → `Err.SafePathEventLogExhausted`（终局）。
     *   - 追加本身失败 → `Err.SafePathAppendUncertain`（终局）：
     *     **数据已写入但完整性不确定**。不可重试，必须靠 CRC32C 事后核验
     *     + 降级链（主总账 → 副总账 → 碎片备份）处置。
     *   **绝不静默丢弃高优先事件。**
     */
    event_append(ctx: SafeContext, opts: SafeEventAppendOptions): SafeEventAppendResult;
  }

  // ==========================================================================
  // 13. 引导（仅当卷承担系统引导时启用）
  //     三阶段状态机。阶段三接管是**所有权交接**，必须显式化，
  //     否则存在两个都自认权威的窗口。
  // ==========================================================================

  interface BootHandoverOptions {
    /** 期望进入的阶段。**只允许推进，不允许回退**。 */
    target: BootStage;
    /**
     * 交接时 EFI 侧元数据缓存处置。固定语义：整体作废
     * （阶段二只允许无缓存直读），以彻底消除陈旧窗口。
     */
    invalidate_efi_cache?: boolean;
  }

  interface BootHandoverResult {
    previous: BootStage;
    current: BootStage;
    authority: Authority;
    /** 交接时递增的卷级世代（使所有缓存整体失效一次）。 */
    volume_gen: Gen;
  }

  // ==========================================================================
  // 14. 设备健康与坏道
  // ==========================================================================

  enum BadSectorAction {
    /** 仅登记到坏道位图，分配器将跳过。 */
    MarkOnly = 0,
    /** 触发写入修复（对"待处理"扇区执行写入，触发固件重映射）。 */
    WriteToRepair = 1,
    /** 登记并触发数据迁移（把可读数据搬离该区域）。 */
    Migrate = 2,
  }

  interface DeviceHealth {
    smart_available: boolean;
    /** 关键参数原始值。调用方**不应**硬编码索引语义。 */
    reallocated_sectors: bigint;
    pending_sectors: bigint;
    uncorrectable_sectors: bigint;
    /** 归一化健康值 0..100；0 表示不可用。 */
    health_percent: number;
    migrations_triggered: bigint;
    /** v1.10.0：温度（摄氏）。0 且 smart_available=false ⇒ 未取得，**不是 0℃**。 */
    temperature_celsius: number;
    /** 已超过迁移阈值。 */
    degraded: boolean;
  }

  // ==========================================================================
  // 15. 会话 / 库生命周期与接口表
  // ==========================================================================

  enum SeekWhence {
    Set = 0,
    Current = 1,
    End = 2,
    /** 数据区寻址（按簇号直接寻址，用于诊断与恢复工具）。 */
    DataCluster = 3,
  }

  interface LibraryInfo {
    abi_major: number;
    abi_minor: number;
    api_version: string;
    /** 实现能力位（ImplCap）。 */
    impl_caps: number;
    /** 实现名称与版本，仅供诊断。 */
    vendor: string;
    build: string;
    supports_batch: boolean;
    supports_safepath: boolean;
    /** v1.8.0：`volume_open` 的 `ctx_storage` **至少**要多大（字节）；0 = 实现自持上下文。
     *  调用方必须"先查后用"——禁止 include 包内私有类型来推算。 */
    volume_ctx_bytes?: number;
    /** v1.12.0：`aux_ctx_storage` **至少**要多大（字节）；0 = 该层不启用。 */
    aux_ctx_bytes?: number;
  }

  interface LibraryOptions {
    /** 期望 ABI 主版本。不匹配返回 `Err.AbiMismatch`。 */
    want_abi_major?: number;
    /** 调用方结构体布局版本，用于检测编译器 / ABI 差异。 */
    envelope_struct_size?: number;
    slot_struct_size?: number;
  }

  /**
   * 库接口表。这是 C ABI 的中性描述。
   *
   * 版本共存策略：入口以**函数指针表**提供，而不是依赖动态链接符号名。
   * 这样 v1 与 v2 可在同一进程共存，也不会占用全局符号命名空间
   * （避免与既有库冲突）。C 侧对应 `stfs_query_interface(major, minor, out)`。
   */
  interface Api {
    info(): LibraryInfo;
    /** 协商并取得接口。 */
    query_interface(major: number, minor: number): Api;

    // --- 卷 ---
    volume_open(opts: VolumeOpenOptions): VolumeOpenResult;
    volume_close(volume: Handle): Err;
    volume_query(volume: Handle): VolumeInfo;
    volume_flush(volume: Handle, sync: boolean): Err;

    // --- 文件 ---
    file_open(volume: Handle, opts: FileOpenOptions): FileOpenOutcome;
    file_close(handle: Handle): Err;
    file_read(opts: FileReadOptions): FileReadOutcome;
    file_write(opts: FileWriteOptions): FileWriteOutcome;
    file_seek(handle: Handle, offset: bigint, whence: SeekWhence): bigint;
    file_truncate(handle: Handle, size: bigint): SubjectOutcome;
    file_get_attr(handle: Handle, bypass_cache?: boolean): FileAttrOutcome;
    file_set_attr(handle: Handle, attrs: FileAttrsPatch): SubjectOutcome;
    file_ioctl(handle: Handle, code: number, in_buf: Uint8Array, out_buf: Uint8Array): Err;

    // --- 目录 ---
    dir_enum(opts: DirEnumOptions): DirEnumOutcome;
    dir_create(volume: Handle, opts: DirCreateOptions): FileOpenOutcome;
    dir_remove(opts: DirRemoveOptions): SubjectOutcome;
    dir_rename(opts: RenameOptions): SubjectOutcome;
    dir_link(
      volume: Handle,
      target: Handle,
      parent: Handle,
      name: PathComponent,
      symbolic: boolean,
    ): Err;
    dir_set_program_folder(
      handle: Handle,
      is_program: boolean,
      propagate: boolean,
    ): SubjectOutcome;

    // --- 事务 / 持久化 ---
    txn_begin(volume: Handle, opts: TxnOptions): TxnBeginOutcome;
    txn_commit(txn: TxnId, sync: boolean): TxnCommitOutcome;
    txn_abort(txn: TxnId): Err;
    checkpoint(volume: Handle, opts: CheckpointOptions): ProgressOutcome;

    // --- 快照 / 子卷 ---
    snapshot_create(volume: Handle, opts: SnapshotCreateOptions): SnapshotCreateOutcome;
    snapshot_destroy(volume: Handle, id: SnapshotId): Err;
    snapshot_list(volume: Handle): SnapshotListOutcome;
    snapshot_clone(volume: Handle, opts: SnapshotCloneOptions): ProgressOutcome;
    subvol_create(volume: Handle, name: PathComponent, parent?: SubvolId): SubvolCreateOutcome;
    subvol_destroy(volume: Handle, id: SubvolId): Err;
    subvol_list(volume: Handle): SubvolListOutcome;

    // --- 维护 ---
    fs_check(volume: Handle, opts: FsCheckOptions): ProgressOutcome;
    defrag(volume: Handle, opts: DefragOptions): ProgressOutcome;
    compact(volume: Handle, opts: ReclaimOptions): ProgressOutcome;
    reclaim(volume: Handle, opts: ReclaimOptions): ProgressOutcome;
    event_drain(volume: Handle, opts: EventDrainOptions): EventDrainOutcome;
    event_ack(volume: Handle, seqs: Seq[]): Err;
    bad_sector_report(
      volume: Handle,
      lba: bigint,
      count: number,
      action: BadSectorAction,
    ): Err;
    device_health(volume: Handle): DeviceHealthOutcome;
    progress_query(volume: Handle, opcode: Opcode): ProgressOutcome;

    // --- 责任主体 ---
    subject_query(volume: Handle, subject: Subject): SubjectQueryOutcome;
    subject_gen_map(volume: Handle, since_seq: Seq): SubjectGenMapOutcome;
    subject_invalidate(volume: Handle, opts: SubjectInvalidateOptions): Err;
    subject_freeze(volume: Handle, subject: Subject): Err;
    subject_handover(volume: Handle, subject: Subject, target: Subject): Err;

    // --- 窗口 ---
    window_begin(volume: Handle, opts: WindowOptions): WindowBeginOutcome;
    window_commit(volume: Handle, window_id: number): WindowCommitOutcome;
    window_status(volume: Handle): WindowCommitOutcome;

    // --- 引导 ---
    boot_table_read(volume: Handle): BootTableOutcome;
    boot_handover(volume: Handle, opts: BootHandoverOptions): BootHandoverOutcome;
    boot_stage(volume: Handle): BootStage;

    // --- 数据面 ---
    batch_open(volume: Handle, opts: BatchBufferOpenOptions): BatchOpenOutcome;

    // --- 安全路径 ---
    safepath(): SafePath;

    // --- v1.2.0 尾部追加（MINOR）---
    // ⚠️ 必须追加在表尾：插到中间会移动其后所有成员的偏移 = 布局变更（MAJOR）。
    /** 卷格式化（Opcode.VolumeFormat）。不属 L4 安全路径。 */
    volume_format(opts: VolumeFormatOptions): VolumeFormatOutcome;
    // --- v1.3.0 尾部追加（MINOR）：**带卷**的事务形态 ---
    // ⚠️ 同前：必须追加在表尾；旧形态 txn_commit/txn_abort 保留不动
    //    （v1.8.0 起取消「延后」：旧形态语义 = 卷由 txn 句柄隐含，反查失败 ⇒ InvalidHandle）。
    txn_commit_ex(volume: Handle, txn: TxnId, sync: boolean): TxnCommitOutcome;
    txn_abort_ex(volume: Handle, txn: TxnId): Err;

    // --- v1.8.0 尾部追加（MINOR）：实现有、契约没有的两个面 ---
    /** TRIM/discard。不属 L4。设备不支持时 status = Ok 且 result.unsupported = true。 */
    discard(volume: Handle, opts: DiscardOptions): DiscardOutcome;
    /** 空闲空间枚举：分配器是空闲空间唯一权威的**对外证明面**。 */
    alloc_walk(volume: Handle, opts: AllocWalkOptions): AllocWalkOutcome;

    // --- v1.9.0 尾部追加（MINOR）：六族补全 ---
    stream_enum(volume: Handle, opts: StreamEnumOptions): StreamEnumOutcome;
    stream_remove(volume: Handle, file: Handle, stream_name: string): Err;
    extent_query(volume: Handle, opts: ExtentQueryOptions): ExtentQueryOutcome;
    quota_get(volume: Handle, subject: Subject): QuotaOutcome;
    quota_set(volume: Handle, quota: Quota): Err;
    send_begin(volume: Handle, opts: SendOptions): SendBeginOutcome;
    send_read(stream: Handle, chunk: SendChunk): Err;
    send_end(stream: Handle): Err;
    recv_stream(volume: Handle, opts: RecvOptions, stream_bytes: Uint8Array): RecvStreamOutcome;
    file_lock(volume: Handle, lock: LockRange): Err;
    file_unlock(volume: Handle, lock: LockRange): Err;
    place_hint(volume: Handle, hint: PlaceHint): Err;

    // --- v1.10.0 尾部追加（MINOR）---
    /** 带出参的 flush（R15）：驱动用它取 shards_written/device_barrier —— R-16 的现场证据。 */
    flush_ex(volume: Handle, sync: boolean): FlushOutcome;
    /** 按**主体**删除（R13）：按名字删会在「改名 + 同名重建」下删错对象。 */
    dir_remove_subject(volume: Handle, subject: Subject): Err;
    /** 轻量卷识别（B2a）：只读设备身份，不建卷上下文。 */
    volume_identify(device_desc: unknown, timeout_ms?: number): VolumeIdentifyOutcome;
    /** 关闭目录句柄（对称 file_close）：只释放槽，不改盘。 */
    dir_close(volume: Handle, dir: Handle): Err;
    /** 按 file_id 取属性（不开句柄、零写）；file_id = 0n ⇒ 根目录属性。 */
    file_query(volume: Handle, file_id: FileId): FileAttrOutcome;
    /** v1.13.0：取内核专用子表（与 safepath() 同形）。**只有内核/薄层宿主用**。 */
    kernel(): KernelApi;
  }

  /** v1.13.0：内核专用子表。**可以带自己的枚举与结构**——不把 70/50/40 的内部布局塞进主表。
   *  v1.14.0→v1.19.0 分批追加；**B2b 清单（PROGRESS §4.2 / 交接 §14.4）已收齐**：
   *  槽 4 + name_fold_eq + cluster_is_bad + 分配器 11 + geometry_default + path_resolve
   *  + 日志 5（ctx_bytes / open_ex / close_ex / head_write_ex / head_read_ex / attach_storage_ex）。
   *  唯一的非「符号直连」成员 = `journal_attach_storage_ex`（配置展开在 05 装配层，只有一处）。 */
  interface KernelApi {
    slots_attach(ctx: unknown, slots: unknown, capacity: number): void;
    /** 槽句柄不透明；未对齐/跨卷/魔数不符一律返回 null。 */
    slot_of(handle: Handle, volume: Handle): unknown | null;
    slot_alloc(volume: Handle, kind: number, subject: Subject, cluster: bigint): unknown | null;
    slot_free(slot: unknown): void;
    /** 大小写折叠比较，1 = 相等（驱动别自己实现第二套折叠规则）。 */
    name_fold_eq(a: string, b: string): number;
    /** ⚠️ 返回 1 只表示「已知坏」；0 **不等于**「这一簇是好的」。 */
    cluster_is_bad(handle: Handle, cluster: bigint): { status: Err; bad: boolean };

    // ── v1.15.0：分配器 11 个（ctx 不透明 void*，返回 stfs_kernel_blk_status_t 原值不做映射）──
    blk_alloc_ctx_bytes(opt: KernelBlkAllocOptions): bigint;
    blk_alloc_init(ctx: unknown, opt: KernelBlkAllocOptions): number;
    blk_alloc_note_extent(ctx: unknown, first_cluster: bigint, cluster_count: bigint): number;
    blk_alloc_seal(ctx: unknown): number;
    blk_alloc_reserve(ctx: unknown, cluster_count: bigint, purpose: number): { status: number; first_cluster: bigint };
    blk_alloc_release(ctx: unknown, first_cluster: bigint, cluster_count: bigint): number;
    blk_alloc_states(ctx: unknown, first_cluster: bigint, count: number): { status: number; states: number[] };
    blk_alloc_space(ctx: unknown): { status: number; used_clusters: bigint; total_clusters: bigint };
    blk_alloc_diag(ctx: unknown): { status: number; diag: KernelBlkAllocDiag };
    blk_alloc_hold(ctx: unknown, first_cluster: bigint, cluster_count: bigint, purpose: number): number;
    blk_alloc_unhold(ctx: unknown, first_cluster: bigint, cluster_count: bigint): number;

    // ── v1.16.0：存储面引导几何 + 路径解析 ──
    geometry_default(partition_sectors: bigint, cluster_size: number): { status: Err; geometry: KernelStGeometry };
    /** 驱动把 Win32 路径原样交给它，**别自己分段**（分段规则只有一份实现点）。 */
    path_resolve(volume: Handle, base: Handle, path: string): { status: Err; result: KernelPathResolveResult };

    // ── v1.17.0：日志（不透明 ctx 的 `_ex` 形态）──
    journal_ctx_bytes(cluster_size: number): number;
    journal_open_ex(jctx_mem: unknown, jctx_bytes: number, opts: KernelJournalOpenOptions): { status: Err; root_cluster: bigint; payload_bytes: number };
    journal_close_ex(jctx_mem: unknown): void;
    journal_head_write_ex(jctx_mem: unknown, log_cluster: bigint, head: Uint8Array): Err;
    journal_head_read_ex(jctx_mem: unknown, log_cluster: bigint, head_bytes: number): { status: Err; head: Uint8Array; prefix: KernelJournalHeadPrefix };

    // ── v1.19.0：日志 1/6（无需上下文的那个）+ 6/6（30 存储配置）──
    /** 在调用方缓冲里造一个空日志区的头记录（含 CRC，不落盘）。驱动「全新卷首挂」走这条。 */
    journal_head_init(head: Uint8Array, init: KernelJournalHeadInitOptions): Err;

    // ── v1.19.0：日志 6/6 —— 把 30 的**存储配置**装进不透明日志块（必须在 open_ex 之前）──
    /** 吃 `KernelStConfig`（**可配子集**）而不是 30 的 `stfs_st_context_t`（后者把调用方配置
     *  与 open 填充混在一个结构里）。展开只有一处实现点：05 装配层适配器。 */
    journal_attach_storage_ex(jctx_mem: unknown, jctx_bytes: number, st_cfg: KernelStConfig): Err;

    // ── v1.21.0：S.M.A.R.T. 周期采样（裁定 2 的接线口）──
    /** 只有两参（没有 policy）：驱动永远传 NULL，而把 30 的 policy 类型搬进契约 = 又把一个 30 类型变成 ABI。
     *  `handle` 是 40 上下文里的 `stfs_handle_t storage_handle`；`out` 是 API 自己的 `DeviceHealth`。 */
    smart_poll(handle: Handle, out: DeviceHealth): Err;
  }

  /** v1.19.0：30 的 S.M.A.R.T. 属性（POD 抄写）。 */
  interface KernelStSmartAttr { id: number; sem: number; raw: bigint; }

  /** v1.19.0：30 的宿主胶水（布局镜像；回调 NULL = 对应能力不可用，且必须**可见地**降级）。 */
  interface KernelStHostFns {
    cookie: unknown;
    smart_read: ((cookie: unknown, attrs: KernelStSmartAttr[], capacity: number, count: number[]) => Err) | null;
    barrier: ((cookie: unknown, sync: number, timeout_ms: number) => Err) | null;
    event_notify: ((cookie: unknown, kind: number, subject: Subject, offset: bigint, length: bigint) => Err) | null;
  }

  /** v1.19.0：30 的**存储配置** —— `stfs_st_context_t` 的「调用方必须给」子集，
   *  **不是**它的镜像（open 填充的运行时不变量一个都不在其中，所以尺寸本来就不同）。 */
  interface KernelStConfig {
    flags: number;
    device: Handle;
    cluster_size: number;
    io_timeout_ms: number;
    max_depth: number;
    partition_sectors: bigint;
    geometry: KernelStGeometry;
    host: KernelStHostFns;
    cache_slots: number;
    cache_memory: unknown | null;
    cluster_scratch: unknown | null;
    cluster_scratch_bytes: number;
  }

  interface KernelJournalHeadPrefix {
    magic: number; format_version: number; prefix_bytes: number;
    folder_id: number; parent_folder_id: number; parent_slot: number;
    log_clusters: number; entry_area_off: number; entry_stride: number;
    entry_capacity: number; entry_count: number; entry_area_clusters: number;
    data_cluster: number; data_clusters: number; layer: number; flags: number;
    head_bytes: number; generation: bigint;
  }

  /** 内核侧日志打开选项（抄写自 50，带 stfs_kernel_ 前缀）。 */
  interface KernelJournalOpenOptions {
    flags: number;
    cluster_size: number;
    consent_degrade: number;
    root_cluster: bigint;
    meta_handle: Handle;
  }

  /** v1.19.0：头记录构造参数（抄写自 50，不落盘）。 */
  interface KernelJournalHeadInitOptions {
    layer: number;
    folder_id: number;
    parent_folder_id: number;
    parent_slot: number;
    log_clusters: number;
    entry_area_clusters: number;
    data_cluster: number;
    data_clusters: number;
    flags: number;
    generation: bigint;
  }

  interface KernelStSegment { start_lba: bigint; sectors: bigint; }
  interface KernelStGeometry {
    cluster_size: number;
    segment_count: number;
    bitmap_sectors: number;
    segments: KernelStSegment[];
    bitmap_lba: bigint;
    partition_sectors: bigint;
  }
  interface KernelPathResolveResult {
    components: number;
    missing_index: number;
    missing_is_leaf: number;
  }

  /** 内核侧分配器选项（抄写自 70，带 stfs_kernel_ 前缀；一致性由 test_kernel_types.c 保证）。 */
  interface KernelBlkAllocOptions {
    total_clusters: bigint;
    first_cluster: bigint;
    cluster_size: number;
    scratch: Uint8Array;
    scratch_bytes: number;
    flags: number;
    rebuild_epoch: bigint;
  }
  interface KernelBlkAllocDiag {
    sealed: number;
    rebuild_epoch: bigint;
    total_clusters: bigint;
    used_clusters: bigint;
    free_clusters: bigint;
    held_clusters: bigint;
    degraded_no_bad: number;
    flags_seen: number;
  }

  /** v1.10.0：卷身份（VolumeIdentify 的出参）。不建上下文、不分配、不取句柄。
   *  三态：is_stfs=1 是我的卷；0 = 不是我的卷（**不是错误**，status=Ok）；CORRUPT = 是我的但坏了。 */
  interface VolumeIdentity {
    is_stfs: boolean;
    uuid: Uint8Array;
    cluster_size: number;
    format_version_disk: number;
    format_version_storage: number;
    format_version_meta: number;
    format_version_journal: number;
    vol_attrs: bigint;
    total_sectors: bigint;
  }
  interface VolumeIdentifyOutcome {
    status: Err;
    identity: VolumeIdentity;
  }

  /** v1.10.0：flush_ex 的结果。 */
  interface FlushResult {
    shards_written: number;
    /** true = 已下发设备屏障。 */
    device_barrier: boolean;
    bytes_flushed: bigint;
  }
  interface FlushOutcome {
    status: Err;
    result: FlushResult;
  }

  // --- 结果封装：统一携带 status 与受影响主体，便于缓存精确裁剪 ---

  interface VolumeOpenResult {
    status: Err;
    volume: Handle;
    info: VolumeInfo;
  }
  interface SubjectOutcome {
    status: Err;
    affected: Subject[];
  }
  interface FileOpenOutcome {
    status: Err;
    result: OpenResult;
  }
  interface FileReadOutcome {
    status: Err;
    result: ReadResult;
  }
  interface FileWriteOutcome {
    status: Err;
    result: WriteResult;
  }
  interface FileAttrOutcome {
    status: Err;
    attrs: FileAttrs;
  }
  interface DirEnumOutcome {
    status: Err;
    result: DirEnumResult;
  }
  interface TxnBeginOutcome {
    status: Err;
    txn: TxnId;
  }
  interface TxnCommitOutcome {
    status: Err;
    commit_seq: Seq;
    affected: Subject[];
  }
  interface ProgressOutcome {
    status: Err;
    progress: Progress;
  }
  interface SnapshotCreateOutcome {
    status: Err;
    id: SnapshotId;
  }
  interface SnapshotListOutcome {
    status: Err;
    ids: SnapshotId[];
  }
  interface SubvolCreateOutcome {
    status: Err;
    id: SubvolId;
  }
  interface SubvolListOutcome {
    status: Err;
    ids: SubvolId[];
  }
  interface EventDrainOutcome {
    status: Err;
    result: EventDrainResult;
  }
  interface DeviceHealthOutcome {
    status: Err;
    health: DeviceHealth;
  }
  interface SubjectQueryOutcome {
    status: Err;
    result: SubjectQueryResult;
  }
  interface SubjectGenMapOutcome {
    status: Err;
    maps: SubjectMap[];
  }
  interface WindowBeginOutcome {
    status: Err;
    window_id: number;
  }
  interface WindowCommitOutcome {
    status: Err;
    result: WindowResult;
  }
  interface BootTableOutcome {
    status: Err;
    result: SafeBootTableResult;
  }
  interface BootHandoverOutcome {
    status: Err;
    result: BootHandoverResult;
  }
  interface BatchOpenOutcome {
    status: Err;
    buffer: BatchBuffer;
  }

  /** file_set_attr 的增量补丁：仅提供的字段被修改。 */
  interface FileAttrsPatch {
    size_bytes?: bigint;
    compression?: Compression;
    encryption?: Encryption;
    created_ns?: bigint;
    modified_ns?: bigint;
    accessed_ns?: bigint;
    ntfs_attrs?: number;
    /** 显式覆盖自动类型识别。 */
    class?: FileClass;
  }

  // ==========================================================================
  // 16. 库入口
  // ==========================================================================

  /**
   * 取得接口表。
   *
   * C 侧：`stfs_status_t stfs_query_interface(uint16_t major, uint16_t minor, const stfs_api_v1 **out);`
   *
   * 当 (major, minor) 不受支持时返回 `Err.AbiMismatch` 并**保持 \*out 不变**。
   */
  function query_interface(major: number, minor: number): QueryInterfaceOutcome;

  /** 取得实现信息（不依赖任何卷句柄，可在挂载前调用）。 */
  function library_info(): LibraryInfo;

  interface QueryInterfaceOutcome {
    status: Err;
    api: Api | null;
  }
}

export = Stfs;
export as namespace Stfs;
