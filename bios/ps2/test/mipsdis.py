#!/usr/bin/env python3
"""Trình dịch ngược MIPS tối giản cho việc gỡ lỗi BIOS PS2.

Đọc từ stdin các dòng "địa chỉ: từ từ từ ..." (định dạng của tham số dump= trong runcore) và in mỗi lệnh một dòng.
Chỉ giải mã các lệnh thường gặp; lệnh lạ in dưới dạng .word.

    runcore ... dump=297b10:64 | python mipsdis.py
"""
import re
import sys

REG = ["zero", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
       "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"]

SPECIAL = {0x20: "add", 0x21: "addu", 0x22: "sub", 0x23: "subu", 0x24: "and", 0x25: "or", 0x26: "xor", 0x27: "nor",
           0x2A: "slt", 0x2B: "sltu", 0x2C: "dadd", 0x2D: "daddu", 0x2E: "dsub", 0x2F: "dsubu",
           0x04: "sllv", 0x06: "srlv", 0x07: "srav", 0x0A: "movz", 0x0B: "movn"}
SHIFT = {0x00: "sll", 0x02: "srl", 0x03: "sra", 0x38: "dsll", 0x3A: "dsrl", 0x3B: "dsra", 0x3C: "dsll32",
         0x3E: "dsrl32", 0x3F: "dsra32"}
IMM = {0x08: "addi", 0x09: "addiu", 0x0A: "slti", 0x0B: "sltiu", 0x0C: "andi", 0x0D: "ori", 0x0E: "xori",
       0x18: "daddi", 0x19: "daddiu"}
MEM = {0x20: "lb", 0x21: "lh", 0x23: "lw", 0x24: "lbu", 0x25: "lhu", 0x27: "lwu", 0x28: "sb", 0x29: "sh",
       0x2B: "sw", 0x37: "ld", 0x3F: "sd", 0x1E: "lq", 0x1F: "sq", 0x31: "lwc1", 0x39: "swc1",
       0x22: "lwl", 0x26: "lwr", 0x2A: "swl", 0x2E: "swr", 0x1A: "ldl", 0x1B: "ldr", 0x2C: "sdl", 0x2D: "sdr"}
BRANCH = {0x04: "beq", 0x05: "bne", 0x14: "beql", 0x15: "bnel"}
BRANCHZ = {0x06: "blez", 0x07: "bgtz", 0x16: "blezl", 0x17: "bgtzl"}
REGIMM = {0x00: "bltz", 0x01: "bgez", 0x02: "bltzl", 0x03: "bgezl", 0x10: "bltzal", 0x11: "bgezal"}


def signed16(value):
    return value - 0x10000 if value & 0x8000 else value


def decode(address, word):
    op = word >> 26
    rs, rt, rd, sa, fn = (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31, (word >> 6) & 31, word & 63
    imm = word & 0xFFFF
    target = (address + 4 + (signed16(imm) << 2)) & 0xFFFFFFFF
    if word == 0:
        return "nop"
    if op == 0:
        if fn in SPECIAL:
            return f"{SPECIAL[fn]} {REG[rd]}, {REG[rs]}, {REG[rt]}"
        if fn in SHIFT:
            return f"{SHIFT[fn]} {REG[rd]}, {REG[rt]}, {sa}"
        if fn == 0x08:
            return f"jr {REG[rs]}"
        if fn == 0x09:
            return f"jalr {REG[rs]}"
        if fn == 0x0C:
            return "syscall"
        if fn == 0x0D:
            return f"break {(word >> 16) & 0x3FF}"
        if fn in (0x10, 0x12):
            return f"{'mfhi' if fn == 0x10 else 'mflo'} {REG[rd]}"
        if fn in (0x18, 0x19, 0x1A, 0x1B):
            return f"{['mult', 'multu', 'div', 'divu'][fn - 0x18]} {REG[rs]}, {REG[rt]}"
        if fn == 0x0F:
            return "sync"
    if op == 1 and rt in REGIMM:
        return f"{REGIMM[rt]} {REG[rs]}, {target:08x}"
    if op in (2, 3):
        return f"{'j' if op == 2 else 'jal'} {((address + 4) & 0xF0000000) | ((word & 0x03FFFFFF) << 2):08x}"
    if op in BRANCH:
        return f"{BRANCH[op]} {REG[rs]}, {REG[rt]}, {target:08x}"
    if op in BRANCHZ:
        return f"{BRANCHZ[op]} {REG[rs]}, {target:08x}"
    if op in IMM:
        shown = signed16(imm) if op in (0x08, 0x09, 0x0A, 0x0B, 0x18, 0x19) else imm
        return f"{IMM[op]} {REG[rt]}, {REG[rs]}, {shown:#x}"
    if op == 0x0F:
        return f"lui {REG[rt]}, {imm:#x}"
    if op in MEM:
        name = f"f{rt}" if op in (0x31, 0x39) else REG[rt]
        return f"{MEM[op]} {name}, {signed16(imm):#x}({REG[rs]})"
    if op == 0x10:
        if rs == 0:
            return f"mfc0 {REG[rt]}, ${rd}"
        if rs == 4:
            return f"mtc0 {REG[rt]}, ${rd}"
        if word == 0x42000018:
            return "eret"
        if word == 0x42000038:
            return "ei"
        if word == 0x42000039:
            return "di"
    return f".word {word:#010x}"


def main():
    for line in sys.stdin:
        match = re.match(r"\s*([0-9a-fA-F]{8}):((?:\s+[0-9a-fA-F]{8})+)\s*$", line)
        if not match:
            continue
        address = int(match.group(1), 16)
        for text in match.group(2).split():
            word = int(text, 16)
            print(f"{address:08x}: {word:08x}  {decode(address, word)}")
            address += 4


if __name__ == "__main__":
    main()
