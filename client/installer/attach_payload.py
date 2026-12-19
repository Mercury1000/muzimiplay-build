#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 stub 安装器与 payload 拼成单个安装程序 exe。

最终文件 = [stub exe][payload][footer]
footer = "MZPE" + payloadSize(u64) + stubSize(u64)
"""
import os
import struct
import sys


def main():
    if len(sys.argv) < 4:
        print("usage: python attach_payload.py <stub.exe> <payload.bin> <out.exe>")
        return 1
    stub_path, payload_path, out_path = sys.argv[1], sys.argv[2], sys.argv[3]

    with open(stub_path, "rb") as f:
        stub = f.read()
    with open(payload_path, "rb") as f:
        payload = f.read()

    with open(out_path, "wb") as f:
        f.write(stub)
        f.write(payload)
        f.write(b"MZPE")
        f.write(struct.pack("<QQ", len(payload), len(stub)))

    size = os.path.getsize(out_path)
    print("stub    : %d bytes" % len(stub))
    print("payload : %.1f MB" % (len(payload) / 1048576.0))
    print("output  : %s (%.1f MB)" % (out_path, size / 1048576.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
