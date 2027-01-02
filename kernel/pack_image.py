#!/usr/bin/env python3
"""Zero-dependency multi-object ELF64 aarch64 static linker & UEFI PE32+ / ARM64 Image packager.

Links one or more freestanding position-independent ELF64 relocatable objects (`*.o`) compiled by
`clang -target aarch64-none-elf -fPIE -fno-common -fno-jump-tables` and emits:
  1. `nomos-arm64.img` — Standard ARM64 Linux-protocol bootable `Image` (`ARM\\x64` magic)
                         bootable directly via `qemu-system-aarch64 -M virt -kernel`.
  2. `BOOTAA64.EFI`    — Standard UEFI PE32+ (`0xAA64`, `EFI_APPLICATION`) executable
                         bootable directly by EDK2 `edk2-aarch64-code.fd` UEFI firmware.
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path

# ELF64 constants
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHF_ALLOC = 0x2
SHN_UNDEF = 0
SHN_COMMON = 0xFFF2

STB_LOCAL = 0
STB_GLOBAL = 1
STB_WEAK = 2

# AArch64 static PC-relative ELF relocation codes
R_AARCH64_ADR_PREL_LO21 = 274
R_AARCH64_ADR_PREL_PG_HI21 = 275
R_AARCH64_ADD_ABS_LO12_NC = 277
R_AARCH64_LDST8_ABS_LO12_NC = 278
R_AARCH64_JUMP26 = 282
R_AARCH64_CALL26 = 283
R_AARCH64_LDST16_ABS_LO12_NC = 284
R_AARCH64_LDST32_ABS_LO12_NC = 285
R_AARCH64_LDST64_ABS_LO12_NC = 286
R_AARCH64_LDST128_ABS_LO12_NC = 299
R_AARCH64_ADR_GOT_PAGE = 311
R_AARCH64_LD64_GOT_LO12_NC = 312


def align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def read_cstr(blob: bytes, off: int) -> str:
    end = blob.find(b"\x00", off)
    return blob[off:end].decode("utf-8", errors="replace")


def parse_elf64_object(obj_idx: int, obj_label: str, elf_bytes: bytes) -> list[dict]:
    if elf_bytes[:4] != b"\x7fELF" or elf_bytes[4] != 2 or elf_bytes[5] != 1:
        raise ValueError(f"{obj_label}: Expected little-endian ELF64 object")

    (
        _e_type,
        e_machine,
        _e_version,
        _e_entry,
        _e_phoff,
        e_shoff,
        _e_flags,
        _e_ehsize,
        _e_phentsize,
        _e_phnum,
        e_shentsize,
        e_shnum,
        e_shstrndx,
    ) = struct.unpack_from("<HHIQQQIHHHHHH", elf_bytes, 16)
    if e_machine != 183:  # EM_AARCH64
        raise ValueError(f"{obj_label}: Expected EM_AARCH64 (183), got {e_machine}")

    sections = []
    for i in range(e_shnum):
        sh = struct.unpack_from("<IIQQQQIIQQ", elf_bytes, e_shoff + i * e_shentsize)
        sections.append(
            {
                "obj_idx": obj_idx,
                "obj_label": obj_label,
                "idx": i,
                "name_off": sh[0],
                "type": sh[1],
                "flags": sh[2],
                "offset": sh[4],
                "size": sh[5],
                "link": sh[6],
                "info": sh[7],
                "align": max(sh[8], 1),
                "entsize": sh[9],
            }
        )

    shstr = elf_bytes[
        sections[e_shstrndx]["offset"] : sections[e_shstrndx]["offset"]
        + sections[e_shstrndx]["size"]
    ]
    for s in sections:
        s["name"] = read_cstr(shstr, s["name_off"])
    return sections


def link_elf64_objects(
    objs: list[tuple[str, bytes]], payload_rva: int
) -> tuple[bytes, int, int]:
    """Layout ALLOC sections across multiple `.o` files, resolve global symbols & AArch64 relocs.

    Returns `(flat_payload_bytes, entry_rva, total_mem_size_including_bss)`.
    """
    obj_sections: list[list[dict]] = []
    alloc_secs: list[dict] = []

    for obj_idx, (label, elf_bytes) in enumerate(objs):
        secs = parse_elf64_object(obj_idx, label, elf_bytes)
        obj_sections.append(secs)
        for s in secs:
            if (s["flags"] & SHF_ALLOC) != 0:
                alloc_secs.append(s)

    def sec_order(sec: dict) -> tuple[int, int, int]:
        nm = sec["name"]
        if nm == ".text.boot":
            grp = 0
        elif nm.startswith(".text"):
            grp = 1
        elif nm.startswith(".rodata"):
            grp = 2
        elif sec["type"] != SHT_NOBITS:
            grp = 3
        else:
            grp = 4
        return (grp, sec["obj_idx"], sec["idx"])

    alloc_secs.sort(key=sec_order)

    cursor = payload_rva
    sec_rva: dict[tuple[int, int], int] = {}
    file_end_rva = payload_rva
    bss_start_rva = None
    bss_end_rva = None

    for s in alloc_secs:
        cursor = align_up(cursor, min(s["align"], 16384))
        if s["type"] == SHT_NOBITS and bss_start_rva is None:
            cursor = align_up(cursor, 0x1000)
            bss_start_rva = cursor
        sec_rva[(s["obj_idx"], s["idx"])] = cursor
        cursor += s["size"]
        if s["type"] != SHT_NOBITS:
            file_end_rva = cursor
        else:
            bss_end_rva = align_up(cursor, 8)

    if bss_start_rva is None:
        bss_start_rva = align_up(file_end_rva, 0x1000)
        bss_end_rva = bss_start_rva
    elif bss_end_rva is None:
        bss_end_rva = bss_start_rva
    total_mem_end_rva = align_up(bss_end_rva, 16384)

    img = bytearray(file_end_rva - payload_rva)
    for s in alloc_secs:
        if s["type"] != SHT_NOBITS and s["size"] > 0:
            elf_bytes = objs[s["obj_idx"]][1]
            dst_off = sec_rva[(s["obj_idx"], s["idx"])] - payload_rva
            img[dst_off : dst_off + s["size"]] = elf_bytes[s["offset"] : s["offset"] + s["size"]]

    # Pass 1: Collect per-object symbol tables and defined global/weak symbols
    global_defs: dict[str, int] = {
        "__bss_start": bss_start_rva,
        "__bss_end": bss_end_rva,
    }
    global_binds: dict[str, int] = {
        "__bss_start": STB_GLOBAL,
        "__bss_end": STB_GLOBAL,
    }
    obj_symbols: list[list[dict]] = []

    for obj_idx, (label, elf_bytes) in enumerate(objs):
        sections = obj_sections[obj_idx]
        symtab_sec = next((s for s in sections if s["type"] == SHT_SYMTAB), None)
        if symtab_sec is None:
            obj_symbols.append([])
            continue
        strtab_sec = sections[symtab_sec["link"]]
        strtab = elf_bytes[strtab_sec["offset"] : strtab_sec["offset"] + strtab_sec["size"]]
        sym_count = symtab_sec["size"] // symtab_sec["entsize"]
        symbols: list[dict] = []

        for i in range(sym_count):
            st_name, st_info, _st_other, st_shndx, st_value, _st_size = struct.unpack_from(
                "<IBBHQQ", elf_bytes, symtab_sec["offset"] + i * symtab_sec["entsize"]
            )
            name = read_cstr(strtab, st_name)
            st_bind = st_info >> 4

            if st_shndx == SHN_COMMON:
                raise ValueError(f"{label}: SHN_COMMON symbol '{name}' unsupported; use -fno-common")

            if name in ("__bss_start", "__bss_end"):
                rva = global_defs[name]
            elif st_shndx == SHN_UNDEF:
                rva = None
            elif (obj_idx, st_shndx) in sec_rva:
                rva = sec_rva[(obj_idx, st_shndx)] + st_value
            else:
                rva = st_value

            if st_shndx != SHN_UNDEF and st_bind != STB_LOCAL and name and rva is not None:
                if name in global_defs and name not in ("__bss_start", "__bss_end"):
                    prev_bind = global_binds[name]
                    if prev_bind == STB_GLOBAL and st_bind == STB_GLOBAL:
                        raise ValueError(f"Duplicate global symbol '{name}' (seen in {label})")
                    if prev_bind == STB_WEAK and st_bind == STB_GLOBAL:
                        global_defs[name] = rva
                        global_binds[name] = STB_GLOBAL
                else:
                    global_defs[name] = rva
                    global_binds[name] = st_bind

            symbols.append({"name": name, "shndx": st_shndx, "rva": rva, "info": st_info})
        obj_symbols.append(symbols)

    # Pass 2: Resolve undefined external symbols across objects
    for obj_idx, symbols in enumerate(obj_symbols):
        for sym in symbols:
            if sym["rva"] is None and sym["shndx"] == SHN_UNDEF and sym["name"]:
                sym["rva"] = global_defs.get(sym["name"])

    entry_rva = global_defs.get("_nomos_boot_entry")
    if entry_rva is None:
        raise ValueError("Missing global _nomos_boot_entry symbol across linked objects")

    # Pass 3: Apply AArch64 PC-relative RELA relocations across all objects
    for obj_idx, (label, elf_bytes) in enumerate(objs):
        sections = obj_sections[obj_idx]
        symbols = obj_symbols[obj_idx]
        for s in sections:
            if s["type"] != SHT_RELA or (obj_idx, s["info"]) not in sec_rva:
                continue
            target_sec_base = sec_rva[(obj_idx, s["info"])]
            rela_count = s["size"] // s["entsize"]
            for i in range(rela_count):
                r_offset, r_info, r_addend = struct.unpack_from(
                    "<QQq", elf_bytes, s["offset"] + i * s["entsize"]
                )
                sym_idx = r_info >> 32
                rtype = r_info & 0xFFFFFFFF
                sym = symbols[sym_idx]
                if sym["rva"] is None:
                    raise ValueError(f"{label}: Undefined external symbol in kernel: {sym['name']}")

                p_rva = target_sec_base + r_offset
                s_plus_a = sym["rva"] + r_addend
                buf_off = p_rva - payload_rva
                (insn,) = struct.unpack_from("<I", img, buf_off)

                if rtype in (R_AARCH64_ADR_PREL_PG_HI21, R_AARCH64_ADR_GOT_PAGE):
                    page_delta = ((s_plus_a & ~0xFFF) - (p_rva & ~0xFFF)) >> 12
                    if not (-(1 << 20) <= page_delta < (1 << 20)):
                        raise ValueError(f"{label}: ADRP out of +/-4GB range on {sym['name']}")
                    imm = page_delta & 0x1FFFFF
                    immlo = imm & 0x3
                    immhi = (imm >> 2) & 0x7FFFF
                    insn = (insn & 0x9F00001F) | (immlo << 29) | (immhi << 5)
                elif rtype == R_AARCH64_LD64_GOT_LO12_NC:
                    # ARM ELF64 GDAT->ADR relaxation: `ldr xd, [xn, :got_lo12:s]` -> `add xd, xn, :lo12:s`
                    if (insn & 0xFFC00000) != 0xF9400000:
                        raise ValueError(f"{label}: Unexpected insn 0x{insn:08x} for LD64_GOT_LO12_NC")
                    imm12 = s_plus_a & 0xFFF
                    insn = 0x91000000 | (imm12 << 10) | (insn & 0x3FF)
                elif rtype == R_AARCH64_ADR_PREL_LO21:
                    delta = s_plus_a - p_rva
                    imm = delta & 0x1FFFFF
                    immlo = imm & 0x3
                    immhi = (imm >> 2) & 0x7FFFF
                    insn = (insn & 0x9F00001F) | (immlo << 29) | (immhi << 5)
                elif rtype in (
                    R_AARCH64_ADD_ABS_LO12_NC,
                    R_AARCH64_LDST8_ABS_LO12_NC,
                    R_AARCH64_LDST16_ABS_LO12_NC,
                    R_AARCH64_LDST32_ABS_LO12_NC,
                    R_AARCH64_LDST64_ABS_LO12_NC,
                    R_AARCH64_LDST128_ABS_LO12_NC,
                ):
                    shift_map = {
                        R_AARCH64_ADD_ABS_LO12_NC: 0,
                        R_AARCH64_LDST8_ABS_LO12_NC: 0,
                        R_AARCH64_LDST16_ABS_LO12_NC: 1,
                        R_AARCH64_LDST32_ABS_LO12_NC: 2,
                        R_AARCH64_LDST64_ABS_LO12_NC: 3,
                        R_AARCH64_LDST128_ABS_LO12_NC: 4,
                    }
                    imm12 = ((s_plus_a & 0xFFF) >> shift_map[rtype]) & 0xFFF
                    insn = (insn & 0xFFC003FF) | (imm12 << 10)
                elif rtype in (R_AARCH64_CALL26, R_AARCH64_JUMP26):
                    delta_words = (s_plus_a - p_rva) >> 2
                    if not (-(1 << 25) <= delta_words < (1 << 25)):
                        raise ValueError(f"{label}: BL/B out of +/-128MB range on {sym['name']}")
                    insn = (insn & 0xFC000000) | (delta_words & 0x03FFFFFF)
                else:
                    raise ValueError(
                        f"{label}: Unsupported relocation type {rtype} on symbol {sym['name']}"
                    )

                struct.pack_into("<I", img, buf_off, insn)

    return bytes(img), entry_rva, total_mem_end_rva


def build_arm64_boot_image(objs: list[tuple[str, bytes]]) -> bytes:
    """Wrap linked payload behind a 64-byte ARM64 Linux-protocol `Image` header."""
    hdr_size = 64
    payload, entry_rva, total_mem_end = link_elf64_objects(objs, payload_rva=hdr_size)
    branch_words = entry_rva >> 2
    code0 = 0x14000000 | (branch_words & 0x03FFFFFF)  # b _nomos_boot_entry
    code1 = 0xD503201F  # nop
    text_offset = 0x80000
    image_size = total_mem_end
    flags = 1 << 1  # Little-endian, 4K/16K agnostic
    hdr = struct.pack(
        "<IIQQQQQQII",
        code0,
        code1,
        text_offset,
        image_size,
        flags,
        0,
        0,
        0,
        0x644D5241,  # "ARM\x64"
        0,
    )
    assert len(hdr) == 64
    return hdr + payload


def build_uefi_pe32plus(objs: list[tuple[str, bytes]]) -> bytes:
    """Wrap linked payload as a strict W^X 2-section 16KB-aligned UEFI PE32+ (`0xAA64`) binary."""
    sect_align = 0x4000
    text_rva = sect_align
    file_hdr_size = 0x200
    payload, entry_rva, total_mem_end = link_elf64_objects(objs, payload_rva=text_rva)
    text_virt_size = align_up(len(payload), sect_align)
    text_raw_size = align_up(len(payload), 0x200)
    bss_rva = text_rva + text_virt_size
    bss_virt_size = align_up(max(sect_align, total_mem_end - bss_rva), sect_align)
    size_of_image = align_up(bss_rva + bss_virt_size, sect_align)

    pe = bytearray(file_hdr_size + text_raw_size)
    # MS-DOS stub
    struct.pack_into("<2s", pe, 0x00, b"MZ")
    struct.pack_into("<I", pe, 0x3C, 0x40)  # e_lfanew = 0x40

    # PE signature + COFF File Header (20 bytes at 0x44)
    struct.pack_into("<4s", pe, 0x40, b"PE\x00\x00")
    opt_hdr_size = 112 + 16 * 8  # 240 bytes
    characteristics = 0x0002 | 0x0020 | 0x0200
    struct.pack_into(
        "<HHIIIHH",
        pe,
        0x44,
        0xAA64,
        2,
        0,
        0,
        0,
        opt_hdr_size,
        characteristics,
    )

    # PE32+ Optional Header at 0x58
    opt_off = 0x58
    struct.pack_into(
        "<HBBIIIIIQIIHHHHHHIIIIHHQQQQII",
        pe,
        opt_off,
        0x020B,
        0,
        0,
        text_raw_size,
        0,
        bss_virt_size,
        entry_rva,
        text_rva,
        0x0,
        sect_align,
        0x200,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        size_of_image,
        file_hdr_size,
        0,
        10,  # IMAGE_SUBSYSTEM_EFI_APPLICATION
        0,
        0,
        0,
        0,
        0,
        0,
        16,
    )

    # Section 1: `.text` (CODE | EXEC | READ — strictly non-writable for EDK2 W^X)
    sec_off = opt_off + opt_hdr_size
    text_chars = 0x00000020 | 0x20000000 | 0x40000000
    struct.pack_into(
        "<8sIIIIIIHHI",
        pe,
        sec_off,
        b".text\x00\x00\x00",
        len(payload),
        text_rva,
        text_raw_size,
        file_hdr_size,
        0,
        0,
        0,
        0,
        text_chars,
    )

    # Section 2: `.bss` (UNINITIALIZED_DATA | READ | WRITE — strictly non-executable for EDK2 W^X)
    bss_chars = 0x00000080 | 0x40000000 | 0x80000000
    struct.pack_into(
        "<8sIIIIIIHHI",
        pe,
        sec_off + 40,
        b".bss\x00\x00\x00\x00",
        bss_virt_size,
        bss_rva,
        0,
        0,
        0,
        0,
        0,
        0,
        bss_chars,
    )

    pe[file_hdr_size : file_hdr_size + len(payload)] = payload
    return bytes(pe)


def build_test_disk_image() -> bytes:
    """Create a 512 KB raw virtual disk (1024 sectors) with ^DiskSuperblock at Sector 0."""
    disk = bytearray(524288)
    struct.pack_into(
        "<IHHIIIIII32s",
        disk,
        0,
        0x4E52444E,
        2,
        1,
        168,
        64,
        128,
        2,
        0,
        0,
        b"\x00" * 32,
    )
    struct.pack_into("<BBHIiI", disk, 64, 12, 0, 0, 0, 16, 0)
    struct.pack_into("<BBHIiI", disk, 80, 11, 0, 0, 1, 16, 0)
    struct.pack_into("<BBHIq", disk, 96, 7, 0, 0, 1, 0)
    struct.pack_into("<BBHIq", disk, 112, 2, 0, 0, 0, 2027)
    struct.pack_into("<iIiI", disk, 128, 144 - 128, 14, 159 - 136, 7)
    disk[144:159] = b"DiskSuperblock\x00"
    disk[159:167] = b"version\x00"
    return bytes(disk)


def main() -> int:
    if len(sys.argv) < 4:
        print(
            "Usage: pack_image.py <out_arm64.img> <out_BOOTAA64.EFI> <out_disk.img> <obj1.o> [<obj2.o> ...]",
            file=sys.stderr,
        )
        return 1

    # Support both multi-object `<out_img> <out_efi> <out_disk> <objs...>` and legacy `<obj.o> <out_img> <out_efi> [out_disk]`
    if sys.argv[1].endswith(".o"):
        obj_paths = [Path(sys.argv[1])]
        img_path = Path(sys.argv[2])
        efi_path = Path(sys.argv[3])
        disk_path = Path(sys.argv[4]) if len(sys.argv) >= 5 else None
    else:
        img_path = Path(sys.argv[1])
        efi_path = Path(sys.argv[2])
        disk_path = Path(sys.argv[3])
        obj_paths = [Path(p) for p in sys.argv[4:]]

    if not obj_paths:
        print("Error: At least one input .o file is required", file=sys.stderr)
        return 1

    objs = [(str(p), p.read_bytes()) for p in obj_paths]
    img_bytes = build_arm64_boot_image(objs)
    efi_bytes = build_uefi_pe32plus(objs)

    img_path.parent.mkdir(parents=True, exist_ok=True)
    efi_path.parent.mkdir(parents=True, exist_ok=True)
    img_path.write_bytes(img_bytes)
    efi_path.write_bytes(efi_bytes)
    if disk_path is not None:
        disk_path.parent.mkdir(parents=True, exist_ok=True)
        disk_path.write_bytes(build_test_disk_image())
    print(
        f"[pack_image] Linked {len(objs)} object(s) -> {img_path} ({len(img_bytes)} B) & {efi_path} ({len(efi_bytes)} B)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
