/*
 * verify_layout.c — StFS 头文件 ABI 验证
 *
 * 目的：
 *   1. 让 stfs.h 中的 STFS_STATIC_ASSERT 真正被编译器求值（布局漂移即编译失败）。
 *   2. 打印关键结构体的大小与对齐，以及关键常量，供机械核对。
 *   3. 验证本头文件是自包含的（不依赖调用方的任何前置 include）。
 *
 * 编译： zig cc -std=c11 -Wall -Wextra -Werror verify_layout.c -o verify_layout
 * 运行： ./verify_layout
 */

#include <stdio.h>
#include "stfs.h"

/* 额外断言：把"契约"变成编译期事实，而不是文档里的一句话。 */
STFS_STATIC_ASSERT(STFS_SAFEPATH_IO_TIMEOUT_MS == 100, "超时契约必须为 100ms");
STFS_STATIC_ASSERT(STFS_SAFEPATH_MAX_DEPTH == 16, "深度契约必须为 16");
STFS_STATIC_ASSERT(STFS_SAFEPATH_EVENT_SIZE == 64, "事件记录必须定长 64B");
STFS_STATIC_ASSERT(STFS_RING_PAYLOAD_MAX == 3968, "槽位载荷上限必须为 3968B");
STFS_STATIC_ASSERT(STFS_ABI_MAJOR == 1, "ABI 主版本必须为 1");

/* 魔数必须与 ASCII 字面量一致（防止手改常量导致格式不兼容）。 */
STFS_STATIC_ASSERT(STFS_ENVELOPE_MAGIC == UINT64_C(0x31564E4553465453), "信封魔数");
STFS_STATIC_ASSERT(STFS_RING_MAGIC == UINT64_C(0x3146554253465453), "ring 魔数");
STFS_STATIC_ASSERT(STFS_BOOT_TABLE_MAGIC == UINT64_C(0x3142544253465453), "引导表魔数");

/* 错误码必须在负值域且两两不同，避免 ABI 冲突。 */
STFS_STATIC_ASSERT(STFS_OK == 0, "成功码必须为 0");
STFS_STATIC_ASSERT(STFS_ERR_INTEGRITY_UNCERTAIN < 0, "错误码必须是负值");
STFS_STATIC_ASSERT(STFS_ERR_SAFEPATH_APPEND_UNCERTAIN != STFS_ERR_INTEGRITY_UNCERTAIN,
                   "两种'完整性不确定'必须可区分");

/* 事件优先级约定：低位为 1 即高优先。 */
STFS_STATIC_ASSERT(STFS_EVENT_IS_HIGH_PRIORITY(STFS_EVENT_QUICK_RETRY_SUPPLEMENT_PENDING),
                   "快速重试补充必须是高优先");
STFS_STATIC_ASSERT(STFS_EVENT_IS_HIGH_PRIORITY(STFS_EVENT_APPEND_UNCERTAIN_PENDING),
                   "追加不确定补充必须是高优先");
STFS_STATIC_ASSERT(!STFS_EVENT_IS_HIGH_PRIORITY(STFS_EVENT_RESERVE_RECLAIM_PENDING),
                   "预留回收不应是高优先");
STFS_STATIC_ASSERT(!STFS_EVENT_IS_HIGH_PRIORITY(STFS_EVENT_DEFRAG_PENDING),
                   "块级整理不应是高优先");

#define SHOW(t) printf("  %-34s size=%-4zu align=%zu\n", #t, sizeof(t), _Alignof(t))

int main(void) {
    printf("StFS ABI %u.%u  api=%s\n", STFS_ABI_MAJOR, STFS_ABI_MINOR, STFS_API_VERSION);
    printf("sizeof(void*)=%zu\n\n", sizeof(void *));

    printf("[核心]\n");
    SHOW(stfs_id_version_t);
    SHOW(stfs_subject_t);
    SHOW(stfs_subject_map_t);
    SHOW(stfs_envelope_t);
    SHOW(stfs_reply_head_t);
    SHOW(stfs_ring_header_t);
    SHOW(stfs_ring_slot_t);

    printf("\n[控制面]\n");
    SHOW(stfs_volume_open_options_t);
    SHOW(stfs_volume_info_t);
    /* v1.2.0 新增：卷格式化（STFS_OP_VOLUME_FORMAT）的选项与结果 */
    SHOW(stfs_volume_format_options_t);
    SHOW(stfs_volume_format_result_t);
    SHOW(stfs_file_open_options_t);
    SHOW(stfs_file_attrs_t);
    SHOW(stfs_file_attrs_patch_t);
    SHOW(stfs_buffer_segment_t);
    SHOW(stfs_cursor_t);
    SHOW(stfs_read_options_t);
    SHOW(stfs_read_result_t);
    SHOW(stfs_write_options_t);
    SHOW(stfs_write_result_t);
    SHOW(stfs_dir_entry_t);
    SHOW(stfs_dir_enum_options_t);
    SHOW(stfs_dir_enum_result_t);
    SHOW(stfs_rename_options_t);
    SHOW(stfs_progress_t);

    printf("\n[主体/窗口/事件]\n");
    SHOW(stfs_subject_map_t);
    SHOW(stfs_subject_query_result_t);
    SHOW(stfs_subject_invalidate_options_t);
    SHOW(stfs_window_options_t);
    SHOW(stfs_window_result_t);
    SHOW(stfs_deferred_event_t);
    SHOW(stfs_event_drain_options_t);
    SHOW(stfs_event_drain_result_t);

    printf("\n[安全路径 / 引导]\n");
    SHOW(stfs_safe_context_t);
    SHOW(stfs_safe_sector_options_t);
    SHOW(stfs_safe_io_result_t);
    SHOW(stfs_safe_ledger_result_t);
    SHOW(stfs_safe_boot_entry_t);
    SHOW(stfs_safe_boot_table_result_t);
    SHOW(stfs_safe_event_append_options_t);
    SHOW(stfs_safe_event_append_result_t);
    SHOW(stfs_safepath_v1_t);
    SHOW(stfs_boot_handover_options_t);
    SHOW(stfs_boot_handover_result_t);

    printf("\n[库]\n");
    SHOW(stfs_library_info_t);
    SHOW(stfs_api_v1_t);

    printf("\n[常量]\n");
    printf("  STFS_SAFEPATH_IO_TIMEOUT_MS = %u\n", STFS_SAFEPATH_IO_TIMEOUT_MS);
    printf("  STFS_SAFEPATH_MAX_DEPTH     = %u\n", STFS_SAFEPATH_MAX_DEPTH);
    printf("  STFS_RING_SLOT_SIZE         = %u\n", STFS_RING_SLOT_SIZE);
    printf("  STFS_RING_PAYLOAD_MAX       = %u\n", STFS_RING_PAYLOAD_MAX);
    printf("  STFS_ENVELOPE_MAGIC         = 0x%016llX\n",
           (unsigned long long)STFS_ENVELOPE_MAGIC);
    printf("  STFS_RING_MAGIC             = 0x%016llX\n",
           (unsigned long long)STFS_RING_MAGIC);
    printf("  STFS_BOOT_TABLE_MAGIC       = 0x%016llX\n",
           (unsigned long long)STFS_BOOT_TABLE_MAGIC);

    printf("\n所有静态断言通过。\n");
    return 0;
}
