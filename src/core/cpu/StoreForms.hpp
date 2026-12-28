// HydrogenVM — which instructions write to memory, and where one of them does ("Rule hunter", runtime/NumberRules.hpp).
#pragma once
#include <cstdint>
#include <optional>

namespace Hydrogen::CPU {

// base + (minus) (imm + (rm << or >> shift)), or only base where the register moves on afterwards.
struct StoreForm {
    uint8_t rn = 0, rm = 0xFF;      // 0xFF: no register is added
    uint8_t shiftType = 0, shift = 0;
    uint8_t size = 4, cond = 14;
    bool minus = false, post = false;
    uint32_t imm = 0;
};

// Whether an instruction may write to memory. For Thumb, `insn` is hw1 << 16 | hw2, with 0 for hw2 where there is none.
inline bool mayStore(bool thumb, uint32_t insn) {
    if (!thumb) {
        if (insn >> 28 == 15) return (insn & 0xFF100000u) == 0xF4000000u;                          // VST1...4
        const uint32_t kind = insn >> 25 & 7;
        if (kind == 2 || (kind == 3 && !(insn & 0x10))) return !(insn & 1u << 20);                 // STR, STRB
        if (kind == 0) {
            if ((insn & 0x0F8000F0u) == 0x01800090u) return !(insn & 1u << 20);                    // STREX...
            if ((insn & 0x0FB00FF0u) == 0x01000090u) return true;                                  // SWP, SWPB
            const uint32_t op = insn >> 5 & 3;
            return (insn & 0x90) == 0x90 && op && !(insn & 1u << 20) && op != 2;                   // STRH, STRD
        }
        if (kind == 4 || kind == 6) return !(insn & 1u << 20);                                     // STM, VSTR, VSTM
        return false;
    }
    const uint32_t a = insn >> 16;
    if (a >> 11 < 0x1D) {
        const uint32_t top = a >> 11;
        if (a >> 12 == 5) return (a & 0x0E00) <= 0x0400;                                           // STR, STRH, STRB + register
        return top == 0x0C || top == 0x0E || top == 0x10 || top == 0x12 || top == 0x18 || (a & 0xFE00) == 0xB400;
    }
    if (a & 0x10) return false;                                                                    // all of the rest load
    return (a & 0xFE00) == 0xE800 || (a & 0xFE00) == 0xF800 || (a & 0xFE00) == 0xEC00;
}

// Where a plain store of one number goes. Nothing for those that write several at once: they copy, and don't count.
inline std::optional<StoreForm> storeForm(bool thumb, uint32_t insn, uint32_t itCond = 14) {
    StoreForm f;
    if (!thumb) {
        if (insn >> 28 == 15) return std::nullopt;
        f.cond = uint8_t(insn >> 28);
        f.rn = insn >> 16 & 15;
        f.minus = !(insn & 1u << 23);
        const bool pre = insn & 1u << 24;
        const uint32_t kind = insn >> 25 & 7;
        if (insn & 1u << 20) return std::nullopt;
        if (kind == 2 || (kind == 3 && !(insn & 0x10))) {
            f.size = insn & 1u << 22 ? 1 : 4;
            f.post = !pre;
            if (kind == 2) f.imm = insn & 0xFFF;
            else { f.rm = insn & 15; f.shiftType = insn >> 5 & 3; f.shift = insn >> 7 & 31; }
        } else if (kind == 0 && (insn & 0x90) == 0x90 && ((insn >> 5 & 3) == 1 || (insn >> 5 & 3) == 3)) {
            f.size = (insn >> 5 & 3) == 1 ? 2 : 8;
            f.post = !pre;
            if (insn & 1u << 22) f.imm = (insn >> 4 & 0xF0) | (insn & 15);
            else f.rm = insn & 15;
        } else if ((insn & 0x0F300E00u) == 0x0D000A00u) {
            f.size = insn & 0x100 ? 8 : 4;
            f.imm = (insn & 0xFF) * 4;
        } else return std::nullopt;
    } else {
        const uint32_t a = insn >> 16, b = insn & 0xFFFF;
        f.cond = uint8_t(itCond);
        if (a >> 11 < 0x1D) {
            const uint32_t imm5 = a >> 6 & 31;
            f.rn = a >> 3 & 7;
            switch (a >> 11) {
                case 0x0A: case 0x0B:
                    if ((a & 0x0E00) > 0x0400) return std::nullopt;
                    f.rm = a >> 6 & 7;
                    f.size = (a & 0x0E00) == 0 ? 4 : (a & 0x0E00) == 0x0200 ? 2 : 1;
                    break;
                case 0x0C: f.imm = imm5 * 4; break;
                case 0x0E: f.imm = imm5; f.size = 1; break;
                case 0x10: f.imm = imm5 * 2; f.size = 2; break;
                case 0x12: f.imm = (a & 0xFF) * 4; f.rn = 13; break;
                default: return std::nullopt;
            }
        } else {
            f.rn = a & 15;
            if ((a & 0xFF10) == 0xF800 && (a >> 5 & 3) != 3) {
                f.size = uint8_t(1u << (a >> 5 & 3));
                if (a & 0x80) f.imm = b & 0xFFF;
                else if (b & 0x800) { f.imm = b & 0xFF; f.minus = !(b & 0x200); f.post = !(b & 0x400); }
                else if (!(b & 0x0FC0)) { f.rm = b & 15; f.shift = b >> 4 & 3; }
                else return std::nullopt;
            } else if ((a & 0xFE50) == 0xE840 && (a & 0x0120)) {
                f.size = 8; f.imm = (b & 0xFF) * 4; f.minus = !(a & 0x80); f.post = !(a & 0x100);
            } else if ((a & 0xFF30) == 0xED00 && (b & 0x0E00) == 0x0A00) {
                f.size = b & 0x100 ? 8 : 4; f.imm = (b & 0xFF) * 4; f.minus = !(a & 0x80);
            } else return std::nullopt;
        }
    }
    if (f.rn == 15 || f.rm == 15) return std::nullopt;
    // A shift by 0 has a meaning of its own for all but LSL. No compiler writes one for a store.
    if (f.rm != 0xFF && f.shiftType && !f.shift) return std::nullopt;
    return f;
}

inline uint32_t storeAddress(const StoreForm& f, const uint32_t* r) {
    if (f.post) return r[f.rn];
    uint32_t off = f.imm;
    if (f.rm != 0xFF) {
        const uint32_t v = r[f.rm];
        off = f.shiftType == 0 ? v << f.shift : f.shiftType == 1 ? v >> f.shift : f.shiftType == 2 ? uint32_t(int32_t(v) >> f.shift) : (v >> f.shift | v << (32 - f.shift));
    }
    return f.minus ? r[f.rn] - off : r[f.rn] + off;
}

} // namespace Hydrogen::CPU
