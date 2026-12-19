#!/usr/bin/env bash
# 从客户端源码生成可运行的程序目录（Release 编译 + windeployqt + 第三方依赖）
#
# 用法:
#   ./package-runtime.sh [客户端源码目录] [输出运行目录]
#
# 依赖:
#   - Qt 6.5+（含 MinGW 工具链与 windeployqt）
#   - Python 3
#   - 客户端源码目录下已有 mpv/dll/libmpv-2.dll 与 ffmpeg/ffmpeg.exe
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${1:-$HERE/../../../cpp_microservice_videoplayer/client/MuzimiPlay}"
OUT="${2:-$HERE/../runtime/MuzimiPlay}"

QT_ROOT="${QT_ROOT:-D:/Qt673}"
MINGW_BIN="$QT_ROOT/Tools/mingw1120_64/bin"
QT_BIN="$QT_ROOT/6.7.3/mingw_64/bin"
CMAKE_BIN="$QT_ROOT/Tools/CMake_64/bin"
export PATH="$MINGW_BIN:$QT_BIN:$CMAKE_BIN:$PATH"

echo "==> 源码目录: $SRC"
echo "==> 输出目录: $OUT"

# 1. Release 编译
echo "==> [1/4] Release 编译"
cmake -S "$SRC" -B "$SRC/build-release" -G "MinGW Makefiles" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="$QT_ROOT/6.7.3/mingw_64"
cmake --build "$SRC/build-release" -j4

# 2. 准备运行目录
echo "==> [2/4] 准备运行目录"
rm -rf "$OUT"
mkdir -p "$OUT"
cp "$SRC/build-release/MuzimiPlay.exe" "$OUT/"

# 默认指向本机 docker 部署的网关
cat > "$OUT/config.ini" <<'EOF'
[server]
ip=127.0.0.1
port=10000
EOF

# 3. windeployqt 收集 Qt 依赖
echo "==> [3/4] windeployqt 收集依赖"
( cd "$OUT" && "$QT_BIN/windeployqt.exe" --release --no-translations \
    --no-system-d3d-compiler --no-opengl-sw "./MuzimiPlay.exe" )

# 4. 补齐第三方依赖
echo "==> [4/4] 补齐 ffmpeg / libmpv"
mkdir -p "$OUT/ffmpeg"
cp "$SRC/build/Desktop_Qt_6_7_3_MinGW_64_bit_Debug/ffmpeg/ffmpeg.exe" "$OUT/ffmpeg/" 2>/dev/null \
  || cp "$SRC/ffmpeg/ffmpeg.exe" "$OUT/ffmpeg/"
cp "$SRC/mpv/dll/libmpv-2.dll" "$OUT/"

cp "$HERE/README-runtime.txt" "$OUT/README.txt" 2>/dev/null || true

echo "==> 完成: $OUT"
du -sh "$OUT"
