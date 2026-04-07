#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h"
#include <stdio.h>
#include <string.h>
#include "sha256.h"  // <--- 改用您專案內部的輕量實作，不再找 openssl

u64 _ez_internal_compute_fdt_hash_from_header(const EZ_HEADER* hdr) {
    if (!hdr || hdr->field_count == 0) return EZ_INVALID_HASH;

    u64 hash = 0xcbf29ce484222325ULL; // FNV offset basis

    for (u32 i = 0; i < hdr->field_count && i < EZ_MAX_FDT_NODES; i++) {
        const EZ_FIELD_NODE* node = &hdr->fdt_pool[i]; //

        /* DNA 提取：跳過 name[16]，僅計算物理屬性 */
        const u8* dna_ptr = (const u8*)node + 16; 
        const u32 dna_len = 16; 

        for (u32 j = 0; j < dna_len; j++) {
            hash ^= (u64)dna_ptr[j];
            hash *= 0x100000001b3ULL; // FNV prime
        }
    }
    return hash;    
}

/**
 * [ 🔒 內部物理指紋計算 ]
 * 不開放給外部 API，僅供引擎初始化 (dbuse) 與 內部驗證 (Macro) 使用。
 */
/* --- [utility.c] 物理對位終極版 --- */
u64 _ez_internal_compute_fdt_hash(EZ_WORKAREA* wa) {
    /* 1. 先獲取物理位址數值 */
    ez_addr raw_ptr = (ez_addr)wa + offsetof(EZ_WORKAREA, header);    
    /* 2. 🌟 關鍵：透過 void* 中轉，徹底抹除 packed 屬性的追蹤鏈 */
    void* silent_ptr = (void*)raw_ptr;    
    /* 3. 再轉回目標型態，GCC 就會認為這是您手動指定的安全位址 */
    return _ez_internal_compute_fdt_hash_from_header((const EZ_HEADER*)silent_ptr);    
}

/* [EBF 2.0 專用：FNV-1a 64-bit 物理指紋]  */
/* [EBF 2.0 專用：RowID + Timestamp 物理指紋] */
/* 優化重點：引入隱形時間戳，確保同一筆 RowID 在不同時間寫入具有唯一指紋 */
EZ_API u64 ez_util_compute_hash(EZ_WORKAREA* wa, ez_pcvoid data, u32 len) {
    if (!wa || !data || len == 0 || len > EZ_FINGERPRINT_SIZE_BY(wa)) return EZ_INVALID_HASH;

    const u8* p = (const u8*)data;
    u64 hash = 0xcbf29ce484222325ULL; // FNV offset basis
    
    /* 🌟 核心邏輯：p 指向的區塊已包含 [_row_id + _timestamp + user_data]
       只要這些值在磁碟上沒變，校驗就永遠會通過。 */
    for (u32 i = 0; i < len; i++) {
        hash ^= (u64)p[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

/* [FDT 自動位移映射器：確保 DBU 介面對齊]  */
EZ_API EZ_STATUS ez_util_map_fields(EZ_WORKAREA* wa, EZ_FIELD_MAP* map) {
    if (!map) return EZ_ERR_SCHEMA;

    u16 current_offset = 0;
    // 遍歷所有欄位，增加 EZ_MAX_FIELDS 安全閥預防死循環
    for (int i = 0; i < EZ_MAX_FDT_NODES && map[i].name[0] != '\0'; i++) {
        map[i].offset = current_offset;
        current_offset += map[i].len;
        if (current_offset > EZ_DATA_SIZE_BY(wa)) {        
            err_log("FDT Map Error: Field '%s' total size %d > EZ_DATA_SIZE (%d)", map[i].name, current_offset, EZ_DATA_SIZE_BY(wa));
            return EZ_ERR_SCHEMA;
        }
        dbg_print("FDT AutoMap: [%s] Offset:%d", map[i].name, map[i].offset);
    }
    return EZ_SUCCESS;
}

/* [Clipper 字串填充：確保 112B 區間填滿空白]  */
/* * [Clipper/FoxPro 相容性物理填充：0x20 Space 策略] 
 * * 物理決策紀錄:
 * 1. 採用 Space(0x20) 填充而非 NULL(0x00)，旨在對齊經典 DB 引擎物理佈局。
 * 2. 空間換效率: 確保 104B 數據區在磁碟上為「實體完全分配」，避免檔案系統空洞(Sparse)。
 * 3. 掃描優勢: 在進行 B-Tree 索引鍵比對或物理掃描時，固定長度的 Space 區塊可直接
 * 進入 SIMD 指令優化，無需逐 Byte 檢查 \0 結束符。
 * 4. 穩定指紋: 預填 0x20 確保了 FNV-1a Hash 計算時，未使用的數據區具有穩定的位元模式。
 */
EZ_API ez_void ez_util_pad_blank(u8* str, u32 len) {
    if (!str || len == 0) return; 

    ez_bool found_null = ez_false;
    for (u32 i = 0; i < len; i++) {
        if (found_null) {
            str[i] = 0x20; // 物理填充空白字元 (Space) 
        } else if (str[i] == 0) {
            found_null = ez_true; 
            str[i] = 0x20; // 將結束符替換為第一個空白 
        }
    }
}

/**
 * [ 🔒 ezSteadyPoint 物理防禦協定 - 簽章驗證 ]
 * 功能：對齊 Python utility.py 的 verify_file_hash
 * 返回：EZ_SUCCESS(0) 代表完全一致，其餘為負數錯誤碼
 */
EZ_API EZ_STATUS ez_handshake_verify(ez_pcstr data_file) {
    ez_char hash_path[512];
    ez_char recorded_hex[65] = {0};
    ez_char current_hex[65] = {0};
    u8 buffer[65536]; // 🚀 物理對齊 Python 64KB 緩衝
    u8 digest[32];
    size_t bytes_read;
    
    // 1. 拼接 .hash 檔案路徑
    snprintf(hash_path, sizeof(hash_path), "%s.hash", (const char*)data_file);

    // 2. 讀取 Python 端產生的 Hash 字串
    FILE* hf = fopen(hash_path, "r");
    if (!hf) return EZ_ERR_NOT_FOUND; // -104
    
    if (!fgets(recorded_hex, 65, hf)) {
        fclose(hf);
        return EZ_ERR_IO_ERROR; // -110
    }
    fclose(hf);

    // 3. 執行物理掃描 (64KB Chunks)
    FILE* df = fopen((const char*)data_file, "rb");
    if (!df) return EZ_ERR_NOT_FOUND;

    EZ_SHA256_CTX s; // 使用您定義在 sha256.h 的結構
    ez_sha256_init(&s); 

    while ((bytes_read = fread(buffer, 1, sizeof(buffer), df)) > 0) {
        ez_sha256_update(&s, buffer, (u32)bytes_read);
    }
    fclose(df);
    
    ez_sha256_final(&s, digest);

    // 4. 格式化為小寫 Hex (對齊 Python hexdigest().lower())
    for (u32 i = 0; i < 32; i++) {
        snprintf(current_hex + (i * 2), 3, "%02x", digest[i]);        
    }

    return (strncmp(current_hex, recorded_hex, 64) == 0) ? EZ_SUCCESS : EZ_ERR_VERIFY;
}

/**
 * [ 🔒 ezSteadyPoint 物理防禦協定 - 簽章產生 ]
 * 功能：對齊 Python utility.py 的 generate_file_hash
 * 用途：產出 .hash 檔案供 Python 主機端 verify_file_hash 使用
 */
EZ_API EZ_STATUS ez_handshake_generate(ez_pcstr data_file) {
    ez_char hash_path[512];
    ez_char hex_result[65] = {0};
    u8 buffer[65536]; // 🚀 物理對齊 Python 64KB 緩衝
    u8 digest[32];
    size_t bytes_read;

    // 1. 開啟原始檔案
    FILE* df = fopen((const char*)data_file, "rb");
    if (!df) return EZ_ERR_NOT_FOUND;

    // 2. 物理計算 SHA-256
    EZ_SHA256_CTX sha_ctx;
    ez_sha256_init(&sha_ctx);

    while ((bytes_read = fread(buffer, 1, sizeof(buffer), df)) > 0) {
        ez_sha256_update(&sha_ctx, buffer, (u32)bytes_read);
    }
    fclose(df);
    
    ez_sha256_final(&sha_ctx, digest);

    // 3. 轉換為小寫 Hex
    for (u32 i = 0; i < 32; i++) {
        snprintf(hex_result + (i * 2), 3, "%02x", digest[i]);        
    }

    // 4. 物理寫入 .hash 檔案
    snprintf(hash_path, sizeof(hash_path), "%s.hash", (const char*)data_file);
    FILE* hf = fopen(hash_path, "w");
    if (!hf) return EZ_ERR_IO_ERROR;
    
    fputs(hex_result, hf);
    fclose(hf);

    return EZ_SUCCESS;
}