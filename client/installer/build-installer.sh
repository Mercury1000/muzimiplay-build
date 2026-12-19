#!/usr/bin/env bash
# 把运行目录打成单文件 Windows 安装程序
#
# 用法:
#   ./build-installer.sh [运行目录] [输出安装程序]
#
# 产物结构: [安装器 stub][压缩 payload][20 字节 footer]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
RUNTIME_DIR="${1:-$HERE/../runtime/MuzimiPlay}"
OUT="${2:-$HERE/../MuzimiPlay-Setup-1.0.0.exe}"

MINGW_BIN="${MINGW_BIN:-D:/Qt673/Tools/mingw1120_64/bin}"
export PATH="$MINGW_BIN:$PATH"

cd "$HERE"

echo "==> [1/3] 编译资源"
windres -I "$MINGW_BIN/../x86_64-w64-mingw32/include" setup.rc -o setup_res.o

echo "==> [2/3] 编译安装器"
g++ -O2 -std=c++17 -mwindows -municode -static-libgcc -static-libstdc++ \
    setup.cpp setup_res.o -o setup_stub.exe \
    -lz -lole32 -luuid -lshell32 -lcomctl32 -lshlwapi

echo "==> [3/3] 压缩并拼接"
python make_payload.py "$RUNTIME_DIR" payload.bin
python attach_payload.py setup_stub.exe payload.bin "$OUT"

echo "==> 完成: $OUT"
ls -la "$OUT"
