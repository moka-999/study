"""把独立Boot固定在最终ELF的首扇区；不包含升级协议或外置固件包。"""
from pathlib import Path
import sys

from firmware_layout import APP_OFFSET, DTCM_TOP, FLASH_BASE, image_vectors

def embed(source, output):
    data = source.read_bytes()
    stack, entry = image_vectors(data, FLASH_BASE, APP_OFFSET)
    if stack != DTCM_TOP:
        raise ValueError("Boot 初始栈须位于 DTCM 顶部")
    output.write_text('/* 自动生成：只嵌入独立Boot，不修改App向量。 */\n'
                      '.section .boot_image,"ax",%progbits\n.balign 4\n'
                      f'.incbin "{source.resolve().as_posix()}"\n'
                      f'.global Boot_Image_Reset\n.set Boot_Image_Reset, 0x{entry:08x}\n', encoding='utf-8')

if __name__ == '__main__':
    embed(Path(sys.argv[1]), Path(sys.argv[2]))
