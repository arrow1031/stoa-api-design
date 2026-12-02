/*
 * verify_align.c — 全量对齐与 C/C++ 双语言可编译性验证
 *
 * 目的：
 *   1. 断言**每一个**跨 ABI 边界结构体都是 8 字节对齐（一条规则，无例外）。
 *   2. 断言 ring 相关结构体的布局常量使 4096 字节槽位恰好成立。
 *   3. 该文件同时以 C11 与 C++17 编译，确认头文件双语言可用。
 */

#include <stdio.h>
#include "stfs.h"

/* 对齐运算符的可移植写法：C 用 _Alignof，C++ 用 alignof。
 * 只写 _Alignof 会在 g++ -std=c++17 下编译失败（C++ 没有这个拼写）——
 * 而本仓对外承诺"C++17 可编译性"，所以这条必须按语言分支，不能靠编译器扩展。 */
#if defined(__cplusplus)
#  define STFS_ALIGNOF(t) alignof(t)
#else
#  define STFS_ALIGNOF(t) _Alignof(t)
#endif

/* 用一个宏把"所有结构体都必须 8 字节对齐"变成可机械核对的清单。 */
#define MUST_ALIGN8(t) \
    STFS_STATIC_ASSERT(STFS_ALIGNOF(t) == 8, #t " 必须为 8 字节对齐"); \
    STFS_STATIC_ASSERT(sizeof(t) % 8 == 0, #t " 大小必须是 8 的整数倍")

MUST_ALIGN8(stfs_id_version_t);
MUST_ALIGN8(stfs_subject_t);
MUST_ALIGN8(stfs_subject_map_t);
MUST_ALIGN8(stfs_envelope_t);
MUST_ALIGN8(stfs_reply_head_t);
MUST_ALIGN8(stfs_ring_header_t);
MUST_ALIGN8(stfs_ring_slot_t);
MUST_ALIGN8(stfs_volume_open_options_t);
MUST_ALIGN8(stfs_volume_info_t);
MUST_ALIGN8(stfs_buffer_segment_t);
MUST_ALIGN8(stfs_cursor_t);
MUST_ALIGN8(stfs_file_open_options_t);
MUST_ALIGN8(stfs_file_attrs_t);
MUST_ALIGN8(stfs_file_attrs_patch_t);
MUST_ALIGN8(stfs_read_options_t);
MUST_ALIGN8(stfs_read_result_t);
MUST_ALIGN8(stfs_write_options_t);
MUST_ALIGN8(stfs_write_result_t);
MUST_ALIGN8(stfs_dir_entry_t);
MUST_ALIGN8(stfs_dir_enum_options_t);
MUST_ALIGN8(stfs_dir_enum_result_t);
MUST_ALIGN8(stfs_rename_options_t);
MUST_ALIGN8(stfs_checkpoint_options_t);
MUST_ALIGN8(stfs_progress_t);
MUST_ALIGN8(stfs_fscheck_options_t);
MUST_ALIGN8(stfs_reclaim_options_t);
MUST_ALIGN8(stfs_defrag_options_t);
MUST_ALIGN8(stfs_deferred_event_t);
MUST_ALIGN8(stfs_event_drain_options_t);
MUST_ALIGN8(stfs_event_drain_result_t);
MUST_ALIGN8(stfs_subject_query_result_t);
MUST_ALIGN8(stfs_subject_invalidate_options_t);
MUST_ALIGN8(stfs_window_options_t);
MUST_ALIGN8(stfs_window_result_t);
MUST_ALIGN8(stfs_safe_context_t);
MUST_ALIGN8(stfs_safe_sector_options_t);
MUST_ALIGN8(stfs_safe_io_result_t);
MUST_ALIGN8(stfs_safe_ledger_result_t);
MUST_ALIGN8(stfs_safe_boot_entry_t);
MUST_ALIGN8(stfs_safe_boot_table_result_t);
MUST_ALIGN8(stfs_safe_event_append_options_t);
MUST_ALIGN8(stfs_safe_event_append_result_t);
MUST_ALIGN8(stfs_safepath_v1_t);
MUST_ALIGN8(stfs_boot_handover_options_t);
MUST_ALIGN8(stfs_boot_handover_result_t);
MUST_ALIGN8(stfs_device_health_t);
MUST_ALIGN8(stfs_library_info_t);
MUST_ALIGN8(stfs_api_v1_t);

/* 槽位布局的自洽性：头部 + 载荷 = 槽位总大小。 */
STFS_STATIC_ASSERT(sizeof(stfs_ring_slot_t) + STFS_RING_PAYLOAD_MAX == STFS_RING_SLOT_SIZE,
                   "槽位头部 + 载荷必须恰好等于槽位总大小");
STFS_STATIC_ASSERT(STFS_RING_SLOT_SIZE % 4096 == 0,
                   "槽位大小必须是整页的整数倍（便于按页映射）");
STFS_STATIC_ASSERT(sizeof(stfs_ring_header_t) % 64 == 0,
                   "ring 头部应占据整数个缓存行");
/* 槽位数组的步长必须等于槽位大小，否则生产者/消费者会错位。 */
STFS_STATIC_ASSERT(STFS_RING_SLOT_SIZE % STFS_ALIGNOF(stfs_ring_slot_t) == 0,
                   "槽位大小必须能被槽位对齐整除（否则数组步长错位）");

/* 契约常量与结构体数组容量的一致性。 */
STFS_STATIC_ASSERT(sizeof(((stfs_safe_boot_table_result_t *)0)->entries) /
                       sizeof(stfs_safe_boot_entry_t) == 4,
                   "引导文件表必须恰好 4 个条目");

#if defined(_MSC_VER)
/* MSVC 对常量条件发 C4127；这里的 if 是**有意**的运行期兜底（防编译器把断言优化掉），
 * 在 /W4 /WX 下必须显式豁免，否则 MSVC 与 GCC 两套工具链的结论不一致。 */
#  pragma warning(push)
#  pragma warning(disable: 4127)
#endif

int main(void) {
    /* 运行期再核一次关键不变量，防止编译器在极端下优化掉断言。 */
    if (STFS_ALIGNOF(stfs_ring_slot_t) != 8) { return 1; }
    if (sizeof(stfs_ring_slot_t) != 128) { return 2; }
    if (sizeof(stfs_api_v1_t) == 0) { return 3; }
    printf("对齐与布局自洽性验证通过（%s）\n",
#ifdef __cplusplus
           "C++"
#else
           "C"
#endif
    );
    return 0;
}

#if defined(_MSC_VER)
#  pragma warning(pop)
#endif
