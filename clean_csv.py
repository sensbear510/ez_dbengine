import sys
import os
import csv

def clean_csv(input_filename):
    if not os.path.exists(input_filename):
        print(f"❌ 錯誤：找不到檔案 '{input_filename}'")
        return

    # 自動推導輸出檔名 (例如 input.csv -> input_clean.csv)
    base_name, ext = os.path.splitext(input_filename)
    output_filename = f"{base_name}_clean.csv"

    cleaned_rows = []
    fixed_count = 0

    print(f"🔄 正在處理檔案：{input_filename} ...")

    with open(input_filename, 'r', encoding='utf-8') as f:
        for line in f:
            parts = line.strip().split(',')
            
            # 標準 11 個欄位直接保留
            if len(parts) == 11:
                cleaned_rows.append(parts)
            else:
                # 欄位超過 11 個，代表千分位逗號被切開了
                date_c, code_c, name_c, vol_c, amt_c = parts[0], parts[1], parts[2], parts[3], parts[4]
                diff_c, count_c = parts[-2], parts[-1]
                
                middle = parts[5:-2]
                prices = []
                i = 0
                while i < len(middle):
                    # 合併被逗號切開的價格欄位
                    if '.' not in middle[i] and i + 1 < len(middle) and '.' in middle[i+1]:
                        prices.append(middle[i] + middle[i+1])
                        i += 2
                    else:
                        prices.append(middle[i])
                        i += 1
                
                fixed_row = [date_c, code_c, name_c, vol_c, amt_c] + prices + [diff_c, count_c]
                cleaned_rows.append(fixed_row)
                fixed_count += 1

    # 寫入清洗後的檔案
    with open(output_filename, 'w', encoding='utf-8', newline='') as f:
        writer = csv.writer(f)
        writer.writerows(cleaned_rows)

    print(f"🎉 處理完成！")
    print(f"   - 總列數：{len(cleaned_rows)} 筆")
    print(f"   - 修復千分位逗號錯位行數：{fixed_count} 行")
    print(f"   - 輸出檔案：{output_filename}")

if __name__ == '__main__':
    # 檢查是否有傳入參數
    if len(sys.argv) < 2:
        print("💡 使用方式：python clean_csv.py <你的檔名.csv>")
        print("   範例：python clean_csv.py daily_2026-03-19.csv")
    else:
        clean_csv(sys.argv[1])