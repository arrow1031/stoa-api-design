/**
 * type-consumer.ts — index.d.ts 的类型检查消费者
 *
 * 目的：验证绑定层类型声明能被**真实代码**使用，而不只是"看起来合理"。
 * 该文件不需要运行，只需通过 `tsc --noEmit`。
 */

import Stfs = require("../../index");

/** 便捷别名，模拟绑定层的常见用法。 */
type Err = Stfs.Err;
type Handle = Stfs.Handle;
type Subject = Stfs.Subject;
type Api = Stfs.Api;

/** 1. 规范常量必须可作为字面量类型参与编译期判断。 */
const timeout: 100 = Stfs.STFS_SAFEPATH_IO_TIMEOUT_MS;
const maxDepth: 16 = Stfs.STFS_SAFEPATH_MAX_DEPTH;
const slotSize: 4096 = Stfs.STFS_RING_SLOT_SIZE;
const payloadMax: 3968 = Stfs.STFS_RING_PAYLOAD_MAX;

/** 2. 魔数必须可在 bigint 上下文中使用。 */
const envelopeMagic: bigint = Stfs.STFS_ENVELOPE_MAGIC;
const ringMagic: bigint = Stfs.STFS_RING_MAGIC;
const bootMagic: bigint = Stfs.STFS_BOOT_TABLE_MAGIC;

/** 3. 错误码判定：三种"失败"必须可区分。 */
function classify(e: Err): "retryable" | "discard" | "uncertain" {
  switch (e) {
    case Stfs.Err.IntegrityUncertain:
    case Stfs.Err.SafePathAppendUncertain:
      // 数据已写入但完整性不确定 —— 绝不可重试
      return "uncertain";
    case Stfs.Err.Corrupt:
      return "discard";
    default:
      return "retryable";
  }
}

/** 4. 两段式写入结果必须能表达"声明已重试"。 */
function writeOutcome(rc: Err, r: Stfs.SafeIoResult): string {
  if (rc === Stfs.Err.SafePathQuickRetryDone) {
    return r.quick_retry_succeeded
      ? `快速重试成功，补充工作已登记=${r.supplement_registered}`
      : "快速重试失败（终局）";
  }
  return rc === Stfs.Err.Ok ? "首次即成功" : "终局失败";
}

/** 5. 事件高优先约定必须可用。 */
const HIGH_PRIORITY: Stfs.EventKind[] = [Stfs.EventKind.QuickRetrySupplementPending];
const LOW_PRIORITY: Stfs.EventKind[] = [Stfs.EventKind.DefragPending];

/** 6. 责任主体必须可用于构造缓存键。 */
function subjectKey(s: Subject): string {
  return `${s.kind}:${s.a}:${s.b}:${s.gen}`;
}

/** 7. 主体生命周期必须覆盖冻结语义。 */
function canAcceptWrite(state: Stfs.SubjectState): boolean {
  return state === Stfs.SubjectState.Active || state === Stfs.SubjectState.Converting;
}

/** 8. 能力位与卷属性位必须分属两个不同的域（不可混用）。 */
function describeCaps(caps: Stfs.ImplCap, attrs: Stfs.VolAttr): string {
  const hasBootCapability = (caps & Stfs.ImplCap.Boot) !== 0;      // 实现属性
  const volumeIsBootable = (attrs & Stfs.VolAttr.Bootable) !== 0;  // 卷属性
  return `实现具备引导能力=${hasBootCapability} 此卷可引导=${volumeIsBootable}`;
}

/** 9. 接口表形态：所有平面必须可达。 */
function useApi(api: Api, volume: Handle): void {
  const info: Stfs.VolumeInfo = api.volume_query(volume);
  void info;

  const opened: Stfs.VolumeOpenResult = api.volume_open({
    device: "\\\\.\\PhysicalDrive1",
    flags: Stfs.MountFlag.ReadOnly,
    features: Stfs.VolFeature.Compression | Stfs.VolFeature.AutoDefrag,
    cluster_size: 4096,
  });
  if (opened.status === Stfs.Err.Ok) {
    void opened.info.vol_attrs;
    void opened.info.features_ignored; // 降级必须可见
  }

  const f: Stfs.FileOpenOutcome = api.file_open(volume, {
    path: "/games/app/main.exe" as Stfs.NormalizedPath,
    access: Stfs.Access.Read | Stfs.Access.Execute,
    share: Stfs.Share.All,
    flags: Stfs.FileFlag.NoFollow,
  });
  if (f.status === Stfs.Err.Ok) {
    void subjectKey(f.result.subject);
    void f.result.cache_hit;
  }

  const r: Stfs.FileReadOutcome = api.file_read({
    handle: 1 as Handle,
    offset: 0n,
    segments: [{ offset: 0, length: 4096 }],
    verify: Stfs.VerifyMode.Crc32cAndRepair,
  });
  if (r.status === Stfs.Err.Ok) {
    void r.result.affected.map(subjectKey);
  }

  const w: Stfs.FileWriteOutcome = api.file_write({
    handle: 1 as Handle,
    offset: 0n,
    segments: [{ offset: 0, length: 512 }],
    mode: Stfs.WriteMode.AllowMigration,
  });
  if (w.status === Stfs.Err.Ok) {
    void w.result.migrated;
    void subjectKey(w.result.new_subject);
  }

  const drained: Stfs.EventDrainOutcome = api.event_drain(volume, {
    max_events: 64,
    high_priority_only: true,
  });
  if (drained.status === Stfs.Err.Ok) {
    void drained.result.high_priority_backlog; // 高优先积压可观察
  }

  const win: Stfs.WindowCommitOutcome = api.window_commit(volume, 7);
  if (win.status === Stfs.Err.Ok) {
    // 空窗口必须是完全无操作
    if (win.result.handed_over_count === 0) {
      void win.result.mutated_subjects.length;
    }
  }

  const batch: Stfs.BatchOpenOutcome = api.batch_open(volume, { capacity: 1024 });
  if (batch.status === Stfs.Err.Ok) {
    const buf: Stfs.BatchBuffer = batch.buffer;
    void buf.outstanding();
  }
}

/** 10. 安全路径必须只暴露 L0+L1 对应操作。 */
function useSafePath(api: Api): void {
  const sp: Stfs.SafePath = api.safepath();
  const ctx: Stfs.SafeContext = {
    device: 1 as Handle,
    cluster_size: 4096,
    io_timeout_ms: Stfs.STFS_SAFEPATH_IO_TIMEOUT_MS,
    max_depth: Stfs.STFS_SAFEPATH_MAX_DEPTH,
  };
  const out: Stfs.SafeIoResult = sp.sector_write(ctx, {
    lba: 2048n,
    count: 8,
    buf: new Uint8Array(8 * 512),
  });
  void writeOutcome(Stfs.Err.Ok, out);
}

/** 11. 引导阶段必须能表达"本卷不承担引导"。 */
function bootStageName(s: Stfs.BootStage): string {
  switch (s) {
    case Stfs.BootStage.NotBootVolume:
      return "数据盘：引导流程不参与";
    case Stfs.BootStage.Firmware:
      return "阶段一：UEFI 固件（EFI 驱动只读）";
    case Stfs.BootStage.KernelInit:
      return "阶段二：EFI 驱动保留为只读转发层";
    case Stfs.BootStage.AdvancedDriver:
      return "阶段三：高级驱动为权威方";
    default: {
      // 穷尽性检查：新增阶段时此赋值会编译失败
      const exhaustive: never = s;
      return `未知阶段 ${String(exhaustive)}`;
    }
  }
}

/** 12. 局部更新补丁：只提供的字段被修改。 */
const patch: Stfs.FileAttrsPatch = {
  compression: Stfs.Compression.Zstd,
  modified_ns: 0n,
};

/** 避免未使用告警（本文件仅用于类型检查）。 */
export const _typeCheckSurface = {
  timeout, maxDepth, slotSize, payloadMax,
  envelopeMagic, ringMagic, bootMagic,
  classify, writeOutcome, HIGH_PRIORITY, LOW_PRIORITY,
  subjectKey, canAcceptWrite, describeCaps, useApi, useSafePath,
  bootStageName, patch,
};
