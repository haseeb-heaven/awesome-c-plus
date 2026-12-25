/*
 * loader8080.h — a compact Intel 8080 (KR580VM80A) CPU interpreter used by the
 * raylib-cplus emulator demo and its self-tests. Covers the documented opcode
 * set a small test ROM needs (moves, ALU, branches, calls, stack, I/O, HLT).
 */
#ifndef LOADER8080_H
#define LOADER8080_H

#include <stdint.h>
#include <string.h>

#define F_S 0x80
#define F_Z 0x40
#define F_AC 0x10
#define F_P 0x04
#define F_CY 0x01
#define F_FIXED 0x02

typedef struct {
    uint8_t a, b, c, d, e, h, l;
    uint16_t sp, pc;
    uint8_t flags;
    int halted;
    uint8_t mem[65536];
    uint8_t out_port[256];
    uint8_t out_log[64];
    int out_log_n;
    uint64_t cycles;
} I8080;

static inline int i8080_parity(uint8_t v) {
    v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
    return (v & 1) == 0;
}
static inline uint16_t i8080_bc(const I8080 *m) { return (uint16_t)((m->b << 8) | m->c); }
static inline uint16_t i8080_de(const I8080 *m) { return (uint16_t)((m->d << 8) | m->e); }
static inline uint16_t i8080_hl(const I8080 *m) { return (uint16_t)((m->h << 8) | m->l); }
static inline void i8080_set_bc(I8080 *m, uint16_t v) { m->b = (uint8_t)(v >> 8); m->c = (uint8_t)v; }
static inline void i8080_set_de(I8080 *m, uint16_t v) { m->d = (uint8_t)(v >> 8); m->e = (uint8_t)v; }
static inline void i8080_set_hl(I8080 *m, uint16_t v) { m->h = (uint8_t)(v >> 8); m->l = (uint8_t)v; }
static inline uint16_t i8080_r16(const I8080 *m, int idx) {
    switch (idx) { case 0: return i8080_bc(m); case 1: return i8080_de(m); case 2: return i8080_hl(m); default: return m->sp; }
}

static inline void i8080_init(I8080 *m) {
    memset(m, 0, sizeof(*m));
    m->flags = F_FIXED;
    m->sp = 0xFFFF;
}
static inline void i8080_load(I8080 *m, uint16_t addr, const uint8_t *code, int n) {
    for (int i = 0; i < n; i++) m->mem[(uint16_t)(addr + i)] = code[i];
    m->pc = addr;
    m->halted = 0;
}
static inline void i8080_szp(I8080 *m, uint8_t v) {
    uint8_t f = F_FIXED;
    if (v & 0x80) f |= F_S;
    if (v == 0) f |= F_Z;
    if (i8080_parity(v)) f |= F_P;
    m->flags = f;
}
static inline uint8_t i8080_get_r(I8080 *m, int idx) {
    switch (idx) {
        case 0: return m->b; case 1: return m->c; case 2: return m->d; case 3: return m->e;
        case 4: return m->h; case 5: return m->l; case 6: return m->mem[i8080_hl(m)]; default: return m->a;
    }
}
static inline void i8080_set_r(I8080 *m, int idx, uint8_t v) {
    switch (idx) {
        case 0: m->b = v; break; case 1: m->c = v; break; case 2: m->d = v; break; case 3: m->e = v; break;
        case 4: m->h = v; break; case 5: m->l = v; break; case 6: m->mem[i8080_hl(m)] = v; break; default: m->a = v; break;
    }
}
static inline void i8080_push(I8080 *m, uint16_t v) {
    m->sp = (uint16_t)(m->sp - 2);
    m->mem[m->sp] = (uint8_t)v;
    m->mem[(uint16_t)(m->sp + 1)] = (uint8_t)(v >> 8);
}
static inline uint16_t i8080_pop(I8080 *m) {
    uint16_t v = (uint16_t)(m->mem[m->sp] | ((uint16_t)m->mem[(uint16_t)(m->sp + 1)] << 8));
    m->sp = (uint16_t)(m->sp + 2);
    return v;
}
static inline int i8080_cond(const I8080 *m, int cc) {
    switch (cc) {
        case 0: return !(m->flags & F_Z);
        case 1: return (m->flags & F_Z) != 0;
        case 2: return !(m->flags & F_CY);
        case 3: return (m->flags & F_CY) != 0;
        case 4: return !(m->flags & F_P);
        case 5: return (m->flags & F_P) != 0;
        case 6: return !(m->flags & F_S);
        default: return (m->flags & F_S) != 0;
    }
}
static inline void i8080_alu(I8080 *m, int kind, uint8_t v) {
    uint8_t a = m->a;
    uint8_t cy = (m->flags & F_CY) ? 1 : 0;
    uint16_t r;
    switch (kind) {
        case 0: /* ADD */
            r = (uint16_t)(a + v);
            i8080_szp(m, (uint8_t)r);
            if (((a & 0xF) + (v & 0xF)) > 0xF) m->flags |= F_AC;
            if (r > 0xFF) m->flags |= F_CY;
            m->a = (uint8_t)r; break;
        case 1: /* ADC */
            r = (uint16_t)(a + v + cy);
            i8080_szp(m, (uint8_t)r);
            if (((a & 0xF) + (v & 0xF) + cy) > 0xF) m->flags |= F_AC;
            if (r > 0xFF) m->flags |= F_CY;
            m->a = (uint8_t)r; break;
        case 2: /* SUB */
            r = (uint16_t)(a - v);
            i8080_szp(m, (uint8_t)r);
            if ((a & 0xF) < (v & 0xF)) m->flags |= F_AC;
            if (a < v) m->flags |= F_CY;
            m->a = (uint8_t)r; break;
        case 3: /* SBB */
            r = (uint16_t)(a - v - cy);
            i8080_szp(m, (uint8_t)r);
            if ((int)(a & 0xF) - (int)(v & 0xF) - (int)cy < 0) m->flags |= F_AC;
            if ((int)a - (int)v - (int)cy < 0) m->flags |= F_CY;
            m->a = (uint8_t)r; break;
        case 4: /* ANA */
            m->a = (uint8_t)(a & v);
            i8080_szp(m, m->a);
            if (((a | v) & 0x08) != 0) m->flags |= F_AC;
            break;
        case 5: /* XRA */
            m->a = (uint8_t)(a ^ v);
            i8080_szp(m, m->a);
            break;
        case 6: /* ORA */
            m->a = (uint8_t)(a | v);
            i8080_szp(m, m->a);
            break;
        default: /* CMP */
            r = (uint16_t)(a - v);
            i8080_szp(m, (uint8_t)r);
            if ((a & 0xF) < (v & 0xF)) m->flags |= F_AC;
            if (a < v) m->flags |= F_CY;
            break;
    }
}

/* Execute one instruction; returns T-states consumed. */
static inline int i8080_step(I8080 *m) {
    if (m->halted) return 4;
    uint8_t op = m->mem[m->pc];
    m->pc = (uint16_t)(m->pc + 1);
    uint16_t addr;
    int t = 4;
    if ((op & 0xC0) == 0x40) {
        if (op == 0x76) { m->halted = 1; m->cycles += 7; return 7; }
        i8080_set_r(m, (op >> 3) & 7, i8080_get_r(m, op & 7));
        m->cycles += 5; return 5;
    }
    if ((op & 0xC0) == 0x80) {
        i8080_alu(m, (op >> 3) & 7, i8080_get_r(m, op & 7));
        m->cycles += 4; return 4;
    }
    int dst = (op >> 3) & 7;
    switch (op) {
        case 0x00: break; /* NOP */
        case 0x01: case 0x11: case 0x21: case 0x31: { /* LXI rp,d16 */
            uint16_t v = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8));
            m->pc = (uint16_t)(m->pc + 2);
            if (op == 0x01) i8080_set_bc(m, v); else if (op == 0x11) i8080_set_de(m, v);
            else if (op == 0x21) i8080_set_hl(m, v); else m->sp = v;
            t = 10; break;
        }
        case 0x02: m->mem[i8080_bc(m)] = m->a; break;
        case 0x12: m->mem[i8080_de(m)] = m->a; break;
        case 0x0A: m->a = m->mem[i8080_bc(m)]; break;
        case 0x1A: m->a = m->mem[i8080_de(m)]; break;
        case 0x03: i8080_set_bc(m, (uint16_t)(i8080_bc(m) + 1)); t = 6; break;
        case 0x13: i8080_set_de(m, (uint16_t)(i8080_de(m) + 1)); t = 6; break;
        case 0x23: i8080_set_hl(m, (uint16_t)(i8080_hl(m) + 1)); t = 6; break;
        case 0x33: m->sp = (uint16_t)(m->sp + 1); t = 6; break;
        case 0x0B: i8080_set_bc(m, (uint16_t)(i8080_bc(m) - 1)); t = 6; break;
        case 0x1B: i8080_set_de(m, (uint16_t)(i8080_de(m) - 1)); t = 6; break;
        case 0x2B: i8080_set_hl(m, (uint16_t)(i8080_hl(m) - 1)); t = 6; break;
        case 0x3B: m->sp = (uint16_t)(m->sp - 1); t = 6; break;
        case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C: {
            uint8_t v = (uint8_t)(i8080_get_r(m, dst) + 1);
            i8080_set_r(m, dst, v);
            uint8_t cy = (m->flags & F_CY) ? F_CY : 0;
            i8080_szp(m, v);
            if ((v & 0x0F) == 0) m->flags |= F_AC;
            m->flags |= cy;
            t = dst == 6 ? 10 : 5; break;
        }
        case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
            uint8_t v = (uint8_t)(i8080_get_r(m, dst) - 1);
            i8080_set_r(m, dst, v);
            uint8_t cy = (m->flags & F_CY) ? F_CY : 0;
            i8080_szp(m, v);
            if ((v & 0x0F) == 0x0F) m->flags |= F_AC;
            m->flags |= cy;
            t = dst == 6 ? 10 : 5; break;
        }
        case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E: {
            uint8_t v = m->mem[m->pc];
            m->pc = (uint16_t)(m->pc + 1);
            i8080_set_r(m, dst, v);
            t = dst == 6 ? 10 : 7; break;
        }
        case 0x07: { uint8_t cy = (uint8_t)(m->a >> 7); m->a = (uint8_t)((m->a << 1) | cy); m->flags = (uint8_t)((m->flags & ~(F_CY | F_AC)) | cy); break; }
        case 0x0F: { uint8_t cy = (uint8_t)(m->a & 1); m->a = (uint8_t)((m->a >> 1) | (cy << 7)); m->flags = (uint8_t)((m->flags & ~(F_CY | F_AC)) | cy); break; }
        case 0x17: { uint8_t old = (m->flags & F_CY) ? 1 : 0; uint8_t cy = (uint8_t)(m->a >> 7); m->a = (uint8_t)((m->a << 1) | old); m->flags = (uint8_t)((m->flags & ~(F_CY | F_AC)) | cy); break; }
        case 0x1F: { uint8_t old = (m->flags & F_CY) ? 0x80 : 0; uint8_t cy = (uint8_t)(m->a & 1); m->a = (uint8_t)((m->a >> 1) | old); m->flags = (uint8_t)((m->flags & ~(F_CY | F_AC)) | cy); break; }
        case 0x27: { /* DAA */
            uint8_t corr = 0;
            int cy = (m->flags & F_CY) ? 1 : 0;
            int ac = (m->flags & F_AC) ? 1 : 0;
            if (ac || (m->a & 0x0F) > 9) corr |= 0x06;
            if (cy || m->a > 0x99) { corr |= 0x60; cy = 1; }
            uint8_t res = (uint8_t)(m->a + corr);
            int nac = ((m->a & 0x0F) + (corr & 0x0F)) > 0x0F;
            m->a = res;
            i8080_szp(m, res);
            if (nac) m->flags |= F_AC;
            if (cy) m->flags |= F_CY;
            break;
        }
        case 0x2F: m->a = (uint8_t)~m->a; break;
        case 0x37: m->flags = (uint8_t)((m->flags & ~F_AC) | F_CY); break;
        case 0x3F: m->flags = (uint8_t)((m->flags ^ F_CY) & ~F_AC); break;
        case 0x09: case 0x19: case 0x29: case 0x39: {
            uint32_t sum = (uint32_t)i8080_hl(m) + (uint32_t)i8080_r16(m, (op >> 4) & 3);
            i8080_set_hl(m, (uint16_t)sum);
            if (sum > 0xFFFF) m->flags |= F_CY;
            else m->flags &= (uint8_t)~F_CY;
            t = 10; break;
        }
        case 0x22: { addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8)); m->pc = (uint16_t)(m->pc + 2);
                     m->mem[addr] = m->l; m->mem[(uint16_t)(addr + 1)] = m->h; t = 16; break; }
        case 0x2A: { addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8)); m->pc = (uint16_t)(m->pc + 2);
                     m->l = m->mem[addr]; m->h = m->mem[(uint16_t)(addr + 1)]; t = 16; break; }
        case 0x32: { addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8)); m->pc = (uint16_t)(m->pc + 2);
                     m->mem[addr] = m->a; t = 13; break; }
        case 0x3A: { addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8)); m->pc = (uint16_t)(m->pc + 2);
                     m->a = m->mem[addr]; t = 13; break; }
        case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE: {
            uint8_t v = m->mem[m->pc];
            m->pc = (uint16_t)(m->pc + 1);
            i8080_alu(m, (op >> 3) & 7, v);
            t = 7; break;
        }
        case 0xC0: case 0xC8: case 0xD0: case 0xD8: case 0xE0: case 0xE8: case 0xF0: case 0xF8:
            if (i8080_cond(m, (op >> 3) & 7)) { m->pc = i8080_pop(m); t = 11; } else t = 5; break;
        case 0xC1: i8080_set_bc(m, i8080_pop(m)); t = 10; break;
        case 0xD1: i8080_set_de(m, i8080_pop(m)); t = 10; break;
        case 0xE1: i8080_set_hl(m, i8080_pop(m)); t = 10; break;
        case 0xF1: { uint16_t v = i8080_pop(m); m->a = (uint8_t)(v >> 8); m->flags = (uint8_t)((v & 0xFF) | F_FIXED); t = 10; break; }
        case 0xC5: i8080_push(m, i8080_bc(m)); t = 11; break;
        case 0xD5: i8080_push(m, i8080_de(m)); t = 11; break;
        case 0xE5: i8080_push(m, i8080_hl(m)); t = 11; break;
        case 0xF5: i8080_push(m, (uint16_t)((m->a << 8) | m->flags)); t = 11; break;
        case 0xC2: case 0xCA: case 0xD2: case 0xDA: case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
            addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8));
            m->pc = (uint16_t)(m->pc + 2);
            if (i8080_cond(m, (op >> 3) & 7)) m->pc = addr;
            break;
        }
        case 0xC3: case 0xCB: {
            addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8));
            m->pc = addr; break;
        }
        case 0xC4: case 0xCC: case 0xD4: case 0xDC: case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
            addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8));
            m->pc = (uint16_t)(m->pc + 2);
            if (i8080_cond(m, (op >> 3) & 7)) { i8080_push(m, m->pc); m->pc = addr; t = 17; }
            break;
        }
        case 0xCD: {
            addr = (uint16_t)(m->mem[m->pc] | ((uint16_t)m->mem[(uint16_t)(m->pc + 1)] << 8));
            m->pc = (uint16_t)(m->pc + 2);
            i8080_push(m, m->pc); m->pc = addr; t = 17; break;
        }
        case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
            i8080_push(m, m->pc); m->pc = (uint16_t)(op & 0x38); t = 11; break;
        case 0xC9: m->pc = i8080_pop(m); t = 10; break;
        case 0xE3: { uint16_t v = (uint16_t)(m->mem[m->sp] | ((uint16_t)m->mem[(uint16_t)(m->sp + 1)] << 8));
                     m->mem[m->sp] = m->l; m->mem[(uint16_t)(m->sp + 1)] = m->h; i8080_set_hl(m, v); t = 18; break; }
        case 0xEB: { uint16_t t2 = i8080_de(m); i8080_set_de(m, i8080_hl(m)); i8080_set_hl(m, t2); t = 4; break; }
        case 0xE9: m->pc = i8080_hl(m); t = 5; break;
        case 0xF9: m->sp = i8080_hl(m); t = 5; break;
        case 0xD3: { uint8_t port = m->mem[m->pc]; m->pc = (uint16_t)(m->pc + 1);
                     m->out_port[port] = m->a;
                     if (m->out_log_n < 64) m->out_log[m->out_log_n++] = m->a;
                     t = 10; break; }
        case 0xDB: { uint8_t port = m->mem[m->pc]; m->pc = (uint16_t)(m->pc + 1); m->a = m->out_port[port]; t = 10; break; }
        case 0xF3: case 0xFB: t = 4; break; /* DI / EI: interrupts are not modelled */
        default: m->halted = 1; t = 4; break;
    }
    m->cycles += (uint64_t)t;
    return t;
}
static inline int i8080_run(I8080 *m, int max_steps) {
    int steps = 0;
    while (!m->halted && steps < max_steps) { i8080_step(m); steps++; }
    return steps;
}
#endif
