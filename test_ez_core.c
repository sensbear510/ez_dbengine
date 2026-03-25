
#include <stdio.h>
#include <windows.h>
#include "ez_engine.h"

int main() {
    const char* test_file = "test_stock.ezs";
    
    // 1. 產生合法檔案
    FILE* fp = fopen(test_file, "wb");
    if(!fp) return -1;
    struct ez_header h = {0x455A5301, 100, 5}; // Magic, RecSize, Count
    fwrite(&h, 1, 64, fp);
    char dummy[500] = {0};
    fwrite(dummy, 1, 500, fp);
    fclose(fp);

    // 2. 第一次測試：正常開啟
    s32 res1 = ez_dbuse(test_file, 100);
    printf("Test 1 (Normal): %d\n", res1);
    
    // --- 關鍵修正：必須先呼叫關閉，釋放 Windows 檔案鎖 ---
    ez_dbclose_all(); 

    // 3. 物理破壞：多塞一個 Byte
    fp = fopen(test_file, "ab");
    if (fp) {
        fputc(' ', fp); 
        fclose(fp);
        printf("Physical corruption injected.\n");
    } else {
        printf("Failed to open file for corruption! (Check file locks)\n");
        return -1;
    }

    // 4. 第二次測試：判定是否噴出 -103
    s32 res2 = ez_dbuse(test_file, 100);
    printf("Test 2 (Corrupted): %d\n", res2);

    if (res2 == -103) {
        printf("\n✅ SUCCESS: Core detected physical alignment error!\n");
    } else {
        printf("\n❌ FAILED: Core did not detect corruption.\n");
    }

    ez_dbclose_all();
    return 0;
}