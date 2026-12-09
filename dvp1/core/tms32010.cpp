// TMS32010 interpreter, from the 1985 TMS32010 User's Guide (see tms32010.h). Page numbers
// ("UG 3-15") are the guide's own page numbers; section numbers ("UG 2.10") likewise.
#include "tms32010.h"

void Tms32010::reset()
{
    // UG 2.11: "The PC and the address bus are then synchronously cleared ... The RS pin also
    // disables the interrupt, clears the interrupt flag register, and leaves the overflow mode
    // register unchanged."
    pc = 0;
    intm = true;
    m_int_flag = false;
    m_inhibit = false;
}

// UG 2.6.2.1: a push onto a full stack loses the deepest level; an overpopped stack copies the
// bottom value into the higher levels.
void Tms32010::push(uint16_t v)
{
    stack[3] = stack[2];
    stack[2] = stack[1];
    stack[1] = stack[0];
    stack[0] = v & 0xFFF;
}

uint16_t Tms32010::pop()
{
    uint16_t v = stack[0];
    stack[0] = stack[1];
    stack[1] = stack[2];
    stack[2] = stack[3];
    return v;
}

// UG 3.3.1 / 2.3.1.2: direct = DP concatenated with the 7-bit dma (page 0 = 0-127, page 1 =
// 128-143). UG 3.3.2 / 2.3.1.1: indirect = the low 8 bits of AR(ARP).
uint16_t Tms32010::dm_addr(uint16_t op)
{
    if (op & 0x80)
        return ar[arp] & 0xFF;
    return uint16_t((dp << 7) | (op & 0x7F));
}

// UG 3.3.2 and 2.4.1: after the instruction, bit 5 increments / bit 4 decrements AR(ARP) in its
// low nine bits (bits 15-9 unaffected); if bit 3 = 0, bit 0 is loaded into the ARP.
void Tms32010::post_modify(uint16_t op, bool skip_ar_change)
{
    if (!(op & 0x80))
        return;
    if (!skip_ar_change) {
        uint16_t &r = ar[arp];
        if ((op & 0x30) == 0x20)
            r = uint16_t((r & 0xFE00) | ((r + 1) & 0x1FF));
        else if ((op & 0x30) == 0x10)
            r = uint16_t((r & 0xFE00) | ((r - 1) & 0x1FF));
        else if ((op & 0x30) == 0x30) {
            // both INC and DEC set: not defined by the guide (bits 6,2,1 "reserved"); counted.
            bad_ops++;
            last_bad_op = op;
            last_bad_pc = uint16_t((pc - 1) & 0xFFF);
        }
    }
    if (!(op & 0x08))
        arp = op & 1;
}

uint16_t Tms32010::rd(uint16_t a)
{
    if (a >= 0x90)
        bad_ram++;
    return ram[a & 0xFF];
}

void Tms32010::wr(uint16_t a, uint16_t v)
{
    if (a >= 0x90)
        bad_ram++;
    ram[a & 0xFF] = v;
}

// UG 2.2.1.1 and 2.2.2.1: an overflow of the 32-bit ALU sets OV; with OVM = 1 the accumulator
// is loaded with the most positive (>7FFFFFFF) or most negative (>80000000) value instead.
void Tms32010::alu_add(int64_t operand, bool saturate)
{
    int64_t r = int64_t(int32_t(acc)) + operand;
    if (r > INT32_MAX || r < INT32_MIN) {
        ov = true;
        if (ovm && saturate) {
            acc = r > 0 ? 0x7FFFFFFFu : 0x80000000u;
            return;
        }
    }
    acc = uint32_t(r);
}

int Tms32010::step()
{
    // UG 2.10: the interrupt is serviced when INTM = 0, but not before the instruction that
    // follows MPY/MPYK or EINT has run, nor inside a multicycle instruction (which step() never
    // splits). Servicing pushes the PC, branches to location 2, sets INTM and clears the flag.
    // Fig. 2-12 shows one dummy cycle before 002 executes.
    if (m_int_flag && !intm && !m_inhibit) {
        push(pc);
        pc = 2;
        intm = true;
        m_int_flag = false;
        cycles += 1;
        return 1;
    }
    m_inhibit = false;

    const uint16_t op = fetch();
    const uint16_t hi = op >> 8;
    int cyc = 1;

    switch (op >> 12) {
    case 0x0: { // ADD dma,shift (UG 3-10): (ACC) + (dma) x 2^shift; sign-extended, zero-filled
        uint16_t a = dm_addr(op);
        alu_add(int64_t(int16_t(rd(a))) * (int64_t(1) << ((op >> 8) & 15)));
        post_modify(op);
        break;
    }
    case 0x1: { // SUB dma,shift (UG 3-60)
        uint16_t a = dm_addr(op);
        alu_add(-(int64_t(int16_t(rd(a))) * (int64_t(1) << ((op >> 8) & 15))));
        post_modify(op);
        break;
    }
    case 0x2: { // LAC dma,shift (UG 3-31): (dma) x 2^shift -> ACC, sign-extended
        uint16_t a = dm_addr(op);
        acc = uint32_t(int64_t(int16_t(rd(a))) * (int64_t(1) << ((op >> 8) & 15)));
        post_modify(op);
        break;
    }
    case 0x3: {
        int r = hi & 1;
        if ((hi & 0xFE) == 0x30) { // SAR AR,dma (UG 3-55/56)
            uint16_t a = dm_addr(op);
            // UG 3-56 warning: "SAR AR0,*+ will cause the value 11 to be stored in location 10"
            // (AR0 = 10, ARP = 0): the stored value is the register after its modification.
            if ((op & 0x80) && r == arp) {
                post_modify(op);
                wr(a, ar[r]);
            } else {
                wr(a, ar[r]);
                post_modify(op);
            }
        } else if ((hi & 0xFE) == 0x38) { // LAR AR,dma (UG 3-33)
            uint16_t a = dm_addr(op);
            uint16_t v = rd(a);
            // UG 3-33 note: loading the current AR with *+/*- leaves the new value unmodified.
            bool same = (op & 0x80) && r == arp;
            post_modify(op, same);
            ar[r] = v;
        } else {
            bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF);
        }
        break;
    }
    case 0x4: {
        uint16_t a = dm_addr(op);
        int pa = (op >> 8) & 7;
        if (op & 0x0800) // OUT dma,PA (UG 3-47): (dma) -> data bus; 2 cycles
            m_bus->port_out(pa, rd(a));
        else             // IN dma,PA (UG 3-30): data bus -> dma; 2 cycles
            wr(a, m_bus->port_in(pa));
        post_modify(op);
        cyc = 2;
        break;
    }
    case 0x5: {
        uint16_t a = dm_addr(op);
        int x = (op >> 8) & 7;
        if (op & 0x0800) { // SACH dma,shift (UG 3-53): upper 16 bits of (ACC x 2^shift); 0, 1 or 4
            if (x != 0 && x != 1 && x != 4) { bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF); }
            wr(a, uint16_t((acc << x) >> 16));
        } else {           // SACL dma (UG 3-54): ACC bits 15-0; "There is no shift"
            if (x != 0) { bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF); }
            wr(a, uint16_t(acc));
        }
        post_modify(op);
        break;
    }
    case 0x6: {
        uint16_t a = dm_addr(op);
        switch (hi) {
        case 0x60: alu_add(int64_t(int16_t(rd(a))) * 65536); break;   // ADDH (UG 3-11)
        case 0x61: alu_add(int64_t(rd(a))); break;                    // ADDS (UG 3-12): unsigned
        case 0x62: alu_add(-(int64_t(int16_t(rd(a))) * 65536)); break;// SUBH (UG 3-62)
        case 0x63: alu_add(-int64_t(rd(a))); break;                   // SUBS (UG 3-63): unsigned
        case 0x64: { // SUBC (UG 3-61; 1987 guide: affects OV, not affected by OVM)
            int64_t alu = int64_t(int32_t(acc)) - int64_t(int16_t(rd(a))) * 32768;
            if (alu > INT32_MAX || alu < INT32_MIN)
                ov = true;
            uint32_t a32 = uint32_t(alu);
            if (int32_t(a32) >= 0)
                acc = (a32 << 1) + 1;
            else
                acc = acc << 1;
            break;
        }
        case 0x65: acc = uint32_t(rd(a)) << 16; break;                // ZALH (UG 3-70)
        case 0x66: acc = rd(a); break;                                // ZALS (UG 3-71)
        case 0x67: { // TBLR (UG 3-64): PC+1 -> TOS, ACC(11-0) -> address, word -> dma, TOS -> PC
            push(pc);
            uint16_t w = m_bus->prog_read(uint16_t(acc & 0xFFF));
            pc = pop();
            wr(a, w);
            cyc = 3;
            break;
        }
        case 0x68: break;                                             // MAR (UG 3-42); LARP is MAR *,k
        case 0x69: wr(uint16_t(a + 1), rd(a)); break;                 // DMOV (UG 3-28)
        case 0x6A: t = rd(a); break;                                  // LT (UG 3-39)
        case 0x6B: { uint16_t v = rd(a); t = v; alu_add(int32_t(p)); wr(uint16_t(a + 1), v); break; } // LTD (UG 3-41)
        case 0x6C: t = rd(a); alu_add(int32_t(p)); break;             // LTA (UG 3-40)
        case 0x6D: { // MPY (UG 3-43): (T) x (dma) -> P; ">8000 x >8000 ... product will be >C0000000"
            uint16_t v = rd(a);
            if (t == 0x8000 && v == 0x8000)
                p = 0xC0000000u;
            else
                p = uint32_t(int32_t(int16_t(t)) * int32_t(int16_t(v)));
            m_inhibit = true;
            break;
        }
        case 0x6E: // LDPK (UG 3-37): 0110 1110 0000 000K
            if ((op & 0xFE) != 0) { bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF); }
            dp = op & 1;
            post_modify(0); // immediate: no AR change
            goto done;
        case 0x6F: dp = rd(a) & 1; break;                             // LDP (UG 3-36)
        }
        post_modify(op);
        break;
    }
    case 0x7: {
        if ((hi & 0xFE) == 0x70) { // LARK AR,k (UG 3-34): 8-bit constant, zero-filled
            ar[hi & 1] = op & 0xFF;
            break;
        }
        if (hi == 0x7E) { // LACK k (UG 3-32)
            acc = op & 0xFF;
            break;
        }
        if (hi == 0x7F) {
            switch (op) {
            case 0x7F80: break;                                       // NOP (UG 3-45)
            case 0x7F81: intm = true; break;                          // DINT (UG 3-27)
            case 0x7F82: intm = false; m_inhibit = true; break;       // EINT (UG 3-29, 2.10 case 3)
            case 0x7F88: // ABS (UG 3-9); >80000000 stays unless OVM (then >7FFFFFFF)
                if (int32_t(acc) < 0) {
                    if (acc == 0x80000000u) {
                        ov = true; // an accumulator overflow (UG 2.2.2.1); the guide's ABS page is silent
                        if (ovm) acc = 0x7FFFFFFFu;
                    } else
                        acc = uint32_t(-int32_t(acc));
                }
                break;
            case 0x7F89: acc = 0; break;                              // ZAC (UG 3-69)
            case 0x7F8A: ovm = false; break;                          // ROVM (UG 3-52)
            case 0x7F8B: ovm = true; break;                           // SOVM (UG 3-57)
            case 0x7F8C: push(pc); pc = acc & 0xFFF; cyc = 2; break;  // CALA (UG 3-25)
            case 0x7F8D: pc = pop(); cyc = 2; break;                  // RET (UG 3-51)
            case 0x7F8E: acc = p; break;                              // PAC (UG 3-48)
            case 0x7F8F: alu_add(int32_t(p)); break;                  // APAC (UG 3-14)
            case 0x7F90: alu_add(-int64_t(int32_t(p))); break;        // SPAC (UG 3-58)
            case 0x7F9C: push(uint16_t(acc & 0xFFF)); cyc = 2; break; // PUSH (UG 3-50)
            case 0x7F9D: acc = pop() & 0xFFF; cyc = 2; break;         // POP (UG 3-49): bits 31-12 zeroed
            default: bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF); break;
            }
            break;
        }
        uint16_t a = dm_addr(op);
        switch (hi) {
        case 0x78: acc ^= rd(a); break;                               // XOR (UG 3-68): high half unchanged
        case 0x79: acc = (acc & 0xFFFF) & rd(a); break;               // AND (UG 3-13): high half zeroed
        case 0x7A: acc |= rd(a); break;                               // OR (UG 3-46): high half unchanged
        case 0x7B: { // LST (UG 3-38, 2.7.1): OV, OVM, ARP, DP from the word; INTM unchanged
            uint16_t v = rd(a);
            ov = (v >> 15) & 1;
            ovm = (v >> 14) & 1;
            arp = (v >> 8) & 1;
            dp = v & 1;
            break; // the indirect next-ARP (post_modify) then applies, as in the UG 3-38 example
        }
        case 0x7C: { // SST (UG 3-59, 2.7.1): direct addressing always stores on page 1
            uint16_t sa = (op & 0x80) ? a : uint16_t(0x80 | (op & 0x7F));
            uint16_t v = uint16_t((ov << 15) | (ovm << 14) | (intm << 13) | 0x1EFE | (arp << 8) | dp);
            wr(sa, v);
            break;
        }
        case 0x7D: { // TBLW (UG 3-66): PC+1 -> TOS, (dma) -> program word at ACC(11-0), TOS -> PC
            push(pc);
            m_bus->prog_write(uint16_t(acc & 0xFFF), rd(a));
            pc = pop();
            cyc = 3;
            break;
        }
        default:
            bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF);
            break;
        }
        post_modify(op);
        break;
    }
    case 0x8: case 0x9: { // MPYK k (UG 3-44): T x signed 13-bit constant -> P
        int32_t k = op & 0x1FFF;
        if (k & 0x1000)
            k -= 0x2000;
        p = uint32_t(int32_t(int16_t(t)) * k);
        m_inhibit = true;
        break;
    }
    case 0xF: { // branches: two words, 2 cycles (UG 3-15 .. 3-26)
        if ((op & 0xFF) != 0) { bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF); }
        uint16_t pma = fetch() & 0xFFF;
        bool take = false;
        int32_t s = int32_t(acc);
        cyc = 2;
        switch (hi) {
        case 0xF4: // BANZ (UG 3-16): test AR bits 8-0, then decrement either way
            take = (ar[arp] & 0x1FF) != 0;
            ar[arp] = uint16_t((ar[arp] & 0xFE00) | ((ar[arp] - 1) & 0x1FF));
            break;
        case 0xF5: take = ov; if (ov) ov = false; break;              // BV (UG 3-23)
        case 0xF6: take = m_bus->bio_pin() == 0; break;               // BIOZ (UG 3-19)
        case 0xF8: push(pc); pc = pma; goto done_cyc;                 // CALL (UG 3-26): PC+2 -> TOS
        case 0xF9: take = true; break;                                // B (UG 3-15)
        case 0xFA: take = s < 0; break;                               // BLZ (UG 3-21)
        case 0xFB: take = s <= 0; break;                              // BLEZ (UG 3-20)
        case 0xFC: take = s > 0; break;                               // BGZ (UG 3-18)
        case 0xFD: take = s >= 0; break;                              // BGEZ (UG 3-17)
        case 0xFE: take = s != 0; break;                              // BNZ (UG 3-22)
        case 0xFF: take = s == 0; break;                              // BZ (UG 3-24)
        default: bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 2) & 0xFFF); break;
        }
        if (take)
            pc = pma;
        break;
    }
    default:
        bad_ops++; last_bad_op = op; last_bad_pc = uint16_t((pc - 1) & 0xFFF);
        break;
    }
done:
done_cyc:
    cycles += uint64_t(cyc);
    if (intm) intm_cycles += uint64_t(cyc);
    return cyc;
}
