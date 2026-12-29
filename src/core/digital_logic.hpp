#pragma once

#include <algorithm>
#include <cstdint>

namespace mb {

enum class AluOp : uint8_t {
    Add = 0,
    Sub,
    And,
    Or,
    Xor,
    Shl
};

inline const char* alu_op_name(AluOp op) {
    switch (op) {
        case AluOp::Add: return "ADD (A + B)";
        case AluOp::Sub: return "SUB (A - B)";
        case AluOp::And: return "AND (A & B)";
        case AluOp::Or:  return "OR  (A | B)";
        case AluOp::Xor: return "XOR (A ^ B)";
        case AluOp::Shl: return "SHL (A << 1)";
        default:         return "ADD";
    }
}

// Example circuit behind the views of the ALU, the full adder, the registers and the flip-flop: a 4 bit ALU with a
// ripple-carry adder and four 8 bit registers. The flags follow the rules of x86.
struct DigitalLogicSim {
    bool manual_mode = false;     // false = driven by live CPU load, true = manual Step-Clock
    uint8_t input_a = 5;          // 4-bit (0..15)
    uint8_t input_b = 3;          // 4-bit (0..15)
    AluOp op = AluOp::Add;
    uint8_t result = 8;           // 4-bit output
    bool flag_zero = false;       // ZF
    bool flag_carry = false;      // CF: carry of an addition, borrow of a subtraction, bit shifted out
    bool flag_sign = false;       // SF
    bool flag_overflow = false;   // OF
    uint8_t fa_carries = 0;       // bit k = carry-out of FA_k
    uint8_t fa_sums = 0;          // bit k = sum of FA_k
    uint8_t cin_forced = 0;       // bit k = the carry-in of FA_k is set by hand
    uint8_t cin_forced_value = 0; // bit k = the value it is set to

    // RAX, RBX, RIP, RSP, cut down to 8 bits. Every bit is an edge-triggered D flip-flop made of two latches:
    // the master follows D while the clock is low, the slave shows the master while it is high.
    uint8_t regs[4] = {0x5A, 0x3C, 0xA4, 0xF0};       // Q
    uint8_t reg_inputs[4] = {0x58, 0x53, 0xA8, 0xF0}; // D
    uint8_t reg_masters[4] = {0x58, 0x53, 0xA8, 0xF0};
    uint8_t d_by_hand = 0;        // Bits of the inspected register whose D is set by hand ...
    uint8_t d_hand_value = 0;     // ... and to what
    bool clk_high = false;
    bool clk_held = false;        // Set by hand, so it does not fall by itself
    uint64_t cycle_count = 0;
    int inspected_bit = 0;        // 0..3 for Full Adder, 0..7 for D-Flip-Flop
    int inspected_reg = 0;        // 0..3 (RAX/RBX/RIP/RSP)

    // ------------------------------------------------------------------ Adder

    // What the chain delivers to FA_k: the carry of the bit before, or the +1 of a subtraction for FA_0
    bool chain_carry_in(int bit) const { return bit == 0 ? op == AluOp::Sub : ((fa_carries >> (bit - 1)) & 1u) != 0; }
    bool carry_in_forced(int bit) const { return ((cin_forced >> bit) & 1u) != 0; }
    bool carry_in(int bit) const { return carry_in_forced(bit) ? ((cin_forced_value >> bit) & 1u) != 0 : chain_carry_in(bit); }
    // Flips the carry-in of FA_k by hand. Back at the value of the chain it follows the chain again.
    void toggle_carry_in(int bit) {
        const bool next = !carry_in(bit);
        const auto mask = static_cast<uint8_t>(1u << bit);
        cin_forced = static_cast<uint8_t>(next != chain_carry_in(bit) ? cin_forced | mask : cin_forced & ~mask);
        cin_forced_value = static_cast<uint8_t>(next ? cin_forced_value | mask : cin_forced_value & ~mask);
        manual_mode = true;
    }
    void release_carry_in() { cin_forced = cin_forced_value = 0; }
    // A subtraction adds the complement of B and 1
    uint8_t adder_b() const { return static_cast<uint8_t>((op == AluOp::Sub ? ~input_b : input_b) & 0x0F); }
    bool adder_carry_out() const { return ((fa_carries >> 3) & 1u) != 0; }

    void evaluate() {
        const auto a = static_cast<uint8_t>(input_a & 0x0F), b = static_cast<uint8_t>(input_b & 0x0F), b_eff = adder_b();
        uint8_t sums = 0, carries = 0;
        bool into_msb = false;
        for (int k = 0; k < 4; ++k) {
            fa_carries = carries; // carry_in() reads the carry of the bit before from here
            const unsigned cin = carry_in(k) ? 1u : 0u, ak = (a >> k) & 1u, bk = (b_eff >> k) & 1u;
            if (k == 3) into_msb = cin != 0;
            sums = static_cast<uint8_t>(sums | ((ak ^ bk ^ cin) << k));
            carries = static_cast<uint8_t>(carries | (((ak & bk) | (cin & (ak ^ bk))) << k));
        }
        fa_sums = sums;
        fa_carries = carries;

        flag_carry = flag_overflow = false; // AND, OR and XOR clear both
        switch (op) {
            case AluOp::Add:
            case AluOp::Sub:
                result = sums;
                flag_carry = adder_carry_out() != (op == AluOp::Sub); // x86 keeps the borrow, the inverted carry
                flag_overflow = adder_carry_out() != into_msb;
                break;
            case AluOp::And: result = a & b; break;
            case AluOp::Or:  result = a | b; break;
            case AluOp::Xor: result = a ^ b; break;
            case AluOp::Shl:
                result = static_cast<uint8_t>((a << 1) & 0x0F);
                flag_carry = (a & 8u) != 0;
                flag_overflow = ((result & 8u) != 0) != flag_carry; // The sign changed
                break;
        }
        flag_zero = result == 0;
        flag_sign = (result & 8u) != 0;
        prepare_inputs();
    }

    // ------------------------------------------------------------------ Registers

    bool ff_d() const { return bit_of(reg_inputs); }
    bool ff_master() const { return bit_of(reg_masters); }
    bool ff_q() const { return bit_of(regs); }

    void toggle_d() {
        const auto mask = static_cast<uint8_t>(1u << inspected_bit);
        d_hand_value = static_cast<uint8_t>(ff_d() ? d_hand_value & ~mask : d_hand_value | mask);
        d_by_hand |= mask;
        manual_mode = true;
        prepare_inputs();
    }
    void inspect(int reg, int bit) {
        if (reg != inspected_reg) d_by_hand = d_hand_value = 0;
        inspected_reg = std::clamp(reg, 0, 3);
        inspected_bit = std::clamp(bit, 0, 7);
        prepare_inputs();
    }

    // Moves the clock line only; the latches do the rest
    void set_clock(bool high) {
        clk_high = high;
        settle();
        if (high) prepare_inputs();
    }
    void toggle_clock() { // By hand, so it stays there
        manual_mode = clk_held = true;
        set_clock(!clk_high);
        if (clk_high) ++cycle_count;
    }

    // One full cycle: the falling edge, then the rising one that stores D, then the next example operation
    void step_clock() {
        if (!manual_mode) {
            release_carry_in(); // The live clock shows the real chain
            d_by_hand = d_hand_value = 0;
            evaluate();
        }
        clk_held = false;
        set_clock(false);
        set_clock(true);
        ++cycle_count;
        if (!manual_mode) {
            input_a = static_cast<uint8_t>((cycle_count * 3 + 5) & 0x0F);
            input_b = static_cast<uint8_t>((cycle_count * 5 + 2) & 0x0F);
            op = static_cast<AluOp>(cycle_count % 6);
        }
        evaluate();
    }

private:
    bool bit_of(const uint8_t (&r)[4]) const { return ((r[inspected_reg] >> inspected_bit) & 1u) != 0; }
    void settle() {
        for (int r = 0; r < 4; ++r) {
            if (clk_high) regs[r] = reg_masters[r];
            else reg_masters[r] = reg_inputs[r];
        }
    }
    // What the registers take over at the next edge
    void prepare_inputs() {
        reg_inputs[0] = static_cast<uint8_t>((regs[0] & 0xF0) | result);           // RAX: the result
        reg_inputs[1] = static_cast<uint8_t>(((input_a & 0x0F) << 4) | (input_b & 0x0F)); // RBX: both operands
        reg_inputs[2] = static_cast<uint8_t>(regs[2] + 4);                         // RIP: next instruction
        reg_inputs[3] = static_cast<uint8_t>(0xF0u - ((cycle_count & 3u) * 4u));   // RSP
        uint8_t& in = reg_inputs[inspected_reg];
        in = static_cast<uint8_t>((in & ~d_by_hand) | (d_hand_value & d_by_hand));
        settle();
    }
};

} // namespace mb
