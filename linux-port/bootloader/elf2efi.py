#!/usr/bin/env python3
"""
elf2efi.py - Convert linked ARM32 Thumb-2 ELF (with --emit-relocs) into a
strictly compliant ARM32 PE32 EFI Application (Machine = 0x01c2, Subsystem = 10),
matching Nokia Lumia 1020 Qualcomm EDK2 PeCoffLoader requirements.
"""

import struct
import sys

IMAGE_BASE = 0x10000000
SEC_ALIGN = 0x1000
FILE_ALIGN = 0x1000

# ARM ELF relocation types
R_ARM_NONE = 0
R_ARM_PC24 = 1
R_ARM_ABS32 = 2
R_ARM_REL32 = 3
R_ARM_THM_CALL = 10
R_ARM_CALL = 28
R_ARM_JUMP24 = 29
R_ARM_THM_JUMP24 = 30
R_ARM_TARGET1 = 38
R_ARM_V4BX = 40
R_ARM_PREL31 = 42
R_ARM_MOVW_ABS_NC = 43
R_ARM_MOVT_ABS = 44
R_ARM_THM_MOVW_ABS_NC = 47
R_ARM_THM_MOVT_ABS = 48
R_ARM_THM_JUMP11 = 102
R_ARM_THM_JUMP8 = 103

PC_REL_SKIP = {
    R_ARM_NONE,
    R_ARM_PC24,
    R_ARM_REL32,
    R_ARM_THM_CALL,
    R_ARM_CALL,
    R_ARM_JUMP24,
    R_ARM_THM_JUMP24,
    R_ARM_V4BX,
    R_ARM_PREL31,
    R_ARM_THM_JUMP11,
    R_ARM_THM_JUMP8,
}

ABS32_TYPES = {R_ARM_ABS32, R_ARM_TARGET1}


def align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def parse_elf32(data: bytes):
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError("Not a little-endian ELF32 file")
    e_entry, e_phoff, e_shoff = struct.unpack_from("<III", data, 24)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 46)

    shdrs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        fields = struct.unpack_from("<IIIIIIIIII", data, off)
        shdrs.append({
            "idx": i,
            "sh_name": fields[0],
            "sh_type": fields[1],
            "sh_flags": fields[2],
            "sh_addr": fields[3],
            "sh_offset": fields[4],
            "sh_size": fields[5],
            "sh_link": fields[6],
            "sh_info": fields[7],
            "sh_addralign": fields[8],
            "sh_entsize": fields[9],
        })

    strtab_sh = shdrs[e_shstrndx]
    strtab = data[strtab_sh["sh_offset"]:strtab_sh["sh_offset"] + strtab_sh["sh_size"]]
    for sh in shdrs:
        end = strtab.find(b"\x00", sh["sh_name"])
        sh["name"] = strtab[sh["sh_name"]:end].decode("ascii", "replace")
    return e_entry, shdrs


def build_reloc_section(rvas):
    if not rvas:
        # Emit a minimal valid empty relocation block (1 dummy ABSOLUTE entry)
        return struct.pack("<IIHH", 0x1000, 12, 0, 0)
    rvas = sorted(set(rvas))
    pages = {}
    for rva in rvas:
        page = rva & ~0xFFF
        pages.setdefault(page, []).append(rva & 0xFFF)
    out = bytearray()
    for page in sorted(pages.keys()):
        offs = pages[page]
        entries = [(3 << 12) | o for o in offs]  # IMAGE_REL_BASED_HIGHLOW = 3
        if len(entries) % 2 == 1:
            entries.append(0)  # IMAGE_REL_BASED_ABSOLUTE padding for 4-byte block align
        blk_sz = 8 + len(entries) * 2
        out += struct.pack("<II", page, blk_sz)
        for ent in entries:
            out += struct.pack("<H", ent)
    return bytes(out)


def pe_checksum(pe_bytes: bytes, csum_offset: int) -> int:
    buf = bytearray(pe_bytes)
    struct.pack_into("<I", buf, csum_offset, 0)
    if len(buf) % 2 == 1:
        buf.append(0)
    s = 0
    for i in range(0, len(buf), 2):
        s += buf[i] | (buf[i + 1] << 8)
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    return (s + len(pe_bytes)) & 0xFFFFFFFF


def convert(elf_path: str, efi_path: str):
    elf = open(elf_path, "rb").read()
    e_entry, shdrs = parse_elf32(elf)

    by_name = {s["name"]: s for s in shdrs}
    text_sh = by_name[".text"]
    data_sh = by_name.get(".data")
    bss_sh = by_name.get(".bss")

    if text_sh["sh_addr"] != IMAGE_BASE + 0x1000:
        raise ValueError(f".text expected at {hex(IMAGE_BASE + 0x1000)}, got {hex(text_sh['sh_addr'])}")

    text_raw = elf[text_sh["sh_offset"]:text_sh["sh_offset"] + text_sh["sh_size"]]
    text_rva = text_sh["sh_addr"] - IMAGE_BASE
    text_vsz = text_sh["sh_size"]
    text_rsz = align_up(text_vsz, FILE_ALIGN)

    # Combine .data and .bss into one PE .data section (exact VMA layout from ELF!)
    data_rva = align_up(text_rva + text_vsz, SEC_ALIGN)
    if data_sh and data_sh["sh_size"] > 0:
        if data_sh["sh_addr"] - IMAGE_BASE != data_rva:
            raise ValueError(f".data RVA mismatch: {hex(data_sh['sh_addr'] - IMAGE_BASE)} vs {hex(data_rva)}")
        data_bytes = bytearray(elf[data_sh["sh_offset"]:data_sh["sh_offset"] + data_sh["sh_size"]])
    else:
        data_bytes = bytearray()

    data_end_rva = data_rva + len(data_bytes)
    if bss_sh and bss_sh["sh_size"] > 0:
        bss_rva = bss_sh["sh_addr"] - IMAGE_BASE
        if bss_rva < data_end_rva:
            raise ValueError("BSS overlaps .data")
        data_vsz = (bss_rva + bss_sh["sh_size"]) - data_rva
    else:
        data_vsz = max(len(data_bytes), 4)
    # Zero-fill raw data up to FileAlignment (BSS lives in virtual tail > SizeOfRawData)
    data_rsz = align_up(len(data_bytes), FILE_ALIGN) if len(data_bytes) > 0 else FILE_ALIGN

    # Collect absolute relocations from SHT_REL (type 9) sections targeting .text or .data
    reloc_rvas = []
    valid_target_sh = {text_sh["idx"]}
    if data_sh:
        valid_target_sh.add(data_sh["idx"])

    for sh in shdrs:
        if sh["sh_type"] == 9 and sh["sh_info"] in valid_target_sh:  # SHT_REL
            off = sh["sh_offset"]
            end = off + sh["sh_size"]
            while off + 8 <= end:
                r_offset, r_info = struct.unpack_from("<II", elf, off)
                r_type = r_info & 0xFF
                off += 8
                if r_type in PC_REL_SKIP:
                    continue
                if r_type in ABS32_TYPES:
                    rva = r_offset - IMAGE_BASE
                    if rva < 0x1000:
                        raise ValueError(f"Unexpected relocation RVA {hex(rva)}")
                    reloc_rvas.append(rva)
                else:
                    raise ValueError(
                        f"Unsupported ARM relocation type {r_type} at {hex(r_offset)} in {sh['name']}! "
                        f"Compile with -mword-relocations."
                    )

    reloc_raw = build_reloc_section(reloc_rvas)
    reloc_rva = align_up(data_rva + data_vsz, SEC_ALIGN)
    reloc_vsz = len(reloc_raw)
    reloc_rsz = align_up(reloc_vsz, FILE_ALIGN)

    size_of_headers = FILE_ALIGN
    size_of_image = align_up(reloc_rva + reloc_vsz, SEC_ALIGN)
    entry_rva = e_entry - IMAGE_BASE

    # File offsets
    text_ptr = size_of_headers
    data_ptr = text_ptr + text_rsz
    reloc_ptr = data_ptr + data_rsz

    # Build DOS header + PE header
    hdr = bytearray(size_of_headers)
    hdr[0:2] = b"MZ"
    e_lfanew = 0x80
    struct.pack_into("<I", hdr, 0x3C, e_lfanew)

    # PE Signature + COFF File Header
    hdr[e_lfanew:e_lfanew + 4] = b"PE\x00\x00"
    struct.pack_into(
        "<HHIIIHH",
        hdr,
        e_lfanew + 4,
        0x01C2,  # IMAGE_FILE_MACHINE_THUMB (exact match to Lumia 1020 bootarm.efi / batt.efi)
        3,       # NumberOfSections (.text, .data, .reloc)
        0,       # TimeDateStamp
        0,       # PointerToSymbolTable
        0,       # NumberOfSymbols
        224,     # SizeOfOptionalHeader (PE32 with 16 DataDirs)
        0x2122,  # EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE | 32BIT_MACHINE | DLL
    )

    opt_off = e_lfanew + 24
    struct.pack_into(
        "<HBBIIIIIIIII",
        hdr,
        opt_off,
        0x010B,       # PE32 magic
        14, 0,        # Major/MinorLinkerVersion
        text_rsz,     # SizeOfCode
        data_rsz + reloc_rsz,  # SizeOfInitializedData
        max(0, data_vsz - len(data_bytes)),  # SizeOfUninitializedData
        entry_rva,    # AddressOfEntryPoint (bit 0 = 1 for Thumb-2!)
        text_rva,     # BaseOfCode
        data_rva,     # BaseOfData
        IMAGE_BASE,   # ImageBase
        SEC_ALIGN,    # SectionAlignment
        FILE_ALIGN,   # FileAlignment
    )
    # OS/Image/Subsystem versions
    struct.pack_into("<HHHHHH", hdr, opt_off + 40, 0, 0, 0, 0, 0, 0)
    # Win32VersionValue=0, SizeOfImage, SizeOfHeaders, CheckSum, Subsystem=10 (EFI_APPLICATION), DllCharacteristics=0
    csum_off = opt_off + 64
    struct.pack_into(
        "<IIIIHH",
        hdr,
        opt_off + 52,
        0,
        size_of_image,
        size_of_headers,
        0,   # CheckSum filled later
        10,  # IMAGE_SUBSYSTEM_EFI_APPLICATION
        0,   # DllCharacteristics
    )
    # Stack/Heap reserve & commit, LoaderFlags, NumberOfRvaAndSizes=16
    struct.pack_into("<IIIIII", hdr, opt_off + 72, 0, 0, 0, 0, 0, 16)
    # DataDirectory[5] = Base Relocation Table
    struct.pack_into("<II", hdr, opt_off + 96 + 5 * 8, reloc_rva, reloc_vsz)

    # Section Headers (3 x 40 bytes)
    sec_off = opt_off + 224
    sections = [
        (b".text\x00\x00\x00", text_vsz, text_rva, text_rsz, text_ptr, 0x60000020),
        (b".data\x00\x00\x00", data_vsz, data_rva, data_rsz, data_ptr, 0xC0000040),
        (b".reloc\x00\x00", reloc_vsz, reloc_rva, reloc_rsz, reloc_ptr, 0x42000040),
    ]
    for idx, (name, vsz, vaddr, rsz, rptr, chars) in enumerate(sections):
        struct.pack_into("<8sIIIIIIHHI", hdr, sec_off + idx * 40, name, vsz, vaddr, rsz, rptr, 0, 0, 0, 0, chars)

    out = bytearray(hdr)
    out += text_raw + b"\x00" * (text_rsz - len(text_raw))
    out += bytes(data_bytes) + b"\x00" * (data_rsz - len(data_bytes))
    out += reloc_raw + b"\x00" * (reloc_rsz - len(reloc_raw))

    csum = pe_checksum(bytes(out), csum_off)
    struct.pack_into("<I", out, csum_off, csum)

    with open(efi_path, "wb") as f:
        f.write(out)

    print(
        f"[elf2efi] Built {efi_path} ({len(out)} B): machine=0x01c2 subsys=10 "
        f"entry={hex(entry_rva)} (Thumb={entry_rva & 1}) "
        f"text={hex(text_vsz)} data={hex(data_vsz)} relocs={len(reloc_rvas)} csum={hex(csum)}"
    )


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} input.elf output.efi", file=sys.stderr)
        sys.exit(1)
    convert(sys.argv[1], sys.argv[2])
