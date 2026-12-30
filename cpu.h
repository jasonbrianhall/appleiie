#ifndef CPU_HPP
#define CPU_HPP

#include <cstdint>
#include <cstring>

class AppleIIMemory;
class StateWriter;
class StateReader;

// MOS 6502 / WDC 65C02 core.  All memory traffic goes through AppleIIMemory
// so that soft switches, bank switching and peripheral I/O work.
class CPU6502 {
public:
    uint8_t regA, regX, regY, regSP;
    uint16_t regPC;
    uint8_t regP;
    uint64_t totalCycles;

    AppleIIMemory* mem;

    // true = 65C02 (enhanced //e), false = NMOS 6502 (II, II+, unenhanced //e)
    bool is65C02 = false;

    bool irqRequested = false;
    bool nmiRequested = false;

    explicit CPU6502(AppleIIMemory* m)
        : regA(0), regX(0), regY(0), regSP(0xFF), regPC(0), regP(0x24),
          totalCycles(0), mem(m) {}

    enum StatusFlags {
        FLAG_CARRY = 0x01,
        FLAG_ZERO = 0x02,
        FLAG_INTERRUPT = 0x04,
        FLAG_DECIMAL = 0x08,
        FLAG_BREAK = 0x10,
        FLAG_UNUSED = 0x20,
        FLAG_OVERFLOW = 0x40,
        FLAG_NEGATIVE = 0x80
    };

    static const uint8_t instructionCycles[256];
    static const uint8_t instructionCycles65C02[256];

    void reset();

    uint8_t readByte(uint16_t address);
    void writeByte(uint16_t address, uint8_t value);
    uint16_t readWord(uint16_t address);

    void pushByte(uint8_t value);
    uint8_t pullByte();
    void pushWord(uint16_t value);
    uint16_t pullWord();

    uint8_t fetchByte();
    uint16_t fetchWord();

    void setFlag(uint8_t flag, bool value);
    bool getFlag(uint8_t flag) const;
    void updateZN(uint8_t value);

    // Addressing modes (set pageCrossed when an indexed access crosses a page)
    bool pageCrossed = false;
    uint16_t addrImmediate();
    uint16_t addrZeroPage();
    uint16_t addrZeroPageX();
    uint16_t addrZeroPageY();
    uint16_t addrAbsolute();
    uint16_t addrAbsoluteX();
    uint16_t addrAbsoluteY();
    uint16_t addrIndirect();
    uint16_t addrIndirectX();
    uint16_t addrIndirectY();
    uint16_t addrZeroPageIndirect();   // 65C02 (zp)
    uint16_t addrAbsIndexedIndirect(); // 65C02 JMP (abs,X)

    // Instructions
    void ADC(uint16_t addr);
    void doADC(uint8_t v);
    void AND(uint16_t addr);
    void ASL(uint16_t addr);
    void ASL_ACC();
    void branch(bool cond);
    void BIT(uint16_t addr);
    void BRK();
    void CMP(uint16_t addr);
    void CPX(uint16_t addr);
    void CPY(uint16_t addr);
    void DEC(uint16_t addr);
    void EOR(uint16_t addr);
    void INC(uint16_t addr);
    void JSR(uint16_t addr);
    void LDA(uint16_t addr);
    void LDX(uint16_t addr);
    void LDY(uint16_t addr);
    void LSR(uint16_t addr);
    void LSR_ACC();
    void ORA(uint16_t addr);
    void PHP();
    void PLP();
    void ROL(uint16_t addr);
    void ROL_ACC();
    void ROR(uint16_t addr);
    void ROR_ACC();
    void RTI();
    void RTS();
    void SBC(uint16_t addr);
    void doSBC(uint8_t v);
    void TSB(uint16_t addr);
    void TRB(uint16_t addr);

    // Executes one instruction (or services a pending interrupt).
    // Returns the number of cycles consumed.
    int executeInstruction();

    void saveState(StateWriter& w) const;
    bool loadState(StateReader& r);

    void requestIRQ() { irqRequested = true; }
    void requestNMI() { nmiRequested = true; }

private:
    int extraCycles = 0;
    void undocumented(uint8_t opcode);   // NMOS only
    uint16_t undocAddress(uint8_t opcode);
    void interrupt(uint16_t vector);
};

#endif
