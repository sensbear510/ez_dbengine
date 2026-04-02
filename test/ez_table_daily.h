#ifndef EZ_TABLE_DAILY_H
#define EZ_TABLE_DAILY_H

#include "..\source\ez_def.h"

#pragma pack(push, 4) 
typedef struct {
    /* --- [A] 字串區 (總計 60 Bytes) --- */
    ez_utf8  date[12];           // [00] YYYY-MM-DD
    ez_utf8  code[12];           // [12] 證券代號
    ez_utf8  name[36];           // [24] 證券名稱 (縮減至 36B，已足夠 UTF-8 名稱)

    /* --- [B] 數值區 (總計 64 Bytes) --- */
    u32   trade_volume;       // [60] 成交股數
    u64   trade_amount;       // [68] 成交金額 (U64)    
    u32   open;               // [72] 開盤價 (x100)
    u32   high;               // [76] 最高價 (x100)
    u32   low;                // [80] 最低價 (x100)
    u32   close;              // [84] 收盤價 (x100)
    s32   diff;               // [88] 漲跌價差
    u32   trade_count;        // [92] 成交筆數
    /*
    u32   buy_vol;            // [96] 最後買進股數
    u32   buy_pri;            // [100] 最後買進價 (x100)
    u32   sell_vol;           // [104] 最後賣出股數
    u32   sell_pri;           // [108] 最後賣出價 (x100)
    u32   pe_ratio;           // [112] 本益比 (x100)
    u32   yield_rate;         // [116] 殖利率 (新增一個常用欄位湊數)
    u32   pbr_ratio;          // [120] 股價淨值比 (新增一個常用欄位湊數)
    */
    /* --- [C] 墊片 (4 Bytes) --- */
    u32   check_sum;          // [124] 校驗碼或結尾標記，剛好湊滿 128B
} EZ_DAILY_TABLE;
#pragma pack(pop)

#endif