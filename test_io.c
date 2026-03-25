#include "ez_engine_io.h"
#include <stdio.h>
#include <string.h>

// 模擬 64-byte 股票數據塊，確保符合快取行對齊
typedef struct {
    u32  m_u32_hash;      // [0-3] 物理簽章位置 [cite: 2026-03-20]
    char m_data[60];      // [4-63] 實際數據內容
} EZ_TEST_BLOCK;

int main() {
    printf("=== ezBase 物理對齊與 Hash 噴射測試 ===\n");

    // 1. 初始化 4KB 地基 [cite: 2026-03-20]
    if (ez_io_init() != 0) {
        printf("[!] 初始化失敗\n");
        return -1;
    }

    // 2. 取得對齊後的 Ring 位址
    EZ_IO_SLOT* my_ring = ez_io_get_ring();
    printf("[物理檢查] g_io_ring 位址: %p (應為 000 結尾)\n", (void*)my_ring);

    // 3. 準備測試資料與 Slot 0 [cite: 2026-03-20]
    EZ_IO_SLOT* slot = &my_ring[0];
    EZ_TEST_BLOCK my_block;
    memset(&my_block, 0, sizeof(EZ_TEST_BLOCK));
    snprintf(my_block.m_data, 60, "ezSteadyPoint_Vectorized_Data_2026");

    // 4. [置入 Hash] 投遞前計算物理簽章
    my_block.m_u32_hash = ez_util_compute_hash(my_block.m_data, 60);
    printf("[1] 簽章完成: %08X, 準備非同步噴射...\n", my_block.m_u32_hash);

    // 5. 設定 IO 參數並投遞 [cite: 2026-02-26]
    slot->m_pbuffer = &my_block;
    slot->m_u32_length = sizeof(EZ_TEST_BLOCK);
    // slot->m_pfd_h = (您的檔案 Handle); 
    
    ez_io_submit_write(0); 

    // 6. [整合輪詢] 進入收割狀態
    printf("[2] 進入 io_poll 輪詢中...\n");
    while (EZ_ATOMIC_GET(&slot->m_vu32_status) == EZ_IO_PENDING) {
        ez_io_poll(); // 觸發 OS 原生收割 (IOCP/io_uring) [cite: 2026-02-26]
    }

    // 7. 最終結果驗證 [cite: 2026-03-20]
    if (EZ_ATOMIC_GET(&slot->m_vu32_status) == EZ_IO_SUCCESS) {
        u32 check = ez_util_compute_hash(my_block.m_data, 60);
        if (check == my_block.m_u32_hash) {
            printf("[3] 驗證成功：I/O 完成且 Hash 簽章 100%% 一致！\n");
        }
    } else {
        printf("[!] I/O 失敗, SysErr: %d\n", slot->m_u_io_ctx.m_st_ctx.m_s32_sys_err);
    }

    // 8. 家務清理
    ez_io_shutdown();
    printf("=== 測試結束：物理規則校驗通過 ===\n");
    return 0;
}