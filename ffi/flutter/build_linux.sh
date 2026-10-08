#!/usr/bin/env bash
set -e

echo "===================================================="
echo "[*] Building Flutter Stress App for Linux"
echo "===================================================="

FLUTTER_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$FLUTTER_DIR/../.."
RUN_LINUX="$FLUTTER_DIR/run_linux"
PKG_DIR="$FLUTTER_DIR/ez_dbengine"
TEST_APP_DIR="$FLUTTER_DIR/test/ez_stress_app"

mkdir -p "$RUN_LINUX"

# 1. 檢查並確保 libez_dbengine.so 已在 run_linux 就位
SO_TARGET="$RUN_LINUX/libez_dbengine.so"
if [ ! -f "$SO_TARGET" ]; then
    SO_SOURCE="$ROOT_DIR/build_linux/lib/libez_dbengine.so"
    if [ -f "$SO_SOURCE" ]; then
        echo "[*] Copying libez_dbengine.so from $SO_SOURCE..."
        cp -f "$SO_SOURCE" "$RUN_LINUX/"
    else
        echo "❌ [Error] libez_dbengine.so not found!"
        echo "👉 Please run './build_linux.sh' at project root first."
        exit 1
    fi
fi
echo "✅ [OK] Dynamic library verified: $SO_TARGET"

# 2. 解析固定版本的依賴
echo "[*] Resolving dependencies with flutter pub get..."
cd "$PKG_DIR"
flutter pub get

cd "$TEST_APP_DIR"
flutter pub get

# 3. 透過 Flutter 編譯完整的 Linux Release Bundle
echo "[*] Compiling Linux App via flutter build linux --release..."
flutter build linux --release

# 4. 同步 Flutter Bundle 產物至 run_linux
BUNDLE_DIR="$TEST_APP_DIR/build/linux/x64/release/bundle"
echo "[*] Syncing bundle artifacts into $RUN_LINUX..."
cp -rf "$BUNDLE_DIR/"* "$RUN_LINUX/"

# 確保主程式同層級與 bundle 內部 lib 目錄皆持有 .so
cp -f "$SO_TARGET" "$RUN_LINUX/lib/" 2>/dev/null || true

echo "===================================================="
echo "🎉 Linux Flutter App Build Complete!"
echo "📍 Output directory: $RUN_LINUX"
echo "👉 Run with: cd $RUN_LINUX && ./ez_stress_app"
echo "===================================================="
cd "$RUN_LINUX"
LIBGL_ALWAYS_SOFTWARE=1 DISPLAY=:0 ./ez_stress_app 
cd "$FLUTTER_DIR"
