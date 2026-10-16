import sys
import os
import csv

def clean_csv(input_filename):
    if not os.path.exists(input_filename):
        print(f"❌ Error: File '{input_filename}' not found.")
        return

    # Automatically derive output filename (e.g., input.csv -> input_clean.csv)
    base_name, ext = os.path.splitext(input_filename)
    output_filename = f"{base_name}_clean.csv"

    cleaned_rows = []
    fixed_count = 0

    print(f"🔄 Processing file: {input_filename} ...")

    with open(input_filename, 'r', encoding='utf-8') as f:
        for line in f:
            parts = line.strip().split(',')
            
            # Retain standard 11-column rows directly
            if len(parts) == 11:
                cleaned_rows.append(parts)
            else:
                # Rows with more than 11 columns indicate thousands separator commas were split
                date_c, code_c, name_c, vol_c, amt_c = parts[0], parts[1], parts[2], parts[3], parts[4]
                diff_c, count_c = parts[-2], parts[-1]
                
                middle = parts[5:-2]
                prices = []
                i = 0
                while i < len(middle):
                    # Merge price fields split by comma
                    if '.' not in middle[i] and i + 1 < len(middle) and '.' in middle[i+1]:
                        prices.append(middle[i] + middle[i+1])
                        i += 2
                    else:
                        prices.append(middle[i])
                        i += 1
                
                fixed_row = [date_c, code_c, name_c, vol_c, amt_c] + prices + [diff_c, count_c]
                cleaned_rows.append(fixed_row)
                fixed_count += 1

    # Write cleaned rows to output file
    with open(output_filename, 'w', encoding='utf-8', newline='') as f:
        writer = csv.writer(f)
        writer.writerows(cleaned_rows)

    print(f"🎉 Processing complete!")
    print(f"   - Total rows: {len(cleaned_rows)}")
    print(f"   - Misaligned rows fixed: {fixed_count}")
    print(f"   - Output file: {output_filename}")

if __name__ == '__main__':
    # Check if input argument is provided
    if len(sys.argv) < 2:
        print("💡 Usage: python clean_csv.py <filename.csv>")
        print("   Example: python clean_csv.py daily_2026-03-19.csv")
    else:
        clean_csv(sys.argv[1])