#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把运行目录打成安装器内嵌的 payload（deflate 压缩）。

用法:
    python make_payload.py <运行目录> <输出 payload.bin>

payload 格式（安装器 setup.cpp 按同样格式读取）:
    "MZPK" + version(u32) + fileCount(u32)
    每个文件:
        pathLen(u32) + path(UTF-8) + origSize(u64) + compSize(u64) + method(u32) + data
        method: 0=store, 1=raw deflate
"""
import os
import struct
import sys
import zlib


def collect(src):
    items = []
    for root, _dirs, files in os.walk(src):
        for name in files:
            full = os.path.join(root, name)
            rel = os.path.relpath(full, src).replace(os.sep, "/")
            items.append((rel, full))
    items.sort(key=lambda x: x[0].lower())
    return items


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    src, out = sys.argv[1], sys.argv[2]
    items = collect(src)

    total_raw = 0
    with open(out, "wb") as o:
        o.write(b"MZPK")
        o.write(struct.pack("<II", 1, len(items)))
        for rel, full in items:
            with open(full, "rb") as f:
                data = f.read()
            total_raw += len(data)

            co = zlib.compressobj(9, zlib.DEFLATED, -15)
            comp = co.compress(data) + co.flush()
            if len(comp) >= len(data):
                comp, method = data, 0
            else:
                method = 1

            pb = rel.encode("utf-8")
            o.write(struct.pack("<I", len(pb)))
            o.write(pb)
            o.write(struct.pack("<QQI", len(data), len(comp), method))
            o.write(comp)

    size = os.path.getsize(out)
    print("files      : %d" % len(items))
    print("raw size   : %.1f MB" % (total_raw / 1048576.0))
    print("payload    : %.1f MB (%.1f%%)" % (size / 1048576.0, 100.0 * size / max(1, total_raw)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
