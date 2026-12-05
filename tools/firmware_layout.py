"""B1 内部 Flash 分区与 Cortex-M7 向量检查，供构建、签名和下载工具共用。"""
from __future__ import annotations

import struct

FLASH_BASE = 0x08000000
FLASH_SIZE = 2 * 1024 * 1024
APP_OFFSET = 128 * 1024
APP_BASE = FLASH_BASE + APP_OFFSET
APP_MAX = FLASH_SIZE - APP_OFFSET
VECTOR_BYTES = 664
DTCM_TOP = 0x20020000


def image_vectors(image: bytes | memoryview, base: int, capacity: int) -> tuple[int, int]:
    """返回 SP 和带 Thumb 位的入口。主机工具按去除 Thumb 位后的地址核对镜像范围。"""
    if not VECTOR_BYTES <= len(image) <= capacity:
        raise ValueError(f"镜像长度超出 0x{base:08X} 分区，或不足完整向量表")
    stack, entry = struct.unpack_from("<II", image)
    if not 0x20000000 < stack <= DTCM_TOP or stack % 8:
        raise ValueError("初始栈不在 DTCM 或未按 8 字节对齐")
    if not entry & 1 or not base + VECTOR_BYTES <= (entry & ~1) < base + len(image):
        raise ValueError(f"复位入口不在 0x{base:08X} 镜像的代码范围")
    return stack, entry
