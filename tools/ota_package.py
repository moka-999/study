"""生成 B1 网络升级包和 Boot 只读验签公钥；只签 App，不签整个合并 BIN。"""
from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

from gen_firmware_manifest import parse_semantic_version


MANIFEST = struct.Struct("<4sHHIIHHH10s32s")
BASE = 0x08020000
APP_OFFSET = 0x20000
HEADER_SIZE = 128
APP_MAX = 1920 * 1024


def signing_key(path: Path, allow_create: bool = False):
    """自动开发密钥只落到当前用户配置目录；显式指定的发布密钥必须已存在。"""
    if allow_create and not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        generated = ec.generate_private_key(ec.SECP256R1())
        data = generated.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                       serialization.NoEncryption())
        # 先写私有临时文件，再原子创建最终名字；并行构建不能覆盖已使用的密钥。
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
            temporary = Path(tmp.name)
            try:
                tmp.write(data)
                tmp.flush()
                os.fsync(tmp.fileno())
            except BaseException:
                tmp.close()
                temporary.unlink(missing_ok=True)
                raise
        try:
            os.link(temporary, path)
        except FileExistsError:
            pass
        finally:
            temporary.unlink()
    key = serialization.load_pem_private_key(path.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
        raise ValueError("B1 签名密钥须为 P-256 私钥")
    return key


def public_bytes(key):
    numbers = key.public_key().public_numbers()
    return numbers.x.to_bytes(32, "big") + numbers.y.to_bytes(32, "big")


def public_header(key):
    values = ", ".join(f"0x{x:02x}" for x in public_bytes(key))
    return ("/* B1 发布公钥，构建时生成。64 字节为 P-256 的 X、Y 大端坐标。 */\n"
            f"#pragma once\n#define B1_OTA_PUBLIC_KEY_BYTES {{{values}}}\n").encode("utf-8")


def make_header(key, app, version):
    """64 字节清单 + 64 字节原始 ECDSA 签名；镜像长度包括已初始化数据。"""
    if not 664 <= len(app) <= APP_MAX:
        raise ValueError("App 镜像长度超出 B1 分区")
    stack, entry = struct.unpack_from("<II", app)
    if (not 0x20000000 < stack <= 0x20020000 or stack & 7 or
            not entry & 1 or not BASE + 664 <= (entry & ~1) < BASE + len(app)):
        raise ValueError("App 向量地址与 B1 分区不符")
    manifest = MANIFEST.pack(b"B1UP", 1, HEADER_SIZE, BASE, len(app),
                             *parse_semantic_version(version), b"b1-h743", hashlib.sha256(app).digest())
    r, s = utils.decode_dss_signature(key.sign(manifest, ec.ECDSA(hashes.SHA256())))
    return manifest + r.to_bytes(32, "big") + s.to_bytes(32, "big")


def signed_elf(path: Path, header: bytes) -> bytearray:
    """只替换链接器保留的 .ota_factory 内容，保持所有装载段及其 LMA 不变。"""
    elf = bytearray(path.read_bytes())
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01" or struct.unpack_from("<HH", elf, 16) != (2, 40):
        raise ValueError("需要 32 位小端 ARM 可执行 ELF")
    table = struct.unpack_from("<I", elf, 32)[0]
    entry_size, count, names_index = struct.unpack_from("<HHH", elf, 46)
    section = struct.Struct("<10I")
    if entry_size != section.size or names_index >= count or table + count * entry_size > len(elf):
        raise ValueError("ELF 节表无效")

    sections = list(section.iter_unpack(memoryview(elf)[table:table + count * entry_size]))
    names = sections[names_index]
    if names[1] != 3 or names[4] + names[5] > len(elf):
        raise ValueError("ELF 节名表无效")
    strings = elf[names[4]:names[4] + names[5]]
    matches = [sh for sh in sections if strings.startswith(b".ota_factory\x00", sh[0])]
    if len(matches) != 1:
        raise ValueError("需要唯一的 .ota_factory 出厂清单节")
    _, kind, flags, address, offset, size, *_ = matches[0]
    if (kind != 1 or not flags & 2 or address != BASE - HEADER_SIZE or
            size != HEADER_SIZE or len(header) != size or offset + size > len(elf)):
        raise ValueError("出厂清单节的类型、地址、长度或文件范围无效")
    elf[offset:offset + size] = header
    return elf


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("public", "pack"))
    parser.add_argument("--key", type=Path, required=True)
    parser.add_argument("--public-header", type=Path, required=True)
    parser.add_argument("--init-local-key", action="store_true")
    parser.add_argument("--elf", type=Path)
    parser.add_argument("--objcopy")
    parser.add_argument("--version")
    args = parser.parse_args()
    key = signing_key(args.key, args.init_local_key and args.action == "public")
    expected = public_header(key)
    if args.action == "public":
        args.public_header.parent.mkdir(parents=True, exist_ok=True)
        if not args.public_header.exists() or args.public_header.read_bytes() != expected:
            args.public_header.write_bytes(expected)
        return
    if not args.elf or not args.objcopy or not args.version:
        parser.error("pack 需要 --elf、--objcopy 和 --version")
    if args.public_header.read_bytes() != expected:
        raise ValueError("当前私钥与本次编入 Boot 的公钥不同，请重新配置构建")
    with tempfile.TemporaryDirectory(dir=args.elf.parent) as work:
        work = Path(work)
        image = work / "merged.bin"
        subprocess.run([args.objcopy, "-O", "binary", args.elf, image], check=True)
        unsigned = image.read_bytes()
        app = unsigned[APP_OFFSET:]
        header = make_header(key, app, args.version)
        patched = work / "signed.elf"
        patched.write_bytes(signed_elf(args.elf, header))
        patched.chmod(args.elf.stat().st_mode)
        subprocess.run([args.objcopy, "-O", "binary", patched, image], check=True)
        merged = image.read_bytes()
        if merged != unsigned[:APP_OFFSET - HEADER_SIZE] + header + app:
            raise ValueError("工厂清单或签名后的 App 回读不一致")
        package = work / "app.ota"
        package.write_bytes(header + app)
        patched.replace(args.elf)
        image.replace(args.elf.with_suffix(".bin"))
        package.replace(args.elf.with_name("b1-app.ota"))
    print(f"B1 OTA: {len(app)} bytes, packageId={hashlib.sha256(header[:64]).hexdigest()}")


if __name__ == "__main__":
    main()
