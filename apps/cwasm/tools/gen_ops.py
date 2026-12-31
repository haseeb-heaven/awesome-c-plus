#!/usr/bin/env python3
"""Generate src/wasm_ops.hp — the static opcode metadata tables for cwasm.

The table maps every WebAssembly opcode (primary, 0xfc misc, 0xfd SIMD) to its
mnemonic, immediate layout and validation signature.  Run from anywhere:

    python3 apps/cwasm/tools/gen_ops.py > apps/cwasm/src/wasm_ops.hp
"""
import sys

I32, I64, F32, F64, V128 = "VT_I32", "VT_I64", "VT_F32", "VT_F64", "VT_V128"
CHAR = {"i": I32, "I": I64, "f": F32, "F": F64, "v": V128}

# special handling kinds during validation
SPEC = {
    "": "SPEC_NONE",
}


def sig_row(op, name, imm, sig, special="SPEC_NONE"):
    """sig like "ii>i" (params > results); "-" means none."""
    if sig == "-":
        params, results = [], []
    else:
        p, _, r = sig.partition(">")
        params = [CHAR[c] for c in p]
        results = [CHAR[c] for c in r]
    pp = ", ".join(params) if params else "0"
    rr = ", ".join(results) if results else "0"
    return '    {0x%02x, "%s", %s, %s, %d, {%s}, %d, {%s}},' % (
        op, name, imm, special, len(params), pp, len(results), rr)


primary = [
    # control
    (0x00, "unreachable", "IMM_NONE", "-", "SPEC_UNREACHABLE"),
    (0x01, "nop", "IMM_NONE", "-", "SPEC_NOP"),
    (0x02, "block", "IMM_BLOCKTYPE", "-", "SPEC_BLOCK"),
    (0x03, "loop", "IMM_BLOCKTYPE", "-", "SPEC_LOOP"),
    (0x04, "if", "IMM_BLOCKTYPE", "-", "SPEC_IF"),
    (0x05, "else", "IMM_NONE", "-", "SPEC_ELSE"),
    (0x0b, "end", "IMM_NONE", "-", "SPEC_END"),
    (0x0c, "br", "IMM_LABEL", "-", "SPEC_BR"),
    (0x0d, "br_if", "IMM_LABEL", "-", "SPEC_BR_IF"),
    (0x0e, "br_table", "IMM_BRTABLE", "-", "SPEC_BR_TABLE"),
    (0x0f, "return", "IMM_NONE", "-", "SPEC_RETURN"),
    (0x10, "call", "IMM_FUNCIDX", "-", "SPEC_CALL"),
    (0x11, "call_indirect", "IMM_CALL_INDIRECT", "-", "SPEC_CALL_INDIRECT"),
    (0x1a, "drop", "IMM_NONE", "-", "SPEC_DROP"),
    (0x1b, "select", "IMM_NONE", "-", "SPEC_SELECT"),
    (0x1c, "select", "IMM_SELECT_T", "-", "SPEC_SELECT_T"),
    (0x20, "local.get", "IMM_LOCALIDX", "-", "SPEC_LOCAL_GET"),
    (0x21, "local.set", "IMM_LOCALIDX", "-", "SPEC_LOCAL_SET"),
    (0x22, "local.tee", "IMM_LOCALIDX", "-", "SPEC_LOCAL_TEE"),
    (0x23, "global.get", "IMM_GLOBALIDX", "-", "SPEC_GLOBAL_GET"),
    (0x24, "global.set", "IMM_GLOBALIDX", "-", "SPEC_GLOBAL_SET"),
    (0x25, "table.get", "IMM_TABLEIDX", "-", "SPEC_TABLE_GET"),
    (0x26, "table.set", "IMM_TABLEIDX", "-", "SPEC_TABLE_SET"),
]
# loads / stores: op, name, result-or-value type, memarg
loads = [
    (0x28, "i32.load", "i"), (0x29, "i64.load", "I"), (0x2a, "f32.load", "f"), (0x2b, "f64.load", "F"),
    (0x2c, "i32.load8_s", "i"), (0x2d, "i32.load8_u", "i"), (0x2e, "i32.load16_s", "i"), (0x2f, "i32.load16_u", "i"),
    (0x30, "i64.load8_s", "I"), (0x31, "i64.load8_u", "I"), (0x32, "i64.load16_s", "I"), (0x33, "i64.load16_u", "I"),
    (0x34, "i64.load32_s", "I"), (0x35, "i64.load32_u", "I"),
]
stores = [
    (0x36, "i32.store", "i"), (0x37, "i64.store", "I"), (0x38, "f32.store", "f"), (0x39, "f64.store", "F"),
    (0x3a, "i32.store8", "i"), (0x3b, "i32.store16", "i"),
    (0x3c, "i64.store8", "I"), (0x3d, "i64.store16", "I"), (0x3e, "i64.store32", "I"),
]
for op, name, t in loads:
    primary.append((op, name, "IMM_MEMARG", "-", "SPEC_MEM_LOAD"))
for op, name, t in stores:
    primary.append((op, name, "IMM_MEMARG", "-", "SPEC_MEM_STORE"))
primary += [
    (0x3f, "memory.size", "IMM_MEMIDX", ">i", "SPEC_MEMORY_SIZE"),
    (0x40, "memory.grow", "IMM_MEMIDX", "i>i", "SPEC_MEMORY_GROW"),
    (0x41, "i32.const", "IMM_I32", ">i", "SPEC_NONE"),
    (0x42, "i64.const", "IMM_I64", ">I", "SPEC_NONE"),
    (0x43, "f32.const", "IMM_F32", ">f", "SPEC_NONE"),
    (0x44, "f64.const", "IMM_F64", ">F", "SPEC_NONE"),
    (0x45, "i32.eqz", "IMM_NONE", "i>i"),
]
for i, n in enumerate(["eq", "ne", "lt_s", "lt_u", "gt_s", "gt_u", "le_s", "le_u", "ge_s", "ge_u"]):
    primary.append((0x46 + i, "i32." + n, "IMM_NONE", "ii>i"))
primary.append((0x50, "i64.eqz", "IMM_NONE", "I>i"))
for i, n in enumerate(["eq", "ne", "lt_s", "lt_u", "gt_s", "gt_u", "le_s", "le_u", "ge_s", "ge_u"]):
    primary.append((0x51 + i, "i64." + n, "IMM_NONE", "II>i"))
for i, n in enumerate(["eq", "ne", "lt", "gt", "le", "ge"]):
    primary.append((0x5b + i, "f32." + n, "IMM_NONE", "ff>i"))
for i, n in enumerate(["eq", "ne", "lt", "gt", "le", "ge"]):
    primary.append((0x61 + i, "f64." + n, "IMM_NONE", "FF>i"))
i32_ops = ["clz", "ctz", "popcnt", "add", "sub", "mul", "div_s", "div_u", "rem_s", "rem_u",
           "and", "or", "xor", "shl", "shr_s", "shr_u", "rotl", "rotr"]
for i, n in enumerate(i32_ops):
    primary.append((0x67 + i, "i32." + n, "IMM_NONE", "i>i" if i < 3 else "ii>i"))
i64_ops = ["clz", "ctz", "popcnt", "add", "sub", "mul", "div_s", "div_u", "rem_s", "rem_u",
           "and", "or", "xor", "shl", "shr_s", "shr_u", "rotl", "rotr"]
for i, n in enumerate(i64_ops):
    primary.append((0x79 + i, "i64." + n, "IMM_NONE", "I>I" if i < 3 else "II>I"))
f32_ops = ["abs", "neg", "ceil", "floor", "trunc", "nearest", "sqrt", "add", "sub", "mul", "div",
           "min", "max", "copysign"]
for i, n in enumerate(f32_ops):
    primary.append((0x8b + i, "f32." + n, "IMM_NONE", "f>f" if i < 7 else "ff>f"))
f64_ops = ["abs", "neg", "ceil", "floor", "trunc", "nearest", "sqrt", "add", "sub", "mul", "div",
           "min", "max", "copysign"]
for i, n in enumerate(f64_ops):
    primary.append((0x99 + i, "f64." + n, "IMM_NONE", "F>F" if i < 7 else "FF>F"))
conversions = [
    (0xa7, "i32.wrap_i64", "I>i"), (0xa8, "i32.trunc_f32_s", "f>i"), (0xa9, "i32.trunc_f32_u", "f>i"),
    (0xaa, "i32.trunc_f64_s", "F>i"), (0xab, "i32.trunc_f64_u", "F>i"),
    (0xac, "i64.extend_i32_s", "i>I"), (0xad, "i64.extend_i32_u", "i>I"),
    (0xae, "i64.trunc_f32_s", "f>I"), (0xaf, "i64.trunc_f32_u", "f>I"),
    (0xb0, "i64.trunc_f64_s", "F>I"), (0xb1, "i64.trunc_f64_u", "F>I"),
    (0xb2, "f32.convert_i32_s", "i>f"), (0xb3, "f32.convert_i32_u", "i>f"),
    (0xb4, "f32.convert_i64_s", "I>f"), (0xb5, "f32.convert_i64_u", "I>f"),
    (0xb6, "f32.demote_f64", "F>f"),
    (0xb7, "f64.convert_i32_s", "i>F"), (0xb8, "f64.convert_i32_u", "i>F"),
    (0xb9, "f64.convert_i64_s", "I>F"), (0xba, "f64.convert_i64_u", "I>F"),
    (0xbb, "f64.promote_f32", "f>F"),
    (0xbc, "i32.reinterpret_f32", "f>i"), (0xbd, "i64.reinterpret_f64", "F>I"),
    (0xbe, "f32.reinterpret_i32", "i>f"), (0xbf, "f64.reinterpret_i64", "I>F"),
]
for op, name, sig in conversions:
    primary.append((op, name, "IMM_NONE", sig))
for i, n in enumerate(["i32.extend8_s", "i32.extend16_s", "i64.extend8_s", "i64.extend16_s", "i64.extend32_s"]):
    primary.append((0xc0 + i, n, "IMM_NONE", "i>i" if i < 2 else "I>I"))
primary += [
    (0xd0, "ref.null", "IMM_HEAPTYPE", "-", "SPEC_REF_NULL"),
    (0xd1, "ref.is_null", "IMM_NONE", "-", "SPEC_REF_IS_NULL"),
    (0xd2, "ref.func", "IMM_FUNCIDX", "-", "SPEC_REF_FUNC"),
]

fc = [
    (0, "i32.trunc_sat_f32_s", "IMM_NONE", "f>i", "SPEC_NONE"),
    (1, "i32.trunc_sat_f32_u", "IMM_NONE", "f>i", "SPEC_NONE"),
    (2, "i32.trunc_sat_f64_s", "IMM_NONE", "F>i", "SPEC_NONE"),
    (3, "i32.trunc_sat_f64_u", "IMM_NONE", "F>i", "SPEC_NONE"),
    (4, "i64.trunc_sat_f32_s", "IMM_NONE", "f>I", "SPEC_NONE"),
    (5, "i64.trunc_sat_f32_u", "IMM_NONE", "f>I", "SPEC_NONE"),
    (6, "i64.trunc_sat_f64_s", "IMM_NONE", "F>I", "SPEC_NONE"),
    (7, "i64.trunc_sat_f64_u", "IMM_NONE", "F>I", "SPEC_NONE"),
    (8, "memory.init", "IMM_MEM_INIT", "-", "SPEC_MEMORY_INIT"),
    (9, "data.drop", "IMM_DATAIDX", "-", "SPEC_DATA_DROP"),
    (10, "memory.copy", "IMM_MEM_COPY", "-", "SPEC_MEMORY_COPY"),
    (11, "memory.fill", "IMM_MEMIDX", "-", "SPEC_MEMORY_FILL"),
    (12, "table.init", "IMM_TABLE_INIT", "-", "SPEC_TABLE_INIT"),
    (13, "elem.drop", "IMM_ELEMIDX", "-", "SPEC_ELEM_DROP"),
    (14, "table.copy", "IMM_TABLE_COPY", "-", "SPEC_TABLE_COPY"),
    (15, "table.grow", "IMM_TABLEIDX", "-", "SPEC_TABLE_GROW"),
    (16, "table.size", "IMM_TABLEIDX", ">i", "SPEC_TABLE_SIZE"),
    (17, "table.fill", "IMM_TABLEIDX", "-", "SPEC_TABLE_FILL"),
]

fd = [None] * 256


def simd(op, name, imm, sig, special="SPEC_NONE"):
    fd[op] = (op, name, imm, sig, special)


simd(0, "v128.load", "IMM_MEMARG", "-", "SPEC_MEM_LOAD")
for i, n in enumerate(["v128.load8x8_s", "v128.load8x8_u", "v128.load16x4_s", "v128.load16x4_u",
                       "v128.load32x2_s", "v128.load32x2_u", "v128.load8_splat", "v128.load16_splat",
                       "v128.load32_splat", "v128.load64_splat"], start=1):
    simd(i, n, "IMM_MEMARG", "-", "SPEC_MEM_LOAD")
simd(11, "v128.store", "IMM_MEMARG", "-", "SPEC_MEM_STORE")
simd(12, "v128.const", "IMM_V128", ">v")
simd(13, "i8x16.shuffle", "IMM_SHUFFLE", "vv>v")
simd(14, "i8x16.swizzle", "IMM_NONE", "vv>v")
simd(15, "i8x16.splat", "IMM_NONE", "i>v")
simd(16, "i16x8.splat", "IMM_NONE", "i>v")
simd(17, "i32x4.splat", "IMM_NONE", "i>v")
simd(18, "i64x2.splat", "IMM_NONE", "I>v")
simd(19, "f32x4.splat", "IMM_NONE", "f>v")
simd(20, "f64x2.splat", "IMM_NONE", "F>v")
simd(21, "i8x16.extract_lane_s", "IMM_LANE", "v>i")
simd(22, "i8x16.extract_lane_u", "IMM_LANE", "v>i")
simd(23, "i8x16.replace_lane", "IMM_LANE", "vi>v")
simd(24, "i16x8.extract_lane_s", "IMM_LANE", "v>i")
simd(25, "i16x8.extract_lane_u", "IMM_LANE", "v>i")
simd(26, "i16x8.replace_lane", "IMM_LANE", "vi>v")
simd(27, "i32x4.extract_lane", "IMM_LANE", "v>i")
simd(28, "i32x4.replace_lane", "IMM_LANE", "vi>v")
simd(29, "i64x2.extract_lane", "IMM_LANE", "v>I")
simd(30, "i64x2.replace_lane", "IMM_LANE", "vI>v")
simd(31, "f32x4.extract_lane", "IMM_LANE", "v>f")
simd(32, "f32x4.replace_lane", "IMM_LANE", "vf>v")
simd(33, "f64x2.extract_lane", "IMM_LANE", "v>F")
simd(34, "f64x2.replace_lane", "IMM_LANE", "vF>v")

op = 35
for t in ["i8x16", "i16x8", "i32x4"]:
    for n in ["eq", "ne", "lt_s", "lt_u", "gt_s", "gt_u", "le_s", "le_u", "ge_s", "ge_u"]:
        simd(op, "%s.%s" % (t, n), "IMM_NONE", "vv>v")
        op += 1
for n in ["eq", "ne", "lt", "gt", "le", "ge"]:
    simd(op, "f32x4." + n, "IMM_NONE", "vv>v")
    op += 1
for n in ["eq", "ne", "lt", "gt", "le", "ge"]:
    simd(op, "f64x2." + n, "IMM_NONE", "vv>v")
    op += 1
assert op == 77
simd(77, "v128.not", "IMM_NONE", "v>v")
simd(78, "v128.and", "IMM_NONE", "vv>v")
simd(79, "v128.andnot", "IMM_NONE", "vv>v")
simd(80, "v128.or", "IMM_NONE", "vv>v")
simd(81, "v128.xor", "IMM_NONE", "vv>v")
simd(82, "v128.bitselect", "IMM_NONE", "vvv>v")
simd(83, "v128.any_true", "IMM_NONE", "v>i")
for i, n in enumerate(["v128.load8_lane", "v128.load16_lane", "v128.load32_lane", "v128.load64_lane"]):
    simd(84 + i, n, "IMM_MEMARG_LANE", "iv>v", "SPEC_MEM_LOAD_LANE")
for i, n in enumerate(["v128.store8_lane", "v128.store16_lane", "v128.store32_lane", "v128.store64_lane"]):
    simd(88 + i, n, "IMM_MEMARG_LANE", "-", "SPEC_MEM_STORE_LANE")
simd(92, "v128.load32_zero", "IMM_MEMARG", "-", "SPEC_MEM_LOAD")
simd(93, "v128.load64_zero", "IMM_MEMARG", "-", "SPEC_MEM_LOAD")
simd(94, "f32x4.demote_f64x2_zero", "IMM_NONE", "v>v")
simd(95, "f64x2.promote_low_f32x4", "IMM_NONE", "v>v")
simd(96, "i8x16.abs", "IMM_NONE", "v>v")
simd(97, "i8x16.neg", "IMM_NONE", "v>v")
simd(98, "i8x16.popcnt", "IMM_NONE", "v>v")
simd(99, "i8x16.all_true", "IMM_NONE", "v>i")
simd(100, "i8x16.bitmask", "IMM_NONE", "v>i")
simd(101, "i8x16.narrow_i16x8_s", "IMM_NONE", "vv>v")
simd(102, "i8x16.narrow_i16x8_u", "IMM_NONE", "vv>v")
simd(103, "f32x4.ceil", "IMM_NONE", "v>v")
simd(104, "f32x4.floor", "IMM_NONE", "v>v")
simd(105, "f32x4.trunc", "IMM_NONE", "v>v")
simd(106, "f32x4.nearest", "IMM_NONE", "v>v")
simd(107, "i8x16.shl", "IMM_NONE", "vi>v")
simd(108, "i8x16.shr_s", "IMM_NONE", "vi>v")
simd(109, "i8x16.shr_u", "IMM_NONE", "vi>v")
simd(110, "i8x16.add", "IMM_NONE", "vv>v")
simd(111, "i8x16.add_sat_s", "IMM_NONE", "vv>v")
simd(112, "i8x16.add_sat_u", "IMM_NONE", "vv>v")
simd(113, "i8x16.sub", "IMM_NONE", "vv>v")
simd(114, "i8x16.sub_sat_s", "IMM_NONE", "vv>v")
simd(115, "i8x16.sub_sat_u", "IMM_NONE", "vv>v")
simd(116, "f64x2.ceil", "IMM_NONE", "v>v")
simd(117, "f64x2.floor", "IMM_NONE", "v>v")
simd(118, "i8x16.min_s", "IMM_NONE", "vv>v")
simd(119, "i8x16.min_u", "IMM_NONE", "vv>v")
simd(120, "i8x16.max_s", "IMM_NONE", "vv>v")
simd(121, "i8x16.max_u", "IMM_NONE", "vv>v")
simd(122, "f64x2.trunc", "IMM_NONE", "v>v")
simd(123, "i8x16.avgr_u", "IMM_NONE", "vv>v")
simd(124, "i16x8.extadd_pairwise_i8x16_s", "IMM_NONE", "v>v")
simd(125, "i16x8.extadd_pairwise_i8x16_u", "IMM_NONE", "v>v")
simd(126, "i32x4.extadd_pairwise_i16x8_s", "IMM_NONE", "v>v")
simd(127, "i32x4.extadd_pairwise_i16x8_u", "IMM_NONE", "v>v")
simd(128, "i16x8.abs", "IMM_NONE", "v>v")
simd(129, "i16x8.neg", "IMM_NONE", "v>v")
simd(130, "i16x8.q15mulr_sat_s", "IMM_NONE", "vv>v")
simd(131, "i16x8.all_true", "IMM_NONE", "v>i")
simd(132, "i16x8.bitmask", "IMM_NONE", "v>i")
simd(133, "i16x8.narrow_i32x4_s", "IMM_NONE", "vv>v")
simd(134, "i16x8.narrow_i32x4_u", "IMM_NONE", "vv>v")
simd(135, "i16x8.extend_low_i8x16_s", "IMM_NONE", "v>v")
simd(136, "i16x8.extend_high_i8x16_s", "IMM_NONE", "v>v")
simd(137, "i16x8.extend_low_i8x16_u", "IMM_NONE", "v>v")
simd(138, "i16x8.extend_high_i8x16_u", "IMM_NONE", "v>v")
simd(139, "i16x8.shl", "IMM_NONE", "vi>v")
simd(140, "i16x8.shr_s", "IMM_NONE", "vi>v")
simd(141, "i16x8.shr_u", "IMM_NONE", "vi>v")
simd(142, "i16x8.add", "IMM_NONE", "vv>v")
simd(143, "i16x8.add_sat_s", "IMM_NONE", "vv>v")
simd(144, "i16x8.add_sat_u", "IMM_NONE", "vv>v")
simd(145, "i16x8.sub", "IMM_NONE", "vv>v")
simd(146, "i16x8.sub_sat_s", "IMM_NONE", "vv>v")
simd(147, "i16x8.sub_sat_u", "IMM_NONE", "vv>v")
simd(148, "f64x2.nearest", "IMM_NONE", "v>v")
simd(149, "i16x8.mul", "IMM_NONE", "vv>v")
simd(150, "i16x8.min_s", "IMM_NONE", "vv>v")
simd(151, "i16x8.min_u", "IMM_NONE", "vv>v")
simd(152, "i16x8.max_s", "IMM_NONE", "vv>v")
simd(153, "i16x8.max_u", "IMM_NONE", "vv>v")
simd(155, "i16x8.avgr_u", "IMM_NONE", "vv>v")
simd(156, "i16x8.extmul_low_i8x16_s", "IMM_NONE", "vv>v")
simd(157, "i16x8.extmul_high_i8x16_s", "IMM_NONE", "vv>v")
simd(158, "i16x8.extmul_low_i8x16_u", "IMM_NONE", "vv>v")
simd(159, "i16x8.extmul_high_i8x16_u", "IMM_NONE", "vv>v")
simd(160, "i32x4.abs", "IMM_NONE", "v>v")
simd(161, "i32x4.neg", "IMM_NONE", "v>v")
simd(163, "i32x4.all_true", "IMM_NONE", "v>i")
simd(164, "i32x4.bitmask", "IMM_NONE", "v>i")
simd(167, "i32x4.extend_low_i16x8_s", "IMM_NONE", "v>v")
simd(168, "i32x4.extend_high_i16x8_s", "IMM_NONE", "v>v")
simd(169, "i32x4.extend_low_i16x8_u", "IMM_NONE", "v>v")
simd(170, "i32x4.extend_high_i16x8_u", "IMM_NONE", "v>v")
simd(171, "i32x4.shl", "IMM_NONE", "vi>v")
simd(172, "i32x4.shr_s", "IMM_NONE", "vi>v")
simd(173, "i32x4.shr_u", "IMM_NONE", "vi>v")
simd(174, "i32x4.add", "IMM_NONE", "vv>v")
simd(177, "i32x4.sub", "IMM_NONE", "vv>v")
simd(181, "i32x4.mul", "IMM_NONE", "vv>v")
simd(182, "i32x4.min_s", "IMM_NONE", "vv>v")
simd(183, "i32x4.min_u", "IMM_NONE", "vv>v")
simd(184, "i32x4.max_s", "IMM_NONE", "vv>v")
simd(185, "i32x4.max_u", "IMM_NONE", "vv>v")
simd(186, "i32x4.dot_i16x8_s", "IMM_NONE", "vv>v")
simd(188, "i32x4.extmul_low_i16x8_s", "IMM_NONE", "vv>v")
simd(189, "i32x4.extmul_high_i16x8_s", "IMM_NONE", "vv>v")
simd(190, "i32x4.extmul_low_i16x8_u", "IMM_NONE", "vv>v")
simd(191, "i32x4.extmul_high_i16x8_u", "IMM_NONE", "vv>v")
simd(192, "i64x2.abs", "IMM_NONE", "v>v")
simd(193, "i64x2.neg", "IMM_NONE", "v>v")
simd(195, "i64x2.all_true", "IMM_NONE", "v>i")
simd(196, "i64x2.bitmask", "IMM_NONE", "v>i")
simd(199, "i64x2.extend_low_i32x4_s", "IMM_NONE", "v>v")
simd(200, "i64x2.extend_high_i32x4_s", "IMM_NONE", "v>v")
simd(201, "i64x2.extend_low_i32x4_u", "IMM_NONE", "v>v")
simd(202, "i64x2.extend_high_i32x4_u", "IMM_NONE", "v>v")
simd(203, "i64x2.shl", "IMM_NONE", "vi>v")
simd(204, "i64x2.shr_s", "IMM_NONE", "vi>v")
simd(205, "i64x2.shr_u", "IMM_NONE", "vi>v")
simd(206, "i64x2.add", "IMM_NONE", "vv>v")
simd(209, "i64x2.sub", "IMM_NONE", "vv>v")
simd(213, "i64x2.mul", "IMM_NONE", "vv>v")
simd(214, "i64x2.eq", "IMM_NONE", "vv>v")
simd(215, "i64x2.ne", "IMM_NONE", "vv>v")
simd(216, "i64x2.lt_s", "IMM_NONE", "vv>v")
simd(217, "i64x2.gt_s", "IMM_NONE", "vv>v")
simd(218, "i64x2.le_s", "IMM_NONE", "vv>v")
simd(219, "i64x2.ge_s", "IMM_NONE", "vv>v")
simd(220, "i64x2.extmul_low_i32x4_s", "IMM_NONE", "vv>v")
simd(221, "i64x2.extmul_high_i32x4_s", "IMM_NONE", "vv>v")
simd(222, "i64x2.extmul_low_i32x4_u", "IMM_NONE", "vv>v")
simd(223, "i64x2.extmul_high_i32x4_u", "IMM_NONE", "vv>v")
simd(224, "f32x4.abs", "IMM_NONE", "v>v")
simd(225, "f32x4.neg", "IMM_NONE", "v>v")
simd(227, "f32x4.sqrt", "IMM_NONE", "v>v")
for i, n in enumerate(["add", "sub", "mul", "div", "min", "max", "pmin", "pmax"], start=228):
    simd(i, "f32x4." + n, "IMM_NONE", "vv>v")
simd(236, "f64x2.abs", "IMM_NONE", "v>v")
simd(237, "f64x2.neg", "IMM_NONE", "v>v")
simd(239, "f64x2.sqrt", "IMM_NONE", "v>v")
for i, n in enumerate(["add", "sub", "mul", "div", "min", "max", "pmin", "pmax"], start=240):
    simd(i, "f64x2." + n, "IMM_NONE", "vv>v")
simd(248, "i32x4.trunc_sat_f32x4_s", "IMM_NONE", "v>v")
simd(249, "i32x4.trunc_sat_f32x4_u", "IMM_NONE", "v>v")
simd(250, "f32x4.convert_i32x4_s", "IMM_NONE", "v>v")
simd(251, "f32x4.convert_i32x4_u", "IMM_NONE", "v>v")
simd(252, "i32x4.trunc_sat_f64x2_s_zero", "IMM_NONE", "v>v")
simd(253, "i32x4.trunc_sat_f64x2_u_zero", "IMM_NONE", "v>v")
simd(254, "f64x2.convert_low_i32x4_s", "IMM_NONE", "v>v")
simd(255, "f64x2.convert_low_i32x4_u", "IMM_NONE", "v>v")

out = []
out.append("/* WebAssembly opcode metadata tables — generated by tools/gen_ops.py. Do not edit by hand. */")
out.append("#ifndef CWASM_WASM_OPS_HP")
out.append("#define CWASM_WASM_OPS_HP")
out.append("#include <stdint.h>")
out.append("#include <stddef.h>")
out.append('#include "wasm_format.hp"')
out.append("")
out.append("static const WasmOpMeta wasm_primary_ops[] = {")
for e in primary:
    out.append(sig_row(*e))
out.append("};")
out.append("#define WASM_PRIMARY_OPS_N (sizeof(wasm_primary_ops) / sizeof(wasm_primary_ops[0]))")
out.append("")
out.append("static const WasmOpMeta wasm_fc_ops[] = {")
for e in fc:
    out.append(sig_row(*e))
out.append("};")
out.append("#define WASM_FC_OPS_N (sizeof(wasm_fc_ops) / sizeof(wasm_fc_ops[0]))")
out.append("")
out.append("static const WasmOpMeta wasm_fd_ops[256] = {")
for i in range(256):
    if fd[i] is None:
        out.append("    {0x%02x, (const char *)0, IMM_NONE, SPEC_ILLEGAL, 0, {0}, 0, {0}}," % i)
    else:
        out.append(sig_row(*fd[i]))
out.append("};")
out.append("")
out.append("class WasmOps {")
out.append("    WasmOps(void) { }")
out.append("")
out.append("    const WasmOpMeta *lookup_primary(uint32_t op) {")
out.append("        switch (op) {")
for i, e in enumerate(primary):
    out.append("            case 0x%02x: return &wasm_primary_ops[%d];" % (e[0], i))
out.append("            default: return (const WasmOpMeta *)0;")
out.append("        }")
out.append("    }")
out.append("")
out.append("    const WasmOpMeta *lookup_fc(uint32_t sub) {")
out.append("        switch (sub) {")
for i, e in enumerate(fc):
    out.append("            case %d: return &wasm_fc_ops[%d];" % (e[0], i))
out.append("            default: return (const WasmOpMeta *)0;")
out.append("        }")
out.append("    }")
out.append("")
out.append("    const WasmOpMeta *lookup_op(uint8_t prefix, uint32_t sub) {")
out.append("        if (prefix == 0xfc)")
out.append("            return this->lookup_fc(sub);")
out.append("        if (prefix == 0xfd) {")
out.append("            if (sub < 256 && wasm_fd_ops[sub].name != (const char *)0)")
out.append("                return &wasm_fd_ops[sub];")
out.append("            return (const WasmOpMeta *)0;")
out.append("        }")
out.append("        if (prefix == 0x00)")
out.append("            return this->lookup_primary(sub);")
out.append("        return (const WasmOpMeta *)0;")
out.append("    }")
out.append("};")
out.append("")
out.append("#endif")
sys.stdout.write("\n".join(out) + "\n")
