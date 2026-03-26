#define EZ_ENGINE_EXPORTS 
#include "ez_engine.h"


/* [EBF 2.0 專用：FNV-1a 64-bit 物理指紋] [cite: 5, 2026-03-24] */
EZ_API u64 ez_util_compute_hash(ez_pcvoid data, u32 len) {
    /* [1] 開發階段的硬攔截：神經系統反應 [cite: 5, 2026-03-25] */
    dbg_assert(data != NULL);
    dbg_assert(len > 0 && len <= EZ_DATA_SIZE);

    /* [2] 運行時異常處理：返回定義好的無效值 [cite: 5, 2026-03-25] */
    if (!data || len == 0 || len > EZ_DATA_SIZE) {
        err_log("Hash computation failed: Illegal parameters.");
        return EZ_INVALID_HASH; 
    }

    const u8* p = (const u8*)data;
    u64 hash = 0xcbf29ce484222325ULL; // FNV offset basis
    
    for (u32 i = 0; i < len; i++) {
        hash ^= (u64)p[i];
        hash *= 0x100000001b3ULL;    // FNV prime
    }
    
    /* [3] 極端情況防禦：若計算結果剛好撞到無效標記，做微幅偏移 */
    if (hash == EZ_INVALID_HASH) {
        hash = 0xEBF20260326ULL; // 使用專屬魔術數字避開
    }

    return hash;
}

/* [FDT 自動位移映射器：確保 DBU 介面對齊] [cite: 5, 2026-03-25] */
EZ_API EZ_STATUS ez_util_map_fields(EZ_FIELD_MAP* map) {
    if (!map) return EZ_ERR_SCHEMA;

    u16 current_offset = 0;
    // 遍歷所有欄位，增加 EZ_MAX_FIELDS 安全閥預防死循環
    for (int i = 0; i < EZ_MAX_FIELDS && map[i].name[0] != '\0'; i++) {
        map[i].offset = current_offset;
        current_offset += map[i].len;

        if (current_offset > EZ_DATA_SIZE) {
            err_log("FDT Map Error: Field '%s' total size %d > EZ_DATA_SIZE (%d)", map[i].name, current_offset, EZ_DATA_SIZE);
            return EZ_ERR_SCHEMA;
        }
        dbg_print("FDT AutoMap: [%s] Offset:%d", map[i].name, map[i].offset);
    }
    return EZ_SUCCESS;
}

/* [Clipper 字串填充：確保 112B 區間填滿空白] [cite: 5, 2026-03-25] */
EZ_API ez_void ez_util_pad_blank(char* str, u32 len) {
    if (!str || len == 0) return;
    for (u32 i = 0; i < len; i++) {
        if (str[i] == '\0') {
            while (i < len) str[i++] = ' '; // 依照 Clipper 規範填入空白
            break;
        }
    }
}