#include "cpu.h"
#include "memory.h"

// NMOS 6502 base cycle counts (undocumented opcodes treated as NOPs)
const uint8_t CPU6502::instructionCycles[256] = {
    7, 6, 2, 8, 3, 3, 5, 5, 3, 2, 2, 2, 4, 4, 6, 6,
    2, 5, 2, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
    6, 6, 2, 8, 3, 3, 5, 5, 4, 2, 2, 2, 4, 4, 6, 6,
    2, 5, 2, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
    6, 6, 2, 8, 3, 3, 5, 5, 3, 2, 2, 2, 3, 4, 6, 6,
    2, 5, 2, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
    6, 6, 2, 8, 3, 3, 5, 5, 4, 2, 2, 2, 5, 4, 6, 6,
    2, 5, 2, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
    2, 6, 2, 6, 3, 3, 3, 3, 2, 2, 2, 2, 4, 4, 4, 4,
    2, 6, 2, 6, 4, 4, 4, 4, 2, 5, 2, 5, 5, 5, 5, 5,
    2, 6, 2, 6, 3, 3, 3, 3, 2, 2, 2, 2, 4, 4, 4, 4,
    2, 5, 2, 5, 4, 4, 4, 4, 2, 4, 2, 4, 4, 4, 4, 4,
    2, 6, 2, 8, 3, 3, 5, 5, 2, 2, 2, 2, 4, 4, 6, 6,
    2, 5, 2, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
    2, 6, 2, 8, 3, 3, 5, 5, 2, 2, 2, 2, 4, 4, 6, 6,
    2, 5, 2, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7
};

// 65C02 base cycle counts
const uint8_t CPU6502::instructionCycles65C02[256] = {
    7, 6, 2, 1, 5, 3, 5, 1, 3, 2, 2, 1, 6, 4, 6, 1,
    2, 5, 5, 1, 5, 4, 6, 1, 2, 4, 2, 1, 6, 4, 6, 1,
    6, 6, 2, 1, 3, 3, 5, 1, 4, 2, 2, 1, 4, 4, 6, 1,
    2, 5, 5, 1, 4, 4, 6, 1, 2, 4, 2, 1, 4, 4, 6, 1,
    6, 6, 2, 1, 3, 3, 5, 1, 3, 2, 2, 1, 3, 4, 6, 1,
    2, 5, 5, 1, 4, 4, 6, 1, 2, 4, 3, 1, 8, 4, 6, 1,
    6, 6, 2, 1, 3, 3, 5, 1, 4, 2, 2, 1, 6, 4, 6, 1,
    2, 5, 5, 1, 4, 4, 6, 1, 2, 4, 4, 1, 6, 4, 6, 1,
    3, 6, 2, 1, 3, 3, 3, 1, 2, 2, 2, 1, 4, 4, 4, 1,
    2, 6, 5, 1, 4, 4, 4, 1, 2, 5, 2, 1, 4, 5, 5, 1,
    2, 6, 2, 1, 3, 3, 3, 1, 2, 2, 2, 1, 4, 4, 4, 1,
    2, 5, 5, 1, 4, 4, 4, 1, 2, 4, 2, 1, 4, 4, 4, 1,
    2, 6, 2, 1, 3, 3, 5, 1, 2, 2, 2, 1, 4, 4, 6, 1,
    2, 5, 5, 1, 4, 4, 6, 1, 2, 4, 3, 1, 4, 4, 7, 1,
    2, 6, 2, 1, 3, 3, 5, 1, 2, 2, 2, 1, 4, 4, 6, 1,
    2, 5, 5, 1, 4, 4, 6, 1, 2, 4, 4, 1, 4, 4, 7, 1
};

// Opcodes that take one extra cycle when an indexed read crosses a page
static bool pagePenalty(uint8_t op, bool cmos) {
    switch (op) {
    case 0x11: case 0x31: case 0x51: case 0x71: case 0xB1: case 0xD1: case 0xF1: // (zp),Y
    case 0x19: case 0x39: case 0x59: case 0x79: case 0xB9: case 0xD9: case 0xF9: case 0xBE: // abs,Y
    case 0x1D: case 0x3D: case 0x5D: case 0x7D: case 0xBD: case 0xDD: case 0xFD: case 0xBC: // abs,X
        return true;
    case 0x3C: case 0x1E: case 0x3E: case 0x5E: case 0x7E:
        return cmos;
    default:
        return false;
    }
}

// Memory access
uint8_t CPU6502::readByte(uint16_t address) { return mem->read(address); }
void CPU6502::writeByte(uint16_t address, uint8_t value) { mem->write(address, value); }

uint16_t CPU6502::readWord(uint16_t address) {
    return readByte(address) | (readByte(address + 1) << 8);
}

void CPU6502::reset() {
    regSP = (uint8_t)(regSP - 3);
    setFlag(FLAG_INTERRUPT, true);
    if (is65C02) setFlag(FLAG_DECIMAL, false);
    regP |= FLAG_UNUSED;
    regPC = readWord(0xFFFC);
    irqRequested = nmiRequested = false;
    totalCycles += 7;
}

// Stack
void CPU6502::pushByte(uint8_t value) { writeByte(0x100 + regSP, value); regSP--; }
uint8_t CPU6502::pullByte() { regSP++; return readByte(0x100 + regSP); }
void CPU6502::pushWord(uint16_t value) { pushByte(value >> 8); pushByte(value & 0xFF); }
uint16_t CPU6502::pullWord() { uint8_t lo = pullByte(); uint8_t hi = pullByte(); return lo | (hi << 8); }

// Fetch
uint8_t CPU6502::fetchByte() { return readByte(regPC++); }
uint16_t CPU6502::fetchWord() { uint16_t value = readWord(regPC); regPC += 2; return value; }

// Flags
void CPU6502::setFlag(uint8_t flag, bool value) { if (value) regP |= flag; else regP &= ~flag; }
bool CPU6502::getFlag(uint8_t flag) const { return (regP & flag) != 0; }
void CPU6502::updateZN(uint8_t value) { setFlag(FLAG_ZERO, value == 0); setFlag(FLAG_NEGATIVE, (value & 0x80) != 0); }

// Addressing modes
uint16_t CPU6502::addrImmediate() { return regPC++; }
uint16_t CPU6502::addrZeroPage() { return fetchByte(); }
uint16_t CPU6502::addrZeroPageX() { return (fetchByte() + regX) & 0xFF; }
uint16_t CPU6502::addrZeroPageY() { return (fetchByte() + regY) & 0xFF; }
uint16_t CPU6502::addrAbsolute() { return fetchWord(); }
uint16_t CPU6502::addrAbsoluteX() {
    uint16_t base = fetchWord();
    uint16_t a = base + regX;
    pageCrossed = (base & 0xFF00) != (a & 0xFF00);
    return a;
}
uint16_t CPU6502::addrAbsoluteY() {
    uint16_t base = fetchWord();
    uint16_t a = base + regY;
    pageCrossed = (base & 0xFF00) != (a & 0xFF00);
    return a;
}
uint16_t CPU6502::addrIndirect() {
    uint16_t addr = fetchWord();
    if (!is65C02 && (addr & 0xFF) == 0xFF)  // NMOS page-wrap bug
        return readByte(addr) | (readByte(addr & 0xFF00) << 8);
    return readWord(addr);
}
uint16_t CPU6502::addrIndirectX() {
    uint8_t addr = (fetchByte() + regX) & 0xFF;
    return readByte(addr) | (readByte((addr + 1) & 0xFF) << 8);
}
uint16_t CPU6502::addrIndirectY() {
    uint8_t addr = fetchByte();
    uint16_t base = readByte(addr) | (readByte((addr + 1) & 0xFF) << 8);
    uint16_t a = base + regY;
    pageCrossed = (base & 0xFF00) != (a & 0xFF00);
    return a;
}
uint16_t CPU6502::addrZeroPageIndirect() {
    uint8_t addr = fetchByte();
    return readByte(addr) | (readByte((addr + 1) & 0xFF) << 8);
}
uint16_t CPU6502::addrAbsIndexedIndirect() {
    uint16_t addr = fetchWord() + regX;
    return readWord(addr);
}

// Arithmetic with BCD support
void CPU6502::doADC(uint8_t v) {
    unsigned c = getFlag(FLAG_CARRY) ? 1 : 0;
    if (getFlag(FLAG_DECIMAL)) {
        unsigned lo = (regA & 0x0F) + (v & 0x0F) + c;
        if (lo > 9) lo += 6;
        unsigned tmp = (lo & 0x0F) + (regA & 0xF0) + (v & 0xF0) + (lo > 0x0F ? 0x10 : 0);
        setFlag(FLAG_ZERO, ((regA + v + c) & 0xFF) == 0);
        setFlag(FLAG_NEGATIVE, (tmp & 0x80) != 0);
        setFlag(FLAG_OVERFLOW, ((regA ^ tmp) & 0x80) && !((regA ^ v) & 0x80));
        if ((tmp & 0x1F0) > 0x90) tmp += 0x60;
        setFlag(FLAG_CARRY, (tmp & 0xFF0) > 0xF0);
        regA = tmp & 0xFF;
        if (is65C02) { updateZN(regA); extraCycles++; }
    } else {
        unsigned r = regA + v + c;
        setFlag(FLAG_CARRY, r > 0xFF);
        setFlag(FLAG_OVERFLOW, ((regA ^ r) & (v ^ r) & 0x80) != 0);
        regA = r & 0xFF;
        updateZN(regA);
    }
}

void CPU6502::doSBC(uint8_t v) {
    unsigned borrow = getFlag(FLAG_CARRY) ? 0 : 1;
    unsigned r = regA - v - borrow;
    if (getFlag(FLAG_DECIMAL)) {
        int lo = (regA & 0x0F) - (v & 0x0F) - (int)borrow;
        int hi = (regA >> 4) - (v >> 4);
        if (lo < 0) { lo -= 6; hi--; }
        if (hi < 0) hi -= 6;
        setFlag(FLAG_CARRY, r < 0x100);
        setFlag(FLAG_OVERFLOW, ((regA ^ r) & (regA ^ v) & 0x80) != 0);
        updateZN(r & 0xFF);
        regA = ((hi << 4) | (lo & 0x0F)) & 0xFF;
        if (is65C02) { updateZN(regA); extraCycles++; }
    } else {
        setFlag(FLAG_CARRY, r < 0x100);
        setFlag(FLAG_OVERFLOW, ((regA ^ r) & (regA ^ v) & 0x80) != 0);
        regA = r & 0xFF;
        updateZN(regA);
    }
}

// Instructions
void CPU6502::ADC(uint16_t addr) { doADC(readByte(addr)); }
void CPU6502::SBC(uint16_t addr) { doSBC(readByte(addr)); }
void CPU6502::AND(uint16_t addr) { regA &= readByte(addr); updateZN(regA); }
void CPU6502::ASL(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_CARRY, (v & 0x80) != 0); v <<= 1; writeByte(addr, v); updateZN(v); }
void CPU6502::ASL_ACC() { setFlag(FLAG_CARRY, (regA & 0x80) != 0); regA <<= 1; updateZN(regA); }
void CPU6502::branch(bool cond) {
    int8_t offset = (int8_t)fetchByte();
    if (cond) {
        uint16_t target = regPC + offset;
        extraCycles += ((target & 0xFF00) != (regPC & 0xFF00)) ? 2 : 1;
        regPC = target;
    }
}
void CPU6502::BIT(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_ZERO, (regA & v) == 0); setFlag(FLAG_OVERFLOW, (v & 0x40) != 0); setFlag(FLAG_NEGATIVE, (v & 0x80) != 0); }
void CPU6502::BRK() {
    regPC++;
    pushWord(regPC);
    pushByte(regP | FLAG_BREAK | FLAG_UNUSED);
    setFlag(FLAG_INTERRUPT, true);
    if (is65C02) setFlag(FLAG_DECIMAL, false);
    regPC = readWord(0xFFFE);
}
void CPU6502::CMP(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_CARRY, regA >= v); updateZN(regA - v); }
void CPU6502::CPX(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_CARRY, regX >= v); updateZN(regX - v); }
void CPU6502::CPY(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_CARRY, regY >= v); updateZN(regY - v); }
void CPU6502::DEC(uint16_t addr) { uint8_t v = readByte(addr) - 1; writeByte(addr, v); updateZN(v); }
void CPU6502::EOR(uint16_t addr) { regA ^= readByte(addr); updateZN(regA); }
void CPU6502::INC(uint16_t addr) { uint8_t v = readByte(addr) + 1; writeByte(addr, v); updateZN(v); }
void CPU6502::JSR(uint16_t addr) { pushWord(regPC - 1); regPC = addr; }
void CPU6502::LDA(uint16_t addr) { regA = readByte(addr); updateZN(regA); }
void CPU6502::LDX(uint16_t addr) { regX = readByte(addr); updateZN(regX); }
void CPU6502::LDY(uint16_t addr) { regY = readByte(addr); updateZN(regY); }
void CPU6502::LSR(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_CARRY, (v & 0x01) != 0); v >>= 1; writeByte(addr, v); updateZN(v); }
void CPU6502::LSR_ACC() { setFlag(FLAG_CARRY, (regA & 0x01) != 0); regA >>= 1; updateZN(regA); }
void CPU6502::ORA(uint16_t addr) { regA |= readByte(addr); updateZN(regA); }
void CPU6502::PHP() { pushByte(regP | FLAG_BREAK | FLAG_UNUSED); }
void CPU6502::PLP() { regP = (pullByte() | FLAG_UNUSED) & ~FLAG_BREAK; }
void CPU6502::ROL(uint16_t addr) { uint8_t v = readByte(addr); bool c = getFlag(FLAG_CARRY); setFlag(FLAG_CARRY, (v & 0x80) != 0); v = (v << 1) | (c ? 1 : 0); writeByte(addr, v); updateZN(v); }
void CPU6502::ROL_ACC() { bool c = getFlag(FLAG_CARRY); setFlag(FLAG_CARRY, (regA & 0x80) != 0); regA = (regA << 1) | (c ? 1 : 0); updateZN(regA); }
void CPU6502::ROR(uint16_t addr) { uint8_t v = readByte(addr); bool c = getFlag(FLAG_CARRY); setFlag(FLAG_CARRY, (v & 0x01) != 0); v = (v >> 1) | (c ? 0x80 : 0); writeByte(addr, v); updateZN(v); }
void CPU6502::ROR_ACC() { bool c = getFlag(FLAG_CARRY); setFlag(FLAG_CARRY, (regA & 0x01) != 0); regA = (regA >> 1) | (c ? 0x80 : 0); updateZN(regA); }
void CPU6502::RTI() { regP = (pullByte() | FLAG_UNUSED) & ~FLAG_BREAK; regPC = pullWord(); }
void CPU6502::RTS() { regPC = pullWord() + 1; }
void CPU6502::TSB(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_ZERO, (regA & v) == 0); writeByte(addr, v | regA); }
void CPU6502::TRB(uint16_t addr) { uint8_t v = readByte(addr); setFlag(FLAG_ZERO, (regA & v) == 0); writeByte(addr, v & ~regA); }

void CPU6502::interrupt(uint16_t vector) {
    pushWord(regPC);
    pushByte((regP | FLAG_UNUSED) & ~FLAG_BREAK);
    setFlag(FLAG_INTERRUPT, true);
    if (is65C02) setFlag(FLAG_DECIMAL, false);
    regPC = readWord(vector);
}

int CPU6502::executeInstruction() {
    if (nmiRequested) {
        nmiRequested = false;
        interrupt(0xFFFA);
        totalCycles += 7;
        return 7;
    }
    if (irqRequested && !getFlag(FLAG_INTERRUPT)) {
        irqRequested = false;
        interrupt(0xFFFE);
        totalCycles += 7;
        return 7;
    }

    uint8_t opcode = fetchByte();
    int cycles = is65C02 ? instructionCycles65C02[opcode] : instructionCycles[opcode];
    pageCrossed = false;
    extraCycles = 0;

    // 65C02-only opcodes
    if (is65C02) {
        bool handled = true;
        switch (opcode) {
        case 0x80: branch(true); break;                                   // BRA
        case 0xDA: pushByte(regX); break;                                 // PHX
        case 0xFA: regX = pullByte(); updateZN(regX); break;              // PLX
        case 0x5A: pushByte(regY); break;                                 // PHY
        case 0x7A: regY = pullByte(); updateZN(regY); break;              // PLY
        case 0x64: writeByte(addrZeroPage(), 0); break;                   // STZ
        case 0x74: writeByte(addrZeroPageX(), 0); break;
        case 0x9C: writeByte(addrAbsolute(), 0); break;
        case 0x9E: writeByte(addrAbsoluteX(), 0); break;
        case 0x04: TSB(addrZeroPage()); break;
        case 0x0C: TSB(addrAbsolute()); break;
        case 0x14: TRB(addrZeroPage()); break;
        case 0x1C: TRB(addrAbsolute()); break;
        case 0x1A: regA++; updateZN(regA); break;                         // INC A
        case 0x3A: regA--; updateZN(regA); break;                         // DEC A
        case 0x89: setFlag(FLAG_ZERO, (regA & readByte(addrImmediate())) == 0); break; // BIT #
        case 0x34: BIT(addrZeroPageX()); break;
        case 0x3C: BIT(addrAbsoluteX()); break;
        case 0x12: ORA(addrZeroPageIndirect()); break;
        case 0x32: AND(addrZeroPageIndirect()); break;
        case 0x52: EOR(addrZeroPageIndirect()); break;
        case 0x72: ADC(addrZeroPageIndirect()); break;
        case 0x92: writeByte(addrZeroPageIndirect(), regA); break;
        case 0xB2: LDA(addrZeroPageIndirect()); break;
        case 0xD2: CMP(addrZeroPageIndirect()); break;
        case 0xF2: SBC(addrZeroPageIndirect()); break;
        case 0x7C: regPC = addrAbsIndexedIndirect(); break;               // JMP (abs,X)
        // Unused opcodes: NOPs of various lengths
        case 0x02: case 0x22: case 0x42: case 0x62: case 0x82: case 0xC2: case 0xE2:
        case 0x44: case 0x54: case 0xD4: case 0xF4:
            regPC += 1; break;
        case 0x5C: case 0xDC: case 0xFC:
            regPC += 2; break;
        default:
            if ((opcode & 0x03) == 0x03) break;  // xxxxxx11: 1-byte NOP
            handled = false;
        }
        if (handled) {
            if (pageCrossed && pagePenalty(opcode, true)) cycles++;
            cycles += extraCycles;
            totalCycles += cycles;
            return cycles;
        }
    }

    switch (opcode) {
    case 0x69: ADC(addrImmediate()); break; case 0x65: ADC(addrZeroPage()); break; case 0x75: ADC(addrZeroPageX()); break;
    case 0x6D: ADC(addrAbsolute()); break; case 0x7D: ADC(addrAbsoluteX()); break; case 0x79: ADC(addrAbsoluteY()); break;
    case 0x61: ADC(addrIndirectX()); break; case 0x71: ADC(addrIndirectY()); break;
    case 0x29: AND(addrImmediate()); break; case 0x25: AND(addrZeroPage()); break; case 0x35: AND(addrZeroPageX()); break;
    case 0x2D: AND(addrAbsolute()); break; case 0x3D: AND(addrAbsoluteX()); break; case 0x39: AND(addrAbsoluteY()); break;
    case 0x21: AND(addrIndirectX()); break; case 0x31: AND(addrIndirectY()); break;
    case 0x0A: ASL_ACC(); break; case 0x06: ASL(addrZeroPage()); break; case 0x16: ASL(addrZeroPageX()); break;
    case 0x0E: ASL(addrAbsolute()); break; case 0x1E: ASL(addrAbsoluteX()); break;
    case 0x90: branch(!getFlag(FLAG_CARRY)); break; case 0xB0: branch(getFlag(FLAG_CARRY)); break;
    case 0xF0: branch(getFlag(FLAG_ZERO)); break; case 0x30: branch(getFlag(FLAG_NEGATIVE)); break;
    case 0xD0: branch(!getFlag(FLAG_ZERO)); break; case 0x10: branch(!getFlag(FLAG_NEGATIVE)); break;
    case 0x50: branch(!getFlag(FLAG_OVERFLOW)); break; case 0x70: branch(getFlag(FLAG_OVERFLOW)); break;
    case 0x24: BIT(addrZeroPage()); break; case 0x2C: BIT(addrAbsolute()); break;
    case 0x00: BRK(); break;
    case 0x18: setFlag(FLAG_CARRY, false); break; case 0xD8: setFlag(FLAG_DECIMAL, false); break;
    case 0x58: setFlag(FLAG_INTERRUPT, false); break; case 0xB8: setFlag(FLAG_OVERFLOW, false); break;
    case 0xC9: CMP(addrImmediate()); break; case 0xC5: CMP(addrZeroPage()); break; case 0xD5: CMP(addrZeroPageX()); break;
    case 0xCD: CMP(addrAbsolute()); break; case 0xDD: CMP(addrAbsoluteX()); break; case 0xD9: CMP(addrAbsoluteY()); break;
    case 0xC1: CMP(addrIndirectX()); break; case 0xD1: CMP(addrIndirectY()); break;
    case 0xE0: CPX(addrImmediate()); break; case 0xE4: CPX(addrZeroPage()); break; case 0xEC: CPX(addrAbsolute()); break;
    case 0xC0: CPY(addrImmediate()); break; case 0xC4: CPY(addrZeroPage()); break; case 0xCC: CPY(addrAbsolute()); break;
    case 0xC6: DEC(addrZeroPage()); break; case 0xD6: DEC(addrZeroPageX()); break; case 0xCE: DEC(addrAbsolute()); break;
    case 0xDE: DEC(addrAbsoluteX()); break;
    case 0xCA: regX--; updateZN(regX); break; case 0x88: regY--; updateZN(regY); break;
    case 0x49: EOR(addrImmediate()); break; case 0x45: EOR(addrZeroPage()); break; case 0x55: EOR(addrZeroPageX()); break;
    case 0x4D: EOR(addrAbsolute()); break; case 0x5D: EOR(addrAbsoluteX()); break; case 0x59: EOR(addrAbsoluteY()); break;
    case 0x41: EOR(addrIndirectX()); break; case 0x51: EOR(addrIndirectY()); break;
    case 0xE6: INC(addrZeroPage()); break; case 0xF6: INC(addrZeroPageX()); break; case 0xEE: INC(addrAbsolute()); break;
    case 0xFE: INC(addrAbsoluteX()); break;
    case 0xE8: regX++; updateZN(regX); break; case 0xC8: regY++; updateZN(regY); break;
    case 0x4C: regPC = addrAbsolute(); break; case 0x6C: regPC = addrIndirect(); break;
    case 0x20: JSR(addrAbsolute()); break;
    case 0xA9: LDA(addrImmediate()); break; case 0xA5: LDA(addrZeroPage()); break; case 0xB5: LDA(addrZeroPageX()); break;
    case 0xAD: LDA(addrAbsolute()); break; case 0xBD: LDA(addrAbsoluteX()); break; case 0xB9: LDA(addrAbsoluteY()); break;
    case 0xA1: LDA(addrIndirectX()); break; case 0xB1: LDA(addrIndirectY()); break;
    case 0xA2: LDX(addrImmediate()); break; case 0xA6: LDX(addrZeroPage()); break; case 0xB6: LDX(addrZeroPageY()); break;
    case 0xAE: LDX(addrAbsolute()); break; case 0xBE: LDX(addrAbsoluteY()); break;
    case 0xA0: LDY(addrImmediate()); break; case 0xA4: LDY(addrZeroPage()); break; case 0xB4: LDY(addrZeroPageX()); break;
    case 0xAC: LDY(addrAbsolute()); break; case 0xBC: LDY(addrAbsoluteX()); break;
    case 0x4A: LSR_ACC(); break; case 0x46: LSR(addrZeroPage()); break; case 0x56: LSR(addrZeroPageX()); break;
    case 0x4E: LSR(addrAbsolute()); break; case 0x5E: LSR(addrAbsoluteX()); break;
    case 0xEA: break;
    case 0x09: ORA(addrImmediate()); break; case 0x05: ORA(addrZeroPage()); break; case 0x15: ORA(addrZeroPageX()); break;
    case 0x0D: ORA(addrAbsolute()); break; case 0x1D: ORA(addrAbsoluteX()); break; case 0x19: ORA(addrAbsoluteY()); break;
    case 0x01: ORA(addrIndirectX()); break; case 0x11: ORA(addrIndirectY()); break;
    case 0x48: pushByte(regA); break; case 0x08: PHP(); break;
    case 0x68: regA = pullByte(); updateZN(regA); break; case 0x28: PLP(); break;
    case 0x2A: ROL_ACC(); break; case 0x26: ROL(addrZeroPage()); break; case 0x36: ROL(addrZeroPageX()); break;
    case 0x2E: ROL(addrAbsolute()); break; case 0x3E: ROL(addrAbsoluteX()); break;
    case 0x6A: ROR_ACC(); break; case 0x66: ROR(addrZeroPage()); break; case 0x76: ROR(addrZeroPageX()); break;
    case 0x6E: ROR(addrAbsolute()); break; case 0x7E: ROR(addrAbsoluteX()); break;
    case 0x40: RTI(); break;
    case 0x60: RTS(); break;
    case 0xE9: SBC(addrImmediate()); break; case 0xE5: SBC(addrZeroPage()); break; case 0xF5: SBC(addrZeroPageX()); break;
    case 0xED: SBC(addrAbsolute()); break; case 0xFD: SBC(addrAbsoluteX()); break; case 0xF9: SBC(addrAbsoluteY()); break;
    case 0xE1: SBC(addrIndirectX()); break; case 0xF1: SBC(addrIndirectY()); break;
    case 0x38: setFlag(FLAG_CARRY, true); break; case 0xF8: setFlag(FLAG_DECIMAL, true); break;
    case 0x78: setFlag(FLAG_INTERRUPT, true); break;
    case 0x85: writeByte(addrZeroPage(), regA); break; case 0x95: writeByte(addrZeroPageX(), regA); break;
    case 0x8D: writeByte(addrAbsolute(), regA); break; case 0x9D: writeByte(addrAbsoluteX(), regA); break;
    case 0x99: writeByte(addrAbsoluteY(), regA); break; case 0x81: writeByte(addrIndirectX(), regA); break;
    case 0x91: writeByte(addrIndirectY(), regA); break;
    case 0x86: writeByte(addrZeroPage(), regX); break; case 0x96: writeByte(addrZeroPageY(), regX); break;
    case 0x8E: writeByte(addrAbsolute(), regX); break;
    case 0x84: writeByte(addrZeroPage(), regY); break; case 0x94: writeByte(addrZeroPageX(), regY); break;
    case 0x8C: writeByte(addrAbsolute(), regY); break;
    case 0xAA: regX = regA; updateZN(regX); break; case 0xA8: regY = regA; updateZN(regY); break;
    case 0xBA: regX = regSP; updateZN(regX); break; case 0x8A: regA = regX; updateZN(regA); break;
    case 0x9A: regSP = regX; break; case 0x98: regA = regY; updateZN(regA); break;

    // NMOS undocumented NOPs: skip their operand bytes so the PC stays aligned
    case 0x04: case 0x44: case 0x64: case 0x14: case 0x34: case 0x54: case 0x74:
    case 0xD4: case 0xF4: case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2:
        regPC += 1; break;
    case 0x0C: case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
        regPC += 2; break;
    default: break;
    }

    if (pageCrossed && pagePenalty(opcode, is65C02)) cycles++;
    cycles += extraCycles;
    totalCycles += cycles;
    return cycles;
}
