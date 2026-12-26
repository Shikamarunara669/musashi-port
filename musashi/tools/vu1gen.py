#!/usr/bin/env python3
"""Version 2 (2026-12): registers as SIMD locals, FPU in round-to-zero + flush-to-zero mode, operand clamping only where a
register can hold a non-arithmetic bit pattern. Old version: backups/vu1gen.py.v1.
VU1 microprogram -> C++ static recompiler (one 16 KB code image).
Semantics follow ps2xRuntime's VU1Interpreter with PS2X_VU_FAST (results written at once): same operand/result
normalization, MAC flags, clip shift register, delay slots, the branch-VI quirk (a branch reading a VI written by the
previous pair sees the old value). Q/P/flag latencies are NOT modeled; hazard_report() lists every place where that
could differ from hardware/interpreter timing.
Usage: vu1gen.py code.bin hash_hex entry1,entry2,... out.cpp [--vu0]
--vu0: a VU0 image (4 KB code, 4 KB data, no XGKICK); the namespace is vu0c_<hash>."""
import struct, sys

CODE = open(sys.argv[1], 'rb').read()
HASH = sys.argv[2]
ENTRIES = [int(x, 16) for x in sys.argv[3].split(',') if x != 'auto']
if 'auto' in sys.argv[3].split(','):
    # MSCNT resumes after any E-bit end: the pair after each E-bit pair's delay slot is a possible start.
    import struct as _st
    for _pc in range(0, len(CODE) - 8, 8):
        _lo, _up = _st.unpack_from('<II', CODE, _pc)
        if (_up >> 30) & 1 and not (_up >> 31) & 1 and _pc + 16 + 8 <= len(CODE):
            ENTRIES.append(_pc + 16)
OUT = sys.argv[4]
VU0 = '--vu0' in sys.argv[5:]
MASK = 0x0FFF if VU0 else 0x3FFF
DMASK = '0x0FF0u' if VU0 else '0x3FF0u'

def pair(pc):
    lo, up = struct.unpack_from('<II', CODE, pc)
    return lo, up

DEST = lambda w: (w >> 21) & 0xF
FT = lambda w: (w >> 16) & 0x1F
FS = lambda w: (w >> 11) & 0x1F
FD = lambda w: (w >> 6) & 0x1F
VIT = lambda w: (w >> 16) & 0xF
VIS = lambda w: (w >> 11) & 0xF
VID = lambda w: (w >> 6) & 0xF
def IMM11(w):
    v = w & 0x7FF
    return v - 0x800 if v & 0x400 else v
def IMM15(w):
    # IADDIU/ISUBIU immediate is an unsigned 15-bit value
    return (w & 0x7FF) | (((w >> 21) & 0xF) << 11)
LANES = [(0, 8), (1, 4), (2, 2), (3, 1)]  # component, dest bit

def lanes_of(dest):
    return [c for c, b in LANES if dest & b]

# ---------------------------------------------------------------- lower decode (info for analysis)
BRANCH_OPS = {0x20: 'b', 0x21: 'bal', 0x24: 'jr', 0x25: 'jalr', 0x28: 'ibeq', 0x29: 'ibne', 0x2C: 'ibltz', 0x2D: 'ibgtz',
              0x2E: 'iblez', 0x2F: 'ibgez'}

def lower_kind(lo):
    if lo in (0, 0x8000033C):
        return 'nop', None
    op = lo >> 25
    if op == 0x40:
        f = lo & 0x3F
        if f >= 0x3C:
            return 'sp2', (lo & 3) | ((lo >> 4) & 0x7C)
        return 'sp1', f
    return 'op', op

def is_branch(lo):
    k, v = lower_kind(lo)
    return k == 'op' and v in BRANCH_OPS

def branch_target(pc, lo):
    return (pc + 8 + IMM11(lo) * 8) & MASK

def lower_vi_write(lo):
    """VI register written by the lower op and whether it delays the next branch read (IALU-like)."""
    k, v = lower_kind(lo)
    if k == 'op':
        if v in (0x04, 0x08, 0x09):
            return VIT(lo), v in (0x08, 0x09)
        if v in (0x10, 0x12, 0x13):
            return 1, False
        if v in (0x14, 0x16, 0x17, 0x18, 0x1A, 0x1B, 0x1C):
            return VIT(lo), False
        if v in (0x21, 0x25):
            return VIT(lo), False
    if k == 'sp1':
        if v in (0x30, 0x31, 0x34, 0x35):
            return VID(lo), True
        if v == 0x32:
            return VIT(lo), True
    if k == 'sp2':
        if v in (0x34, 0x36):
            return VIS(lo), True
        if v in (0x35, 0x37):
            return VIT(lo), True
        if v in (0x3C, 0x3E, 0x68, 0x69):
            return VIT(lo), v == 0x3C
    return 0, False

def branch_reads(lo):
    k, v = lower_kind(lo)
    if k != 'op':
        return set()
    if v in (0x28, 0x29):
        return {VIS(lo), VIT(lo)} - {0}
    if v in (0x2C, 0x2D, 0x2E, 0x2F, 0x24, 0x25):
        return {VIS(lo)} - {0}
    return set()

# ---------------------------------------------------------------- reachability
reach = set()
jr_sites = []
bal_returns = set()
work = list(ENTRIES)
while work:
    pc = work.pop() & MASK
    while pc not in reach and pc + 8 <= len(CODE):
        reach.add(pc)
        lo, up = pair(pc)
        ibit = (up >> 31) & 1
        ebit = (up >> 30) & 1
        if not ibit and is_branch(lo):
            k, v = lower_kind(lo)
            name = BRANCH_OPS[v]
            reach.add((pc + 8) & MASK)  # delay slot
            if name in ('bal', 'jalr'):
                bal_returns.add((pc + 16) & MASK)
                work.append((pc + 16) & MASK)
            if name in ('jr', 'jalr'):
                jr_sites.append(pc)
            else:
                work.append(branch_target(pc, lo))
            if name in ('b', 'bal', 'jr', 'jalr'):
                break  # no fallthrough after delay slot
            pc = (pc + 16) & MASK
            continue
        if ebit:
            reach.add((pc + 8) & MASK)
            break
        pc = (pc + 8) & MASK
for r in bal_returns:
    if r not in reach:
        work = [r]
        # (handled by loop above when added); keep simple: re-run
reach_sorted = sorted(reach)

# ---------------------------------------------------------------- hazard report
def upper_is_fmac(up):
    op = up & 0x3F
    if op <= 0x2F:
        return not (0x10 <= op <= 0x17 or op in (0x1D, 0x1F, 0x2B, 0x2F))
    sp = (up & 3) | ((up >> 4) & 0x7C)
    return sp <= 0x0F or 0x18 <= sp <= 0x1C or sp == 0x1E or 0x20 <= sp <= 0x2A or sp in (0x2C, 0x2D, 0x2E)

def upper_is_clip(up):
    return (up & 0x3F) >= 0x3C and ((up & 3) | ((up >> 4) & 0x7C)) == 0x1F

def upper_reads_q(up):
    op = up & 0x3F
    if op <= 0x2F:
        return op in (0x1C, 0x20, 0x21, 0x24, 0x25)
    sp = (up & 3) | ((up >> 4) & 0x7C)
    return sp in (0x1C, 0x20, 0x21, 0x24, 0x25)

warnings = []
for pc in reach_sorted:
    lo, up = pair(pc)
    if (up >> 31) & 1:
        continue
    k, v = lower_kind(lo)
    window = []
    def back(n):
        res = []
        p = pc
        for _ in range(n):
            p = (p - 8) & MASK
            if p not in reach:
                break
            res.append(p)
        return res
    if k == 'op' and v in (0x18, 0x1A, 0x1B):  # FMEQ/FMAND/FMOR read MAC
        for p in back(3):
            if upper_is_fmac(pair(p)[1]):
                warnings.append('%04x MAC read %d pairs after FMAC at %04x' % (pc, (pc - p) // 8, p))
    if k == 'op' and v in (0x10, 0x12, 0x13, 0x1C):  # clip reads
        for p in back(3):
            if upper_is_clip(pair(p)[1]):
                warnings.append('%04x CLIP read %d pairs after CLIP at %04x' % (pc, (pc - p) // 8, p))
    # Q readers after DIV without WAITQ
    if upper_reads_q(up):
        for p in back(13):
            plo, pup = pair(p)
            pk, pv = lower_kind(plo)
            if pk == 'sp2' and pv == 0x3B:
                break
            if pk == 'sp2' and pv in (0x38, 0x39, 0x3A) and not (pup >> 31) & 1 and (pc - p) // 8 < (13 if pv == 0x3A else 7):
                warnings.append('%04x Q read %d pairs after DIV at %04x (no WAITQ)' % (pc, (pc - p) // 8, p))
                break
    if k == 'sp2' and v == 0x64:  # MFP
        for p in back(54):
            plo, pup = pair(p)
            pk, pv = lower_kind(plo)
            if pk == 'sp2' and pv == 0x7B:
                break
            EFU_LAT = {0x70: 11, 0x71: 18, 0x72: 18, 0x73: 24, 0x74: 54, 0x75: 54, 0x76: 12, 0x78: 12, 0x79: 18, 0x7A: 12, 0x7C: 29, 0x7D: 54, 0x7E: 44}
            if pk == 'sp2' and pv in EFU_LAT and not (pup >> 31) & 1 and (pc - p) // 8 < EFU_LAT[pv]:
                warnings.append('%04x MFP %d pairs after EFU at %04x (no WAITP)' % (pc, (pc - p) // 8, p))
                break


# ---------------------------------------------------------------- MAC flag sources (static timing model)
def upper_regs(up):
    """(vf reads, vf write, acc read, acc write) for the stall model."""
    op = up & 0x3F
    dest = DEST(up)
    fs, ft, fd = FS(up), FT(up), FD(up)
    if op <= 0x2F:
        reads = {fs, ft}
        accr = op in (0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x21, 0x23, 0x25, 0x27, 0x29, 0x2D, 0x2E)
        return reads, (fd if dest else 0), accr, False
    sp = (up & 3) | ((up >> 4) & 0x7C)
    if sp in (0x2F, 0x30):
        return set(), 0, False, False
    if 0x10 <= sp <= 0x17 or sp == 0x1D:
        return {fs}, (ft if dest else 0), False, False
    if sp == 0x1F:
        return {fs, ft}, 0, False, False
    accr = sp in (0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x21, 0x23, 0x25, 0x27, 0x29, 0x2D)
    return {fs, ft}, 0, accr, bool(dest)

def lower_regs(lo):
    k, v = lower_kind(lo)
    r, w = set(), 0
    if k == 'op':
        if v == 0x00: w = FT(lo)
        elif v == 0x01: r = {FS(lo)}
    elif k == 'sp2':
        if v in (0x30, 0x31): r, w = {FS(lo)}, FT(lo)
        elif v in (0x34, 0x36, 0x3D, 0x64, 0x40, 0x41): w = FT(lo)
        elif v in (0x35, 0x37, 0x3C): r = {FS(lo)}
        elif v in (0x38, 0x3A): r = {FS(lo), FT(lo)}
        elif v == 0x39: r = {FT(lo)}
        elif 0x70 <= v <= 0x7E: r = {FS(lo)}
    return r - {0}, w

mac_sources = set()
mac_unresolved = []
for pc in reach_sorted:
    lo, up = pair(pc)
    if (up >> 31) & 1 or lower_kind(lo) not in [('op', 0x18), ('op', 0x1A), ('op', 0x1B)]:
        continue
    window = []
    p = pc
    for _ in range(16):
        p = (p - 8) & MASK
        if p not in reach:
            break
        window.append(p)
    window.reverse()
    seq = window + [pc]
    ready, acc_ready, t, issue = {}, 0, 0, {}
    for q_ in seq:
        qlo, qup = pair(q_)
        ur, uw, uaccr, uaccw = upper_regs(qup)
        lr, lw = (set(), 0) if (qup >> 31) & 1 else lower_regs(qlo)
        need = max([ready.get(r_, 0) for r_ in (ur | lr) - {0}] + [acc_ready if uaccr else 0, t])
        t = need
        issue[q_] = t
        if uw: ready[uw] = t + 4
        if lw: ready[lw] = t + 4
        if uaccw: acc_ready = t + 1
        t += 1
    R_ = issue[pc]
    src = None
    for q_ in reversed(window):
        if upper_is_fmac(pair(q_)[1]) and DEST(pair(q_)[1]) and issue[q_] + 4 <= R_:
            src = q_
            break
    if src is None:
        mac_unresolved.append(pc)
    else:
        mac_sources.add(src)
        warnings.append('%04x MAC read resolved to FMAC at %04x (issue %d, read %d)' % (pc, src, issue[src], R_))

# ---------------------------------------------------------------- code generation
out = []
E = out.append
unsupported = []

def f(x):
    return 'V%d' % x

# ---- which VF registers hold a "clean" value (result of FP arithmetic: never an 0xFF exponent, never denormal),
# so operand clamping can be skipped. Forward must-analysis over the control-flow graph; dispatch targets start unknown.
def _fmac_kind(up):
    """(reg written by upper, kind) kind: 'clean' or 'dirty'"""
    op = up & 0x3F
    if DEST(up) == 0: return 0, None
    if op <= 0x2F: return FD(up), 'clean'
    sp = (up & 3) | ((up >> 4) & 0x7C)
    if 0x10 <= sp <= 0x13 or sp == 0x1D: return FT(up), 'clean'
    if 0x14 <= sp <= 0x17: return FT(up), 'dirty'
    return 0, None
def _clean_transfer(pc, inp):
    lo, up = pair(pc)
    out_ = set(inp)
    ur, uk = _fmac_kind(up)
    if not (up >> 31) & 1:
        k, v = lower_kind(lo)
        w = 0; ok = False
        if k == 'op' and v == 0x00: w = FT(lo)
        elif k == 'sp2' and v in (0x34, 0x36, 0x3D, 0x64, 0x40, 0x41): w = FT(lo)
        elif k == 'sp2' and v in (0x30, 0x31): w = FT(lo); ok = FS(lo) == 0 or FS(lo) in inp
        if w and w != ur and DEST(lo):
            if ok and (DEST(lo) == 15 or w in inp): out_.add(w)
            else: out_.discard(w)
    if ur:
        if uk == 'clean' and (DEST(up) == 15 or ur in inp): out_.add(ur)
        else: out_.discard(ur)
    return out_
_roots = set(reach_sorted) if VU0 else ((set(e & MASK for e in ENTRIES) | bal_returns) & set(reach_sorted))
CLEAN = {pc: (set() if pc in _roots else None) for pc in reach_sorted}
_work = list(_roots)
while _work:
    _pc = _work.pop()
    _o = _clean_transfer(_pc, CLEAN[_pc])
    _succ = {(_pc + 8) & MASK}
    _pp = (_pc - 8) & MASK
    if _pp in reach and not (pair(_pp)[1] >> 31) & 1 and is_branch(pair(_pp)[0]) and BRANCH_OPS[lower_kind(pair(_pp)[0])[1]] not in ('jr', 'jalr'):
        _succ.add(branch_target(_pp, pair(_pp)[0]))
    for _s in _succ:
        if _s not in CLEAN: continue
        _n = set(_o) if CLEAN[_s] is None else CLEAN[_s] & _o
        if CLEAN[_s] is None or _n != CLEAN[_s]:
            CLEAN[_s] = _n; _work.append(_s)
CUR = set()
def is_clean(x):
    return x in ('acc', 'q', 'ii', 'V0') or (x[0] == 'V' and int(x[1:]) in CUR)

def emit_upper(pc, up, temp, need_flags):
    """Returns (code lines computing into temp, commit lines)."""
    op = up & 0x3F
    dest = DEST(up)
    fs, ft, fd = FS(up), FT(up), FD(up)
    L = lanes_of(dest)
    code, commit = [], []
    if dest == 0 and op != 0x3F and not ((op & 0x3C) == 0x3C and ((up & 3) | ((up >> 4) & 0x7C)) == 0x1F):
        # write mask empty: nothing visible (flags of a dest-0 op are not updated by the interpreter either)
        if op >= 0x3C:
            sp = (up & 3) | ((up >> 4) & 0x7C)
            if sp in (0x2F, 0x30):
                return code, commit
        return code, commit
    def vs(c): return 'N(%s[%d])' % (f(fs), c)
    def vt(c): return 'N(%s[%d])' % (f(ft), c)
    def bc(sel): return 'N(%s[%d])' % (f(ft), sel)
    accN = lambda c: 'N(acc[%d])' % c
    qN, iN = 'N(q)', 'N(ii)'
    def opnd(x):   # arithmetic operand: denormals are flushed by the FPU mode, so only 0xFF exponents need clamping
        return x if is_clean(x) else 'CL(%s)' % x
    def full(x):   # operand of a non-arithmetic use
        return x if is_clean(x) else 'NV(%s)' % x
    def vop(exprs4, o=None):
        import re as _re
        o = o or opnd
        if set(exprs4) == {'N(q)'}: return 'SPL(q)'
        if set(exprs4) == {'N(ii)'}: return 'SPL(ii)'
        m = [_re.fullmatch(r'N\((V\d+|acc)\[(\d)\]\)', e) for e in exprs4]
        if not all(m) or len(set(x.group(1) for x in m)) != 1:
            return None
        reg, ix = m[0].group(1), [int(x.group(2)) for x in m]
        if ix == [0, 1, 2, 3]: return o(reg)
        if len(set(ix)) == 1: return 'LANE<%d>(%s)' % (ix[0], o(reg))
        return 'SHUF<%d,%d,%d,%d>(%s)' % (*ix, o(reg))
    def commit_vec(target):
        dst = 'acc' if target == 'acc' else f(target)
        if target == 0: return
        commit.append('%s = t_;' % dst if len(L) == 4 else '%s = SEL<%d>(%s, t_);' % (dst, dest, dst))
    def fmac_vec(exprs, target):
        exprs = list(exprs)
        if exprs[3] == '0.0f':  # OPMULA / OPMSUB: lane w is not written
            if 3 in L: return False
            sw = lambda e: _re2.sub(r'\[\d\]', '[3]', e)
            import re as _re2
            exprs[3] = (sw(exprs[0][0]), exprs[0][1], sw(exprs[0][2]), sw(exprs[0][3])) if isinstance(exprs[0], tuple) else sw(exprs[0])
        if all(isinstance(e, tuple) for e in exprs):
            sg = exprs[0][1]
            va, vb, vc = vop([e[0] for e in exprs]), vop([e[2] for e in exprs]), vop([e[3] for e in exprs])
            if not (va and vb and vc): return False
            code.append('const v4f a_ = %s, b_ = %s, c_ = %s; v4f t_ = a_ %s b_ * c_;' % (va, vb, vc, sg))
            ex = '(long double)a_[l_] %s (long double)b_[l_] * (long double)c_[l_]' % sg
        else:
            import re as _re
            parts = [_re.fullmatch(r'(N\(.*?\)) ([-+*]) (N\(.*\))', e) for e in exprs]
            if not all(parts) or len(set(x.group(2) for x in parts)) != 1: return False
            op_ = parts[0].group(2)
            va, vb = vop([x.group(1) for x in parts]), vop([x.group(3) for x in parts])
            if not (va and vb): return False
            code.append('const v4f a_ = %s, b_ = %s; v4f t_ = a_ %s b_;' % (va, vb, op_))
            ex = '(long double)a_[l_] %s (long double)b_[l_]' % op_
        if need_flags:
            code.append('uint32_t m_ = 0; if (ALLOK(t_)) m_ = SGN(t_) & 0x%x; else for (int l_ = 0; l_ < 4; ++l_) if ((%d >> (3 - l_)) & 1) t_[l_] = RX(t_[l_], %s, m_, l_);' % (dest << 4, dest, ex))
        commit_vec(target)
        if need_flags: commit.append('mac = m_;')
        return True
    def fmac(exprs, target):
        # exprs: per component expression list (may contain 'PROD' two-step); target 'vf' reg or 'acc'
        if fmac_vec(exprs, target):
            return
        code.append('v4f t_ = SPL(0.0f); uint32_t m_ = 0; (void)m_;')
        for c in L:
            e = exprs[c]
            LD = lambda x: x.replace('N(', '(long double)N(')
            if isinstance(e, tuple):  # (a, sign, b, c) -> a sign (b*c), product rounded first
                a, sg, b, cc = e
                code.append('{ const float p_ = %s * %s; %s[%d] = %s %s p_; }' % (b, cc, temp, c, a, sg))
                ex = '%s %s %s * %s' % (LD(a), sg, LD(b), LD(cc))
            else:
                code.append('%s[%d] = %s;' % (temp, c, e))
                ex = LD(e)
            if need_flags:
                code.append('if (FASTOK(%s[%d])) %s[%d] = R(%s[%d], m_, %d); else %s[%d] = RX(%s[%d], %s, m_, %d);' % (temp, c, temp, c, temp, c, c, temp, c, temp, c, ex, c))
            else:
                code.append('if (!FASTOK(%s[%d])) %s[%d] = RX0(%s[%d], %s);' % (temp, c, temp, c, temp, c, ex))
        dst = 'acc' if target == 'acc' else f(target)
        commit_vec(target)
        if need_flags:
            commit.append('mac = m_;')
    def plain(exprs, target):
        import re as _re
        m = [_re.fullmatch(r'\(\((N\(.*?\)) ([<>]) (N\(.*?\))\) \? .*\)', e) for e in exprs]
        if all(m):
            va, vb = vop([x.group(1) for x in m], full), vop([x.group(3) for x in m], full)
            assert va and vb, exprs
            code.append('const v4f t_ = %s(%s, %s);' % ('VMAX' if m[0].group(2) == '>' else 'VMIN', va, vb))
            commit_vec(target); return
        m = _re.fullmatch(r'\(float\)I\((V\d+)\[0\]\) / (.*)', exprs[0])
        if m:
            code.append('const v4f t_ = ITOFV(%s, 1.0f / %s);' % (m.group(1), m.group(2))); commit_vec(target); return
        m = _re.fullmatch(r'F2I\(N\((V\d+)\[0\]\), (.*)\)', exprs[0])
        if m:
            code.append('const v4f t_ = FTOIV(%s, %s);' % (full(m.group(1)), m.group(2))); commit_vec(target); return
        m = _re.fullmatch(r'std::fabs\(N\((V\d+)\[0\]\)\)', exprs[0])
        if m:
            code.append('const v4f t_ = VABS(%s);' % full(m.group(1))); commit_vec(target); return
        assert False, exprs
        for c in L:
            code.append('%s[%d] = %s;' % (temp, c, exprs[c]))
        for c in L:
            commit.append('%s[%d] = %s[%d];' % (f(target), c, temp, c))
    four = range(4)
    if op <= 0x2F:
        b = op & 3
        if op <= 0x03: fmac([vs(c) + ' + ' + bc(b) for c in four], fd)
        elif op <= 0x07: fmac([vs(c) + ' - ' + bc(b) for c in four], fd)
        elif op <= 0x0B: fmac([(accN(c), '+', vs(c), bc(b)) for c in four], fd)
        elif op <= 0x0F: fmac([(accN(c), '-', vs(c), bc(b)) for c in four], fd)
        elif op <= 0x13: plain(['((%s > %s) ? %s : %s)' % (vs(c), bc(b), vs(c), bc(b)) for c in four], fd)
        elif op <= 0x17: plain(['((%s < %s) ? %s : %s)' % (vs(c), bc(b), vs(c), bc(b)) for c in four], fd)
        elif op <= 0x1B: fmac([vs(c) + ' * ' + bc(b) for c in four], fd)
        elif op == 0x1C: fmac([vs(c) + ' * ' + qN for c in four], fd)
        elif op == 0x1D: plain(['((%s > %s) ? %s : %s)' % (vs(c), iN, vs(c), iN) for c in four], fd)
        elif op == 0x1E: fmac([vs(c) + ' * ' + iN for c in four], fd)
        elif op == 0x1F: plain(['((%s < %s) ? %s : %s)' % (vs(c), iN, vs(c), iN) for c in four], fd)
        elif op == 0x20: fmac([vs(c) + ' + ' + qN for c in four], fd)
        elif op == 0x21: fmac([(accN(c), '+', vs(c), qN) for c in four], fd)
        elif op == 0x22: fmac([vs(c) + ' + ' + iN for c in four], fd)
        elif op == 0x23: fmac([(accN(c), '+', vs(c), iN) for c in four], fd)
        elif op == 0x24: fmac([vs(c) + ' - ' + qN for c in four], fd)
        elif op == 0x25: fmac([(accN(c), '-', vs(c), qN) for c in four], fd)
        elif op == 0x26: fmac([vs(c) + ' - ' + iN for c in four], fd)
        elif op == 0x27: fmac([(accN(c), '-', vs(c), iN) for c in four], fd)
        elif op == 0x28: fmac([vs(c) + ' + ' + vt(c) for c in four], fd)
        elif op == 0x29: fmac([(accN(c), '+', vs(c), vt(c)) for c in four], fd)
        elif op == 0x2A: fmac([vs(c) + ' * ' + vt(c) for c in four], fd)
        elif op == 0x2B: plain(['((%s > %s) ? %s : %s)' % (vs(c), vt(c), vs(c), vt(c)) for c in four], fd)
        elif op == 0x2C: fmac([vs(c) + ' - ' + vt(c) for c in four], fd)
        elif op == 0x2D: fmac([(accN(c), '-', vs(c), vt(c)) for c in four], fd)
        elif op == 0x2E:
            fmac([(accN(0), '-', vs(1), vt(2)), (accN(1), '-', vs(2), vt(0)), (accN(2), '-', vs(0), vt(1)), '0.0f'], fd)
        elif op == 0x2F: plain(['((%s < %s) ? %s : %s)' % (vs(c), vt(c), vs(c), vt(c)) for c in four], fd)
        return code, commit
    if op < 0x3C:
        unsupported.append('%04x upper %08x' % (pc, up)); return code, commit
    sp = (up & 3) | ((up >> 4) & 0x7C)
    b = sp & 3
    if sp <= 0x03: fmac([vs(c) + ' + ' + bc(b) for c in four], 'acc')
    elif sp <= 0x07: fmac([vs(c) + ' - ' + bc(b) for c in four], 'acc')
    elif sp <= 0x0B: fmac([(accN(c), '+', vs(c), bc(b)) for c in four], 'acc')
    elif sp <= 0x0F: fmac([(accN(c), '-', vs(c), bc(b)) for c in four], 'acc')
    elif sp <= 0x13:
        div = ['1.0f', '16.0f', '4096.0f', '32768.0f'][sp & 3]
        plain(['(float)I(%s[%d]) / %s' % (f(fs), c, div) for c in four], ft)
    elif sp <= 0x17:
        sc = ['1.0f', '16.0f', '4096.0f', '32768.0f'][sp & 3]
        plain(['F2I(%s, %s)' % (vs(c), sc) for c in four], ft)
    elif sp <= 0x1B: fmac([vs(c) + ' * ' + bc(b) for c in four], 'acc')
    elif sp == 0x1C: fmac([vs(c) + ' * ' + qN for c in four], 'acc')
    elif sp == 0x1D: plain(['std::fabs(%s)' % vs(c) for c in four], ft)
    elif sp == 0x1E: fmac([vs(c) + ' * ' + iN for c in four], 'acc')
    elif sp == 0x1F:
        code.append('{ const uint32_t cf_ = CLIPF(%s, %s); commitClip_ = ((clip << 6) | cf_) & 0xFFFFFFu; }' % (f(fs), f(ft)))
        commit.append('clip = commitClip_;')
    elif sp == 0x20: fmac([vs(c) + ' + ' + qN for c in four], 'acc')
    elif sp == 0x21: fmac([(accN(c), '+', vs(c), qN) for c in four], 'acc')
    elif sp == 0x22: fmac([vs(c) + ' + ' + iN for c in four], 'acc')
    elif sp == 0x23: fmac([(accN(c), '+', vs(c), iN) for c in four], 'acc')
    elif sp == 0x24: fmac([vs(c) + ' - ' + qN for c in four], 'acc')
    elif sp == 0x25: fmac([(accN(c), '-', vs(c), qN) for c in four], 'acc')
    elif sp == 0x26: fmac([vs(c) + ' - ' + iN for c in four], 'acc')
    elif sp == 0x27: fmac([(accN(c), '-', vs(c), iN) for c in four], 'acc')
    elif sp == 0x28: fmac([vs(c) + ' + ' + vt(c) for c in four], 'acc')
    elif sp == 0x29: fmac([(accN(c), '+', vs(c), vt(c)) for c in four], 'acc')
    elif sp == 0x2A: fmac([vs(c) + ' * ' + vt(c) for c in four], 'acc')
    elif sp == 0x2C: fmac([vs(c) + ' - ' + vt(c) for c in four], 'acc')
    elif sp == 0x2D: fmac([(accN(c), '-', vs(c), vt(c)) for c in four], 'acc')
    elif sp == 0x2E:
        fmac([vs(1) + ' * ' + vt(2), vs(2) + ' * ' + vt(0), vs(0) + ' * ' + vt(1), '0.0f'], 'acc')
    elif sp in (0x2F, 0x30):
        pass
    else:
        unsupported.append('%04x upper-special %02x %08x' % (pc, sp, up))
    return code, commit

def addr16(base_expr):
    return '((((uint32_t)(int32_t)(%s)) * 16u) & %s)' % (base_expr, DMASK)

def emit_lower(pc, lo, suppress_vf, old_vi):
    """C++ lines for the lower op. suppress_vf: drop its VF write (upper writes the same register).
    old_vi: (reg) whose pre-previous-pair value a branch must read (branch VI quirk)."""
    k, v = lower_kind(lo)
    dest = DEST(lo)
    L = lanes_of(dest)
    vfT, vfS, viT, viS, viD = FT(lo), FS(lo), VIT(lo), VIS(lo), VID(lo)
    c = []
    def setvf(reg, srcs):
        if reg == 0 or suppress_vf:
            return
        c.append('{ const v4f s_ = {%s}; %s = %s; }' % (', '.join(srcs), f(reg), 's_' if len(L) == 4 else 'SEL<%d>(%s, s_)' % (dest, f(reg))))
    def loadq(reg, a):
        if reg == 0 or suppress_vf:
            return
        c.append('{ const v4f s_ = LDQ(mem + %s); %s = %s; }' % (a, f(reg), 's_' if len(L) == 4 else 'SEL<%d>(%s, s_)' % (dest, f(reg))))
    def storeq(reg, a):
        if len(L) == 4: c.append('STQ(mem + %s, %s);' % (a, f(reg)))
        elif L: c.append('{ uint8_t *const m_p = mem + %s; STQ(m_p, SEL<%d>(LDQ(m_p), %s)); }' % (a, dest, f(reg)))
    def setvi(reg, expr):
        if reg != 0:
            c.append('vi[%d] = %s;' % (reg, expr))
    def brvi(reg):
        if reg == 0:
            return '0'
        if old_vi == reg:
            return 'oldvi_'
        return 'vi[%d]' % reg
    comp_sel = lambda: [cc for cc, bb in LANES if dest & bb][0] if dest else 3
    if k == 'nop':
        return c
    if k == 'op':
        if v == 0x00: loadq(vfT, addr16('vi[%d] + %d' % (viS, IMM11(lo))))
        elif v == 0x01: storeq(vfS, addr16('vi[%d] + %d' % (viT, IMM11(lo))))
        elif v == 0x04:
            if viT: c.append('{ uint32_t w_; std::memcpy(&w_, mem + %s + %d, 4); vi[%d] = (int32_t)(int16_t)(w_ & 0xFFFF); }' % (addr16('vi[%d] + %d' % (viS, IMM11(lo))), comp_sel() * 4, viT))
        elif v == 0x05:
            c.append('{ const uint32_t a_ = %s; const uint32_t w_ = (uint16_t)(vi[%d] & 0xFFFF);' % (addr16('vi[%d] + %d' % (viS, IMM11(lo))), viT))
            for comp in L:
                c.append('  std::memcpy(mem + a_ + %d, &w_, 4);' % (comp * 4))
            c.append('}')
        elif v == 0x08: setvi(viT, '(int16_t)(vi[%d] + %d)' % (viS, IMM15(lo)))
        elif v == 0x09: setvi(viT, '(int16_t)(vi[%d] - %d)' % (viS, IMM15(lo)))
        elif v == 0x10: c.append('vi[1] = ((clip & 0xFFFFFFu) == 0x%xu) ? 1 : 0;' % (lo & 0xFFFFFF))
        elif v == 0x11: c.append('clip = 0x%xu;' % (lo & 0xFFFFFF))
        elif v == 0x12: c.append('vi[1] = ((clip & 0x%xu) != 0) ? 1 : 0;' % (lo & 0xFFFFFF))
        elif v == 0x13: c.append('vi[1] = ((clip | 0x%xu) == 0xFFFFFFu) ? 1 : 0;' % (lo & 0xFFFFFF))
        elif v == 0x18: setvi(viT, '((mac & 0xFFFF) == (uint32_t)(uint16_t)vi[%d]) ? 1 : 0' % viS)
        elif v == 0x1A: setvi(viT, '(int32_t)(mac & (uint32_t)(uint16_t)vi[%d])' % viS)
        elif v == 0x1B: setvi(viT, '(int32_t)(mac | (uint32_t)(uint16_t)vi[%d])' % viS)
        elif v == 0x1C: setvi(viT, '(int32_t)(clip & 0x0FFFu)')
        elif v == 0x20: c.append('br_ = true; tgt_ = 0x%x;' % branch_target(pc, lo))
        elif v == 0x21:
            setvi(viT, '%d' % (((pc + 16) & MASK) // 8))
            c.append('br_ = true; tgt_ = 0x%x;' % branch_target(pc, lo))
        elif v in (0x24, 0x25):
            c.append('{ const uint32_t t_ = ((uint32_t)(uint16_t)%s * 8u) & 0x%XFu;' % (brvi(viS), MASK >> 4))
            if v == 0x25 and viT:
                c.append('  vi[%d] = %d;' % (viT, ((pc + 16) & MASK) // 8))
            c.append('  br_ = true; tgt_ = t_; }')
        elif v in (0x28, 0x29):
            cmp = '==' if v == 0x28 else '!='
            c.append('br_ = ((int16_t)%s %s (int16_t)%s); tgt_ = 0x%x;' % (brvi(viS), cmp, brvi(viT), branch_target(pc, lo)))
        elif v in (0x2C, 0x2D, 0x2E, 0x2F):
            cmp = {0x2C: '< 0', 0x2D: '> 0', 0x2E: '<= 0', 0x2F: '>= 0'}[v]
            c.append('br_ = ((int16_t)%s %s); tgt_ = 0x%x;' % (brvi(viS), cmp, branch_target(pc, lo)))
        else:
            unsupported.append('%04x lower op %02x %08x' % (pc, v, lo))
        return c
    if k == 'sp1':
        if v == 0x30: setvi(viD, '(int16_t)(vi[%d] + vi[%d])' % (viS, viT))
        elif v == 0x31: setvi(viD, '(int16_t)(vi[%d] - vi[%d])' % (viS, viT))
        elif v == 0x32:
            imm5 = (lo >> 6) & 0x1F
            if imm5 & 0x10: imm5 -= 32
            setvi(viT, '(int16_t)(vi[%d] + %d)' % (viS, imm5))
        elif v == 0x34: setvi(viD, 'vi[%d] & vi[%d]' % (viS, viT))
        elif v == 0x35: setvi(viD, 'vi[%d] | vi[%d]' % (viS, viT))
        else: unsupported.append('%04x lower sp1 %02x %08x' % (pc, v, lo))
        return c
    # sp2
    fsf, ftf = (lo >> 21) & 3, (lo >> 23) & 3
    if v == 0x30: setvi_ = setvf(vfT, [f(vfS) + '[%d]' % cc for cc in range(4)])
    elif v == 0x31: setvf(vfT, [f(vfS) + '[%d]' % ((cc + 1) & 3) for cc in range(4)])
    elif v == 0x34:
        loadq(vfT, '(((uint32_t)(uint16_t)vi[%%d] * 16u) & %s)' % DMASK % viS)
        if viS: c.append('vi[%d] = (int16_t)(vi[%d] + 1);' % (viS, viS))
    elif v == 0x35:
        storeq(vfS, '(((uint32_t)(uint16_t)vi[%%d] * 16u) & %s)' % DMASK % viT)
        if viT: c.append('vi[%d] = (int16_t)(vi[%d] + 1);' % (viT, viT))
    elif v == 0x36:
        if viS: c.append('vi[%d] = (int16_t)(vi[%d] - 1);' % (viS, viS))
        loadq(vfT, '(((uint32_t)(uint16_t)vi[%%d] * 16u) & %s)' % DMASK % viS)
    elif v == 0x37:
        if viT: c.append('vi[%d] = (int16_t)(vi[%d] - 1);' % (viT, viT))
        storeq(vfS, '(((uint32_t)(uint16_t)vi[%%d] * 16u) & %s)' % DMASK % viT)
    elif v == 0x38: c.append('q = DIVQ(N(%s[%d]), N(%s[%d]));' % (f(vfS), fsf, f(vfT), ftf))
    elif v == 0x39: c.append('q = std::sqrt(std::fabs(N(%s[%d])));' % (f(vfT), ftf))
    elif v == 0x3A: c.append('q = RSQRTQ(N(%s[%d]), N(%s[%d]));' % (f(vfS), fsf, f(vfT), ftf))
    elif v == 0x3B: pass
    elif v == 0x3C:
        if viT: c.append('{ const uint32_t b_ = (uint32_t)I(%s[%d]); vi[%d] = (int32_t)(int16_t)(b_ & 0xFFFF); }' % (f(vfS), fsf, viT))
    elif v == 0x3D:
        c.append('{ const int32_t iv_ = (int32_t)(int16_t)(vi[%d] & 0xFFFF); float fv_; std::memcpy(&fv_, &iv_, 4);' % viS)
        if vfT and not suppress_vf:
            c.append('  %s = %s;' % (f(vfT), 'SPL(fv_)' if len(L) == 4 else 'SEL<%d>(%s, SPL(fv_))' % (dest, f(vfT))))
        c.append('}')
    elif v == 0x3E:
        if viT: c.append(('{ uint32_t w_; std::memcpy(&w_, mem + (((uint32_t)(uint16_t)vi[%d] * 16u) & ' + DMASK + ') + %d, 4); vi[%d] = (int32_t)(int16_t)(w_ & 0xFFFF); }') % (viS, comp_sel() * 4, viT))
    elif v == 0x3F:
        c.append(('{ const uint32_t a_ = ((uint32_t)(uint16_t)vi[%d] * 16u) & ' + DMASK + '; const uint32_t w_ = (uint16_t)(vi[%d] & 0xFFFF);') % (viS, viT))
        for comp in L: c.append('  std::memcpy(mem + a_ + %d, &w_, 4);' % (comp * 4))
        c.append('}')
    elif v == 0x64:
        setvf(vfT, ['p'] * 4)
    elif v == 0x68: setvi(viT, '(int32_t)(top & 0x3FFu)')
    elif v == 0x69: setvi(viT, '(int32_t)(itop & 0x3FFu)')
    elif v == 0x6C: c.append('ctx.xgkick((uint32_t)(uint16_t)vi[%d]);' % viS)
    elif v == 0x70: c.append('p = SQ3(%s);' % f(vfS))
    elif v == 0x71: c.append('{ const float s_ = SQ3(%s); p = s_ != 0.0f ? 1.0f / s_ : s_; }' % f(vfS))
    elif v == 0x72: c.append('p = std::sqrt(SQ3(%s));' % f(vfS))
    elif v == 0x73: c.append('{ const float l_ = std::sqrt(SQ3(%s)); p = l_ != 0.0f ? 1.0f / l_ : l_; }' % f(vfS))
    elif v == 0x74: c.append('{ const float x_ = N(%s[0]), y_ = N(%s[1]); p = x_ != 0.0f ? EATANF(y_ / x_) : 0.0f; }' % (f(vfS), f(vfS)))
    elif v == 0x75: c.append('{ const float x_ = N(%s[0]), z_ = N(%s[2]); p = x_ != 0.0f ? EATANF(z_ / x_) : 0.0f; }' % (f(vfS), f(vfS)))
    elif v == 0x76: c.append('p = N(%s[0]) + N(%s[1]) + N(%s[2]) + N(%s[3]);' % ((f(vfS),) * 4))
    elif v == 0x78: c.append('{ const float v_ = N(%s[%d]); p = v_ >= 0.0f ? std::sqrt(v_) : v_; }' % (f(vfS), fsf))
    elif v == 0x79: c.append('{ float r_ = N(%s[%d]); if (r_ >= 0.0f) { r_ = std::sqrt(r_); if (r_ != 0.0f) r_ = 1.0f / r_; } p = r_; }' % (f(vfS), fsf))
    elif v == 0x7A: c.append('{ const float v_ = N(%s[%d]); p = v_ != 0.0f ? 1.0f / v_ : v_; }' % (f(vfS), fsf))
    elif v == 0x7C: c.append('p = ESINF(N(%s[%d]));' % (f(vfS), fsf))
    elif v == 0x7D: c.append('p = EATANF(N(%s[%d]));' % (f(vfS), fsf))
    elif v == 0x7E: c.append('p = EEXPF(N(%s[%d]));' % (f(vfS), fsf))
    elif v == 0x7B: pass
    else:
        unsupported.append('%04x lower sp2 %02x %08x' % (pc, v, lo))
    return c

# lower reads of a VF register the upper writes in the same pair: lower must see the old value
def lower_vf_reads(lo):
    k, v = lower_kind(lo)
    vfS = FS(lo)
    if k == 'op' and v == 0x01: return {vfS}
    if k == 'sp2':
        if v in (0x30, 0x31, 0x35, 0x37, 0x38, 0x3A, 0x3C, 0x70, 0x71, 0x72, 0x73, 0x76, 0x77, 0x78, 0x7A, 0x42, 0x43): return {vfS, FT(lo)} if v in (0x38, 0x3A) else {vfS}
        if v == 0x39: return {FT(lo)}
    return set()
def lower_vf_write(lo):
    k, v = lower_kind(lo)
    if k == 'op' and v == 0x00: return FT(lo)
    if k == 'sp2' and v in (0x30, 0x31, 0x34, 0x36, 0x3D, 0x40, 0x41, 0x64): return FT(lo)
    return 0
def upper_vf_write(up):
    op = up & 0x3F
    if DEST(up) == 0: return 0
    if op <= 0x2F: return FD(up)
    sp = (up & 3) | ((up >> 4) & 0x7C)
    if 0x10 <= sp <= 0x17 or sp == 0x1D: return FT(up)
    return 0

has_fmac_reader = any(lower_kind(pair(p)[0]) in [('op', 0x18), ('op', 0x1A), ('op', 0x1B)] for p in reach_sorted)

E('// Generated by console/tools/vu1gen.py from VU1 code image %s - do not edit.' % HASH)
E('// included by ps2_vu1_core.cpp after vu1_compiled_common.h')
E('namespace %s_%s {' % ('vu0c' if VU0 else 'vu1c', HASH))
E('using namespace vu1c2;')
E('bool run(VuCompiledCtx &ctx, uint32_t startPc)')
E('{')
E('    VU1State &st = *ctx.state;')
# Registers live in locals (copied back on every exit by wb_): stores to VU memory cannot alias them, so the
# compiler keeps them in host registers instead of reloading after every memory write.
E('    const FpMode_ fpm_; (void)fpm_; // round toward zero, denormals flushed: what the VU does')
E('    const v4f V0 = {0.0f, 0.0f, 0.0f, 1.0f}; (void)V0;')
E('    ' + ' '.join('v4f V%d = LD4(st.vf[%d]);' % (r, r) for r in range(1, 32)))
E('    v4f acc = NV(LD4(st.acc));')
E('    constexpr int32_t vi[1] = {0}; (void)vi;')
E('    ' + ' '.join('int32_t VI%d = st.vi[%d];' % (r, r) for r in range(1, 16)))
E('    float q = N(st.q); float p = st.p; float ii = N(st.i); uint32_t clip = st.clip; uint32_t mac = st.mac; bool ret_ = false;')
E('    const uint32_t top = st.top, itop = st.itop;')
E('    uint8_t *const mem = ctx.mem;')
E('    bool br_ = false; uint32_t tgt_ = 0; int32_t oldvi_ = 0; uint32_t commitClip_ = 0; uint64_t pairs_ = 0; constexpr uint64_t BUDGET_ = 262144u; bool b2_ = false; uint32_t t2_ = 0; (void)t2_;')
E('    (void)oldvi_; (void)commitClip_; (void)top; (void)itop; (void)p; (void)q; (void)ii; (void)mac;')
E('    uint32_t pc_ = startPc & 0x%Xu;' % MASK)
E('dispatch:')
E('    switch (pc_)')
E('    {')
# Only real entry points are dispatch targets (program starts, MSCNT resume points, BAL/JALR return
# addresses for JR). Every case label is a merge point the optimizer must respect; anything else that a JR
# reaches falls back to the interpreter through default.
_dispatch = reach_sorted if VU0 else sorted((set(e & MASK for e in ENTRIES) | bal_returns) & set(reach_sorted))  # VCALLMS can start anywhere
for pc in _dispatch:
    E('    case 0x%x: goto L_%04x;' % (pc, pc))
E('    default: ctx.pairs += pairs_; ctx.failPc = pc_; return false;')
E('    }')
prev_vi_write = {}
for idx, pc in enumerate(reach_sorted):
    lo, up = pair(pc)
    ibit = (up >> 31) & 1
    ebit = (up >> 30) & 1
    E('L_%04x: // %08x %08x' % (pc, up, lo))
    E('    ++pairs_;')
    CUR = CLEAN[pc] or set()
    temp = 't_'
    upw = upper_vf_write(up)
    need_flags = pc in mac_sources
    ucode, ucommit = emit_upper(pc, up, temp, need_flags)
    prevpc = (pc - 8) & MASK
    old_vi = 0
    if not ibit and branch_reads(lo) and prevpc in reach:
        plo, pup = pair(prevpc)
        if not (pup >> 31) & 1:
            w, delays = lower_vi_write(plo)
            if w and delays and w in branch_reads(lo):
                old_vi = w
    delay_branch = (not ibit and idx > 0 and prevpc in reach and is_branch(lo)
                    and not (pair(prevpc)[1] >> 31) & 1 and is_branch(pair(prevpc)[0]))
    E('    {')
    # branch-VI quirk: the NEXT pair is a branch reading a VI this pair's lower writes (IALU-like): save the old value
    _nxt = (pc + 8) & MASK
    if not ibit and _nxt in reach:
        _nlo, _nup = pair(_nxt)
        if not (_nup >> 31) & 1 and branch_reads(_nlo):
            _w, _d = lower_vi_write(lo)
            if _w and _d and _w in branch_reads(_nlo):
                E('        oldvi_ = vi[%d];' % _w)
    if ucode:
        for l in ucode:
            E('        ' + l)
    if ibit:
        for l in ucommit:
            E('        ' + l)
        fv = struct.unpack('<f', struct.pack('<I', lo))[0]
        E('        { const uint32_t ib_ = 0x%08xu; std::memcpy(&ii, &ib_, 4); ii = N(ii); }' % lo)
    else:
        suppress = upw != 0 and lower_vf_write(lo) == upw
        lcode = emit_lower(pc, lo, suppress, old_vi)
        if delay_branch:
            # branch in the delay slot of a branch: evaluate into b2_/t2_ (see resolution below)
            lcode = [l.replace('br_ =', 'b2_ =').replace('tgt_ =', 't2_ =') for l in lcode]
        for l in lcode:
            E('        ' + l)
        for l in ucommit:
            E('        ' + l)
    E('    }')
    # record old value for the branch quirk of the NEXT pair
    nxt = (pc + 8) & MASK
    if nxt in reach:
        nlo, nup = pair(nxt)
        if not (nup >> 31) & 1 and branch_reads(nlo) and not ibit:
            w, delays = lower_vi_write(lo)
            if w and delays and w in branch_reads(nlo):
                # oldvi_ must hold the value BEFORE this pair: re-emit by saving at pair start
                pass
    # delay-slot resolution: if previous pair was a branch / had E bit, act after this pair
    if prevpc in reach and idx > 0:
        plo, pup = pair(prevpc)
        if not (pup >> 31) & 1 and is_branch(plo):
            k, v = lower_kind(plo)
            name = BRANCH_OPS[v]
            # interpreter: a taken branch in the delay slot replaces the pending one and lands one pair later
            pre = '    if (br_) { br_ = false; if (!b2_) { ' if delay_branch else '    if (br_) { br_ = false; '
            post = ' } br_ = true; tgt_ = t2_; b2_ = false; } else { br_ = b2_; tgt_ = t2_; b2_ = false; }' if delay_branch else ' }'
            if name in ('jr', 'jalr'):
                E(pre + 'pc_ = tgt_; if (pairs_ > BUDGET_) { ctx.pairs += pairs_; ctx.failPc = pc_; return false; } goto dispatch;' + post)
            else:
                _bt = branch_target(prevpc, plo)
                E(pre + 'if (pairs_ > BUDGET_) { ctx.pairs += pairs_; ctx.failPc = 0x%04x; return false; } goto L_%04x;' % (_bt, _bt) + post)
                if name in ('b', 'bal'):
                    E('    // unconditional: never falls through')
        if (pup >> 30) & 1:
            E('    ctx.state->pc = 0x%x; ctx.pairs += pairs_; return true; // E bit in previous pair' % ((pc + 8) & MASK))
    if ebit and nxt not in reach:
        E('    ctx.pairs += pairs_; return true;')
    # fallthrough into a pair that is not reachable (should not happen)
    if nxt not in reach and not ebit:
        k, v = lower_kind(lo)
        if not (prevpc in reach and is_branch(pair(prevpc)[0]) and not (pair(prevpc)[1] >> 31) & 1):
            E('    ctx.pairs += pairs_; ctx.failPc = 0x%x; return false;' % nxt)
        else:
            E('    ctx.pairs += pairs_; ctx.failPc = 0x%x; return false;' % nxt)
E('exit_:')
E('    ' + ' '.join('ST4(st.vf[%d], V%d);' % (r, r) for r in range(1, 32)))
E('    ' + ' '.join('st.vi[%d] = VI%d;' % (r, r) for r in range(1, 16)))
E('    st.vf[0][0] = st.vf[0][1] = st.vf[0][2] = 0.0f; st.vf[0][3] = 1.0f; st.vi[0] = 0;')
E('    ST4(st.acc, acc); st.q = q; st.p = p; st.i = ii; st.clip = clip; st.mac = mac;')
E('    return ret_;')
E('}')
E('} // namespace')
import re as _r
_t = '\n'.join(out) + '\n'
_h, _b = _t.split('dispatch:', 1)
_b = _r.sub(r'\bvi\[([1-9]\d*)\]', r'VI\1', _b).replace('st.VI', 'st.vi@')
_b = _r.sub(r'st\.vi@(\d+)', r'st.vi[\1]', _b).replace('vi[0]', '0').replace('st.0', 'st.vi[0]')
_b = _r.sub(r'return (true|false);', r'{ ret_ = \1; goto exit_; }', _b)
open(OUT, 'w').write(_h + 'dispatch:' + _b)

print('reachable pairs:', len(reach_sorted), 'jr sites:', len(jr_sites), 'bal returns:', len(bal_returns))
print('unsupported:', len(unsupported))
for u in unsupported[:40]: print('  ', u)
print('mac sources:', sorted('%04x' % x for x in mac_sources), 'unresolved readers:', ['%04x' % x for x in mac_unresolved])
print('timing warnings:', len(warnings))
for w in warnings[:60]: print('  ', w)
