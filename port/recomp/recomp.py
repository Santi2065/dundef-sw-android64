"""Static recompiler: the game's 32-bit ARM library (ARMv5TE, Thumb-1) to C++.

    python3 recomp.py libDunDef-Android.so OUTDIR [--jobs N]

Each guest function becomes a C++ function taking r0-r3, sp and lr and returning r0:r1, which is
exactly what crosses an AAPCS call boundary in this library (GCC 4.x, no interprocedural register
allocation). Registers are C locals, flags are four 0/1 locals, memory is the identity-mapped
guest arena. Calls go through rc::T (direct calls) or rc::call_addr (calls through the GOT and
function pointers), so a function the loader finds patched at run time can be left to the JIT.
The libgcc soft-float and division helpers become native operations at their call sites.

Anything the translator does not understand is skipped and keeps running in the JIT.
The output is generated on the user's machine from their own copy: it is never distributed."""
import argparse
import bisect
import os
import struct
import sys
from collections import Counter, defaultdict

# ---------------------------------------------------------------- ELF
class Elf:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        if d[:4] != b"\x7fELF" or d[4] != 1:
            sys.exit("not a 32-bit ELF")
        (self.phoff, self.shoff) = struct.unpack_from("<II", d, 0x1c)
        phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from("<HHHHH", d, 0x2a)
        self.segments = []
        for i in range(phnum):
            p_type, off, vaddr, _pa, filesz, memsz, flags, _al = struct.unpack_from("<8I", d, self.phoff + i * phentsize)
            if p_type == 1:  # PT_LOAD
                self.segments.append((vaddr, off, filesz, flags))
            if p_type == 2:  # PT_DYNAMIC
                self.dynamic = (vaddr, filesz)
        self.exec_ranges = [(v, v + n) for v, o, n, f in self.segments if f & 1]
        self.text = (0, 0)
        shstr = struct.unpack_from("<IIIIII", d, self.shoff + shstrndx * shentsize)[4]
        for k in range(shnum):
            name, _t, _f, addr, _o, size = struct.unpack_from("<IIIIII", d, self.shoff + k * shentsize)
            if d[shstr + name:shstr + name + 6] == b".text\0":
                self.text = (addr, addr + size)
        self.read_dynamic()

    def off(self, vaddr):
        for v, o, n, _f in self.segments:
            if v <= vaddr < v + n:
                return o + vaddr - v
        raise KeyError(hex(vaddr))

    def u16(self, a):
        return struct.unpack_from("<H", self.data, self.off(a))[0]

    def u32(self, a):
        return struct.unpack_from("<I", self.data, self.off(a))[0]

    def is_code(self, a):
        return any(lo <= a < hi for lo, hi in self.exec_ranges)

    def read_dynamic(self):
        tags = {}
        v, n = self.dynamic
        for i in range(0, n, 8):
            t, val = struct.unpack_from("<iI", self.data, self.off(v) + i)
            if t == 0:
                break
            tags[t] = val
        symtab, strtab, hashtab = tags[6], tags[5], tags[4]
        nsyms = self.u32(hashtab + 4)  # DT_HASH nchain = number of symbols
        self.symbols = []
        defined = {}  # symbol index -> value, for defined functions
        for i in range(1, nsyms):
            name, value, size, info, _other, shndx = struct.unpack_from("<IIIBBH", self.data, self.off(symtab + 16 * i))
            if info & 0xf != 2 or shndx == 0:  # defined STT_FUNC
                continue
            defined[i] = value
            o = self.off(strtab + name)
            self.symbols.append((value, size, self.data[o:self.data.index(b"\0", o)].decode()))
        # GOT slots whose run-time value is known: functions of this library
        self.slot_targets = {}
        self.slot_imports = {}  # GOT slot -> name of the import the loader puts there
        for start, size in ((tags.get(17), tags.get(18)), (tags.get(23), tags.get(2))):
            if not start:
                continue
            for k in range(0, size, 8):
                off, info = struct.unpack_from("<II", self.data, self.off(start) + k)
                kind, sym = info & 0xff, info >> 8
                if kind in (21, 22) and sym in defined:  # GLOB_DAT, JUMP_SLOT
                    self.slot_targets[off] = defined[sym]
                elif kind in (21, 22):
                    o = self.off(strtab + self.u32(symtab + 16 * sym))
                    self.slot_imports[off] = self.data[o:self.data.index(b"\0", o)].decode()
                elif kind == 2 and sym in defined:  # ABS32: symbol + addend in place
                    self.slot_targets[off] = (defined[sym] + self.u32(off)) & 0xffffffff
                elif kind == 23:  # RELATIVE: base + the value in place
                    self.slot_targets[off] = self.u32(off)


def sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


# ---------------------------------------------------------------- helpers become native code
# libgcc entry points the game calls; the runtime header defines each H_<name> as an inline
# operation on the register locals (see recomp_rt.h)
HELPERS = {
    "__aeabi_fadd", "__aeabi_fsub", "__aeabi_frsub", "__aeabi_fmul", "__aeabi_fdiv",
    "__aeabi_fcmpeq", "__aeabi_fcmplt", "__aeabi_fcmple", "__aeabi_fcmpge", "__aeabi_fcmpgt",
    "__aeabi_fcmpun", "__aeabi_cfcmpeq", "__aeabi_cfcmple", "__aeabi_cfrcmple",
    "__aeabi_f2iz", "__aeabi_f2uiz", "__aeabi_f2d", "__aeabi_i2f", "__aeabi_ui2f",
    "__aeabi_l2f", "__aeabi_ul2f",
    "__aeabi_dadd", "__aeabi_dsub", "__aeabi_drsub", "__aeabi_dmul", "__aeabi_ddiv",
    "__aeabi_dcmpeq", "__aeabi_dcmplt", "__aeabi_dcmple", "__aeabi_dcmpge", "__aeabi_dcmpgt",
    "__aeabi_cdcmpeq", "__aeabi_cdcmple", "__aeabi_cdrcmple",
    "__aeabi_d2iz", "__aeabi_d2uiz", "__aeabi_d2f", "__aeabi_i2d", "__aeabi_ui2d",
    "__aeabi_l2d", "__aeabi_ul2d",
    "__aeabi_idiv", "__aeabi_uidiv", "__aeabi_idivmod", "__aeabi_uidivmod",
    "__aeabi_ldivmod", "__aeabi_uldivmod", "__aeabi_lmul", "__aeabi_ulcmp",
    "__aeabi_idiv0", "__aeabi_ldiv0", "__muldi3", "__divdi3", "__udivdi3",
    "__cmpsf2", "__lesf2", "__gtsf2", "__cmpdf2", "__ledf2", "__gtdf2",
    "__gnu_ldivmod_helper", "__gnu_uldivmod_helper",
}
# aliases at the same address resolve to the __aeabi name
ALIASES = {"__divsi3": "__aeabi_idiv", "__udivsi3": "__aeabi_uidiv", "__addsf3": "__aeabi_fadd",
           "__subsf3": "__aeabi_fsub", "__mulsf3": "__aeabi_fmul", "__divsf3": "__aeabi_fdiv",
           "__adddf3": "__aeabi_dadd", "__subdf3": "__aeabi_dsub", "__muldf3": "__aeabi_dmul",
           "__divdf3": "__aeabi_ddiv", "__fixsfsi": "__aeabi_f2iz", "__fixunssfsi": "__aeabi_f2uiz",
           "__fixdfsi": "__aeabi_d2iz", "__fixunsdfsi": "__aeabi_d2uiz", "__extendsfdf2": "__aeabi_f2d",
           "__truncdfsf2": "__aeabi_d2f", "__floatsisf": "__aeabi_i2f", "__floatunsisf": "__aeabi_ui2f",
           "__floatsidf": "__aeabi_i2d", "__floatunsidf": "__aeabi_ui2d", "__floatdisf": "__aeabi_l2f",
           "__floatundisf": "__aeabi_ul2f", "__floatdidf": "__aeabi_l2d", "__floatundidf": "__aeabi_ul2d",
           "__div0": "__aeabi_idiv0", "__eqsf2": "__cmpsf2", "__nesf2": "__cmpsf2", "__ltsf2": "__lesf2",
           "__gesf2": "__gtsf2", "__eqdf2": "__cmpdf2", "__nedf2": "__cmpdf2", "__ltdf2": "__ledf2",
           "__gedf2": "__gtdf2"}


# libc imports run in place, when the GOT slot holds the loader's thunk for them (RC_IMPORTS in
# recomp_rt.h): most of the game's calls into the loader
INLINE_IMPORTS = {"memcpy", "memmove", "memset", "memcmp", "malloc", "free", "sqrtf", "fmodf"}


class Unsupported(Exception):
    pass


# ---------------------------------------------------------------- Thumb-1 translation
REG = ["r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc"]
COND = ["Z", "!Z", "C", "!C", "N", "!N", "V", "!V", "(C && !Z)", "(!C || Z)", "(N == V)", "(N != V)",
        "(!Z && N == V)", "(Z || N != V)"]


class Program:
    def __init__(self, elf):
        self.elf = elf
        self.entries = {}  # address (Thumb bit included) -> name
        self.sizes = {}  # address -> symbol size (0 for functions found as call targets)
        self.helpers = {}  # address -> helper name
        for value, size, name in elf.symbols:
            if not elf.is_code(value & ~1):
                continue
            canon = ALIASES.get(name, name)
            if canon in HELPERS:
                self.helpers[value] = canon
            self.entries.setdefault(value, name)
            self.sizes[value] = max(self.sizes.get(value, 0), size)
        self.index = {}  # entry -> function index in the output tables
        self.stats = Counter()
        # Thumb functions only reached through pointers stored in data (vtables, native function
        # tables): RELATIVE relocations pointing into .text with the Thumb bit. They are looked up
        # by address but their entries are never patched, in case one is not really a function.
        self.pointer_only = set()
        lo, hi = elf.text
        for v in elf.slot_targets.values():
            if v & 1 and lo <= v < hi and v not in self.entries:
                self.entries[v] = f"ptr_{v:x}"
                self.pointer_only.add(v)

    def next_entry(self, a):
        if getattr(self, "_sorted", None) is None or len(self._sorted) != len(self.entries):
            self._sorted = sorted({e & ~1 for e in self.entries})
        k = bisect.bisect_right(self._sorted, a)
        return self._sorted[k] if k < len(self._sorted) else a + 0x10000

    def fn_name(self, entry):
        return f"F_{entry:08x}"


class Thumb:
    """Translates one Thumb function by recursive descent from its entry."""
    MAX_INSNS = 60000

    def __init__(self, prog, entry):
        self.p, self.elf, self.entry = prog, prog.elf, entry & ~1
        self.end = self.entry + prog.sizes.get(entry, 0)  # bl inside [entry, end) is a far jump
        self.far = set()  # bl targets that are this function's own code (static functions have no size)
        # switch targets must lie in [entry, table_end): the symbol, or up to the next known entry
        self.table_end = self.end if self.end > self.entry else prog.next_entry(self.entry)
        self.code = {}  # address -> (size, [C lines], fallthrough)
        self.succ = {}  # address -> branch targets inside this function
        self.tables = {}  # address of a mov pc/bx -> (register, switch targets)
        self.got_calls = {}  # address of a blx -> helper or function of the library it calls through the GOT
        self.skip = {}  # address of a push -> registers it need not store (see plan_frame)
        self.from_lr = {}  # address of a load -> registers that get lr_in instead of a saved lr
        self.states = {}
        self.labels = set()
        self.calls = set()  # Thumb entries this function calls directly
        self.checksum_ranges = []  # (address, length) of every byte the translation depends on
        self.lits = set()  # halfwords of the literal words this function loads (data, not code)
        self.data = set()  # literal halfwords that decoding ran into right after a call

    def read16(self, a):
        if not self.elf.is_code(a):
            raise Unsupported(f"leaves code at {a:#x}")
        return self.elf.u16(a)

    def lit(self, a):
        self.checksum_ranges.append((a, 4))
        self.lits.update((a, a + 2))
        return self.elf.u32(a)

    def B(self, a):
        return f"B+0x{a:x}u"

    def r(self, n, a):
        return f"({self.B(a + 4)})" if n == 15 else REG[n]

    def code_pointers(self):
        """Thumb addresses this function computes PC-relative (callbacks it registers or passes)."""
        lo, hi = self.elf.text
        out = set()
        for st in self.states.values():
            for v in st[:16]:
                if v and v[0] == "B" and v[1] & 1 and lo <= v[1] < hi:
                    out.add(v[1])
        return out

    def redecode(self):
        self.code.clear()
        self.labels.clear()
        self.calls.clear()
        self.checksum_ranges.clear()
        self.succ.clear()
        self.lits.clear()
        self.decode()

    def far_jump(self, t):
        """bl to t is GCC's far jump: t is this function's own code, not another function."""
        return t != self.entry and (t | 1) not in self.p.entries and (self.entry < t < self.end or t in self.far)

    def jumps_back(self, t):
        """t starts one of this function's out-of-line blocks: no prologue, and within a few
        instructions it jumps (b or a far-jump bl) back into the code decoded so far."""
        a = t
        if self.elf.u16(a) & 0xff00 == 0xb500:  # push {..., lr}: a function
            return False
        for _ in range(48):
            if not self.elf.is_code(a):
                return False
            i = self.elf.u16(a)
            if i >> 11 == 0x1e and self.elf.u16(a + 2) >> 11 == 0x1f:
                d = a + 4 + (sext(i & 0x7ff, 11) << 12) + ((self.elf.u16(a + 2) & 0x7ff) << 1)
                if d in self.code and d != self.entry:
                    return True
                a += 4
                continue
            if i >> 11 == 0x1c:  # b
                return a + 4 + sext(i & 0x7ff, 11) * 2 in self.code
            if i & 0xff00 == 0xbd00 or i & 0xff80 == 0x4700 or i >> 8 == 0xbe:  # pop pc, bx, bkpt
                return False
            a += 2
        return False

    def find_far_jumps(self):
        # a static function has no symbol size: a bl into code already decoded as part of it, or
        # into an out-of-line block of it (GCC moves cold code past the end and far-jumps to it)
        while self.end == self.entry:
            far = set()
            for a, (size, _l, _f) in self.code.items():
                if size == 4 and self.elf.u16(a + 2) >> 11 == 0x1f:
                    i, lo = self.elf.u16(a), self.elf.u16(a + 2)
                    t = a + 4 + (sext(i & 0x7ff, 11) << 12) + ((lo & 0x7ff) << 1)
                    if t == self.entry or (t | 1) in self.p.entries or self.far_jump(t):
                        continue
                    if t in self.code or t > self.entry and self.jumps_back(t):
                        far.add(t)
            if not far:
                return
            self.far |= far
            self.redecode()

    def run(self):
        self.tables, self.got_calls, self.skip, self.from_lr, self.const_off = {}, {}, {}, {}, set()
        self.decode()
        self.find_far_jumps()
        while self.find_tables():
            self.redecode()
            self.find_far_jumps()
        # calls through GOT slots that hold a libgcc helper (it becomes inline code), one of the
        # library's functions (called directly) or a libc import (run in place), when the slot
        # still holds it at run time
        for a, st in self.states.items():
            i = self.elf.u16(a)
            if i & 0xff87 != 0x4780:  # blx rm
                continue
            v = st[(i >> 3) & 15]
            if v and v[0] == "M":
                target = self.elf.slot_targets.get(v[1])
                if target in self.p.helpers or target in self.p.index:
                    self.got_calls[a] = target
                elif self.elf.slot_imports.get(v[1]) in INLINE_IMPORTS:
                    self.got_calls[a] = self.elf.slot_imports[v[1]]
        # register offsets that hold a small constant (GOT offsets, mostly) are added in 64 bits like
        # immediate ones: clang sees the same constant and folds it into the host load
        for a, st in self.states.items():
            if self.elf.u16(a) >> 12 == 5:
                v = st[(self.elf.u16(a) >> 6) & 7]
                if v and v[0] == "C" and v[1] < 1 << 24:
                    self.const_off.add(a)
        self.plan_frame()
        if self.got_calls or self.skip or self.const_off:
            self.redecode()
        # a switch-shaped jump the analysis could not resolve (target = loaded word + register):
        # leave the whole function to the JIT
        for a in self.code:
            i = self.elf.u16(a)
            if a in self.tables or i >> 10 != 0x11 or (i >> 8) & 3 not in (2, 3) or i & 0x80 and (i >> 8) & 3 == 3:
                continue
            if (i >> 8) & 3 == 2 and ((i >> 7) & 1) << 3 | (i & 7) != 15:
                continue
            m = ((i >> 6) & 1) << 3 | ((i >> 3) & 7)
            if m == 14:
                continue  # bx lr / mov pc, lr: a return
            prev = [self.elf.u16(a - k) for k in (2, 4, 6)]
            add_dest = prev[0] & 7 if prev[0] >> 9 == 0x0c else ((prev[0] >> 7) & 1) << 3 | (prev[0] & 7)
            if ((prev[0] >> 9 == 0x0c or prev[0] >> 8 == 0x44) and add_dest == m
                    and any(x >> 9 == 0x2c or x >> 11 == 0xd for x in prev[1:])):
                raise Unsupported("unresolved switch")
        return self

    def decode(self):
        # a call that never returns is followed by its literal pool, which can decode as valid
        # Thumb (a stray bl would become a bogus function): a literal reached right after a call
        # is data. Literals found later mean decoding again.
        for _ in range(6):
            self.decode_once()
            data = {x for a in self.after_call for x in (a, a + 2) if x in self.lits}
            if data <= self.data:
                return
            self.data |= data
            self.redecode_keep()
        raise Unsupported("literal pool loop")

    def redecode_keep(self):
        for c in (self.code, self.labels, self.calls, self.checksum_ranges, self.succ, self.lits):
            c.clear()

    def decode_once(self):
        self.after_call = set()  # addresses reached by falling through a call
        work = [self.entry]
        while work:
            a = work.pop()
            after_call = False
            near_call = 0  # straight-line instructions since a call, while it is still that call's
            while a not in self.code:
                if len(self.code) > self.MAX_INSNS:
                    raise Unsupported("too large")
                if after_call:
                    self.after_call.add(a)
                try:
                    if after_call and a in self.data:
                        raise Unsupported("literal pool")
                    size, lines, fall, targets = self.insn(a)
                    if after_call and size == 4 and a + 2 in self.data:
                        raise Unsupported("literal pool")
                except (Unsupported, KeyError) as ex:
                    # an encoding that is not an instruction a few words after a call is data too,
                    # when the first words happen to decode
                    if not after_call and not (near_call and (isinstance(ex, KeyError) or str(ex).startswith("insn"))):
                        raise
                    # data after a call that never returns (appErrorf…): the original would
                    # run into it too
                    self.p.stats["data after a call"] += 1
                    size, lines, fall, targets = 2, [f"rc::bkpt({self.B(a)});"], False, []
                # GCC pads with mov r8, r8 before a literal pool
                after_call = (any("lr = " in l for l in lines) or after_call and self.elf.u16(a) == 0x46c0) and fall
                near_call = 3 if after_call else near_call - 1 if near_call and fall else 0
                self.code[a] = (size, lines, fall)
                self.succ[a] = targets
                self.checksum_ranges.append((a, size))
                for t in targets:
                    self.labels.add(t)
                    work.append(t)
                if not fall:
                    break
                a += size

    # control flow helpers -----------------------------------------------------------------
    def is_entry(self, t):
        return (t | 1) in self.p.entries and t != self.entry

    def goto(self, t):
        return f"goto L_{t:x};"

    def tail(self, t):
        """Branch out of the function to another entry: a tail call."""
        return f"return {self.call_expr(t | 1, 'lr_in')};"

    def call_expr(self, target, lr):
        if target in self.p.index:
            return f"CALLF({self.p.index[target]}, {self.B(target)}, {lr})"
        return f"rc::call_addr({self.B(target)}, r0, r1, r2, r3, sp, {lr})"

    def call(self, target, ret):
        """bl/blx to a known address."""
        lr = self.B(ret | 1)
        if target in self.p.helpers:
            self.p.stats["inlined " + self.p.helpers[target]] += 1
            return [f"H_{self.p.helpers[target][2:]}", f"lr = {lr};"]
        self.calls.add(target)
        return [f"{{ u64 t_ = {self.call_expr(target, lr)}; r0 = (u32)t_; r1 = (u32)(t_ >> 32); }}",
                f"lr = {lr};"]

    def jump_reg(self, value):
        # bx/mov pc: a return or a tail call; a jump into this function's own body that the
        # translator did not resolve stops with a message instead of running on in the JIT
        hi = max(self.end, self.entry + 2)
        return [f"JUMPF({value}, 0x{self.entry:x}u, 0x{hi:x}u);"]

    # switch tables ------------------------------------------------------------------------
    # GCC's Thumb-1 PIC switch loads an offset from a table addressed off the GOT base and adds
    # the table address back: target = table + table[idx]. A small dataflow analysis over the
    # function finds the table and, from the cmp guarding the branch into it, its length.
    #   values: ("C", c) constant, ("B", t) library offset t, ("I", n, scale) index <= n times
    #   scale, ("BI", t, n) t + index*4, ("TL", t, n) a word loaded from table t, ("JT", t, n)
    #   a target computed from table t, ("S", o) the stack address entry sp + o, ("CS", n) the
    #   caller's rn (r4-r11), ("LR",) the return address this function was entered with, U a value read
    #   from a slot never stored on that path (garbage the program never uses: any value from
    #   another path wins over it); None = unknown.
    U = ("U",)

    @staticmethod
    def add_values(x, y):
        if x == Thumb.U or y == Thumb.U:
            return Thumb.U
        if not x or not y:
            return None
        k = {x[0], y[0]}
        if k == {"C"}:
            return ("C", (x[1] + y[1]) & 0xffffffff)
        if k == {"B", "C"}:
            return ("B", (x[1] + y[1]) & 0xffffffff)
        if k == {"S", "C"}:
            s, c = (x, y) if x[0] == "S" else (y, x)
            return ("S", s[1] + sext(c[1], 32))
        if k == {"B", "I"}:
            b, i = (x, y) if x[0] == "B" else (y, x)
            return ("BI", b[1], i[1]) if i[2] == 4 else None
        if k == {"B", "TL"}:
            b, t = (x, y) if x[0] == "B" else (y, x)
            return ("JT", t[1], t[2]) if b[1] == t[1] else None
        return None

    def transfer(self, a, st, edge_to=None):
        """Abstract effect of the instruction at a on state st, for the edge to edge_to.
        st: registers r0-r15, the last cmp (reg, imm), the sp offset from the entry (None when
        unknown) and the values stored in stack slots (GCC spills the GOT base in Thumb-1). A slot
        missing from the dict was never stored on that path; "?" marks a store to an unknown slot."""
        i = self.elf.u16(a)
        st = list(st)
        st[18] = dict(st[18])
        sp = st[17]

        def slot_set(off, v):
            if sp is not None:
                st[18][sp + off] = v
            else:
                st[18] = dict.fromkeys(st[18]) | {"?": True}

        def slot_get(off):
            if sp is None:
                return None
            return st[18].get(sp + off, None if "?" in st[18] else self.U)

        def stack_store(addr, v, word=True):  # through a register holding ("S", o)
            if addr and addr[0] == "S":
                st[18][addr[1] & ~3] = v if word and not addr[1] & 3 else None

        def stack_load(addr):
            if addr == self.U:
                return self.U
            if not addr or addr[0] != "S":
                return None
            return st[18].get(addr[1], None if "?" in st[18] else self.U)
        top5 = i >> 11
        rd, rs = i & 7, (i >> 3) & 7
        val = lambda n: ("B", a + 4) if n == 15 else st[n]
        if top5 < 3:
            n = (i >> 6) & 31
            v = st[rs]
            if v == self.U:
                st[rd] = v
            elif top5 == 0 and v and v[0] == "I":
                st[rd] = ("I", v[1], v[2] << n)
            elif top5 == 0 and v and v[0] == "C":
                st[rd] = ("C", (v[1] << n) & 0xffffffff)
            else:
                st[rd] = None
        elif top5 == 3:
            imm, sub, rn = (i >> 10) & 1, (i >> 9) & 1, (i >> 6) & 7
            b = ("C", rn) if imm else st[rn]
            st[rd] = None if sub else self.add_values(st[rs], b)
        elif top5 < 8:
            op, d, imm = top5 - 4, (i >> 8) & 7, i & 0xff
            if op == 0:
                st[d] = ("C", imm)
            elif op == 1:
                st[16] = (d, imm)
            elif op == 2:
                st[d] = self.add_values(st[d], ("C", imm))
            else:
                st[d] = None
        elif i >> 10 == 0x10:
            op = (i >> 6) & 15
            if op == 10 and st[rs] and st[rs][0] == "C":  # cmp rd, rs (constant bound)
                st[16] = (rd, st[rs][1])
            elif op not in (8, 10, 11):
                st[rd] = None
        elif i >> 10 == 0x11:
            op = (i >> 8) & 3
            m = ((i >> 6) & 1) << 3 | rs
            d = ((i >> 7) & 1) << 3 | rd
            if op == 0 and d != 15:
                old = val(d)
                st[d] = self.add_values(old, val(m)) if 13 not in (d, m) else None
                if m == 13 and d != 13:  # add rd, sp (GCC's form for offsets over 1020)
                    st[d] = self.add_values(old, ("S", sp)) if sp is not None else None
                if d == 13:  # add sp, rm: frames over 508 bytes, rm a constant from the pool
                    c = val(m)
                    st[17] = sp + sext(c[1], 32) if sp is not None and c and c[0] == "C" else None
            elif op == 1 and val(m) and val(m)[0] == "C":
                st[16] = (d, val(m)[1])
            elif op == 2 and d != 15:
                st[d] = val(m) if m != 13 else ("S", sp) if sp is not None else None
                if d == 13:  # mov sp, rm: back from a frame pointer
                    v = val(m)
                    st[17] = v[1] if v and v[0] == "S" else None
            elif op == 3 and i & 0x80:
                for n in (0, 1, 2, 3, 12, 14):
                    st[n] = None
        elif top5 == 9:
            st[(i >> 8) & 7] = ("C", self.lit(((a + 4) & ~3) + (i & 0xff) * 4))
        elif i >> 12 == 5:
            op = (i >> 9) & 7
            addr = self.add_values(st[rs], st[(i >> 6) & 7])
            if op == 4:  # ldr rd, [rb, ro]
                if addr and addr[0] == "BI":
                    st[rd] = ("TL", addr[1], addr[2])
                else:
                    st[rd] = ("M", addr[1]) if addr and addr[0] == "B" else stack_load(addr)
            elif op >= 3:
                st[rd] = None
            else:
                stack_store(addr, st[rd], op == 0)
        elif i >> 13 == 3:
            v, off, byte = st[rs], (i >> 6) & 31, (i >> 12) & 1
            addr = self.add_values(v, ("C", off if byte else off * 4))
            if (i >> 11) & 1:
                if v and v[0] == "BI" and not off and not byte:
                    st[rd] = ("TL", v[1], v[2])
                elif v and v[0] == "B" and not byte:
                    st[rd] = ("M", (v[1] + off * 4) & 0xffffffff)
                else:
                    st[rd] = None if byte else stack_load(addr)
            else:
                stack_store(addr, st[rd], not byte)
        elif i >> 12 == 8:
            if i & 0x800:
                st[rd] = None
            else:
                stack_store(self.add_values(st[rs], ("C", ((i >> 6) & 31) * 2)), None, False)
        elif i >> 12 == 9:  # sp-relative str/ldr
            d, off = (i >> 8) & 7, (i & 0xff) * 4
            if i & 0x800:
                st[d] = slot_get(off)
            else:
                slot_set(off, st[d])
        elif i >> 12 == 10:
            d, imm = (i >> 8) & 7, (i & 0xff) * 4
            if i & 0x800:  # add rd, sp, #imm
                st[d] = ("S", sp + imm) if sp is not None else None
            else:
                st[d] = ("B", ((a + 4) & ~3) + imm)
        elif i >> 8 == 0xb0:  # add/sub sp
            if sp is not None:
                st[17] = sp - (i & 0x7f) * 4 if i & 0x80 else sp + (i & 0x7f) * 4
        elif i & 0xf600 == 0xb400:  # push/pop
            regs = [n for n in range(8) if i >> n & 1] + ([14 if not i & 0x800 else 15] if i & 0x100 else [])
            if i & 0x800:
                for k, n in enumerate(regs):
                    if n < 8:
                        st[n] = slot_get(4 * k)
                if sp is not None:
                    st[17] = sp + 4 * len(regs)
            else:
                if sp is not None:
                    st[17] = sp - 4 * len(regs)
                    sp = st[17]
                for k, n in enumerate(regs):
                    slot_set(4 * k, st[n])
        elif i >> 12 == 12:
            base = st[(i >> 8) & 7]
            regs = [n for n in range(8) if i >> n & 1]
            for k, n in enumerate(regs):
                addr = self.add_values(base, ("C", 4 * k))
                if i & 0x800:
                    st[n] = stack_load(addr)
                else:
                    stack_store(addr, st[n])
            if (i >> 8) & 7 not in regs or not i & 0x800:
                st[(i >> 8) & 7] = self.add_values(base, ("C", 4 * len(regs)))
        elif i >> 12 == 13 and edge_to is not None and st[16]:
            cond = (i >> 8) & 15
            reg, n = st[16]
            t = a + 4 + sext(i & 0xff, 8) * 2
            taken = edge_to == t
            if (cond == 9 and taken) or (cond == 8 and not taken):  # ls taken / hi not taken
                st[reg] = ("I", n, 1)
            elif (cond == 3 and taken) or (cond == 2 and not taken):  # cc taken / cs not taken
                st[reg] = ("I", n - 1, 1) if n else None
        elif top5 == 0x1e:
            lo = self.elf.u16(a + 2)
            t = a + 4 + (sext(i & 0x7ff, 11) << 12) + ((lo & 0x7ff) << 1)
            for n in ((14,) if lo >> 11 == 0x1f and self.far_jump(t) else (0, 1, 2, 3, 12, 14)):
                st[n] = None
        return st

    def stack_reads(self, a, st):
        """Stack memory the instruction at a reads: [(entry-relative offset, or None when the
        dataflow lost sp, destination register, whole aligned word)]."""
        i, sp = self.elf.u16(a), st[17]
        rd, rs = i & 7, (i >> 3) & 7

        def via(addr, d, word):
            return [(addr[1], d, word)] if addr and addr[0] == "S" else []
        if i & 0xf600 == 0xb400 and i & 0x800:  # pop
            regs = [n for n in range(8) if i >> n & 1] + ([15] if i & 0x100 else [])
            return [(sp + 4 * k if sp is not None else None, n, True) for k, n in enumerate(regs)]
        if i >> 12 == 9 and i & 0x800:  # ldr rd, [sp, #imm]
            return [(sp + (i & 0xff) * 4 if sp is not None else None, (i >> 8) & 7, True)]
        if i >> 13 == 3 and i & 0x800:  # ldr/ldrb rd, [rs, #imm]
            byte, off = (i >> 12) & 1, (i >> 6) & 31
            return via(self.add_values(st[rs], ("C", off if byte else off * 4)), rd, not byte)
        if i >> 12 == 8 and i & 0x800:  # ldrh
            return via(self.add_values(st[rs], ("C", ((i >> 6) & 31) * 2)), rd, False)
        if i >> 12 == 5 and (i >> 9) & 7 >= 3:  # loads with a register offset
            return via(self.add_values(st[rs], st[(i >> 6) & 7]), rd, (i >> 9) & 7 == 4)
        if i >> 12 == 12 and i & 0x800:  # ldmia
            base = st[(i >> 8) & 7]
            return [x for k, n in enumerate(n for n in range(8) if i >> n & 1)
                    for x in via(self.add_values(base, ("C", 4 * k)), n, True)]
        return []

    def plan_frame(self):
        """Pushes that need not store: in a translation the caller's r4-r11 are dead locals, and
        the return address is lr_in. A saved lr is dropped only when the dataflow accounts for
        every stack read that could see it; those reads become lr_in."""
        cs, lr, lr_slots = {}, {}, set()
        for a in self.code:
            i, st = self.elf.u16(a), self.states.get(a)
            if i & 0xf600 != 0xb400 or i & 0x800 or not st or st[17] is None:
                continue
            regs = [n for n in range(8) if i >> n & 1] + ([14] if i & 0x100 else [])
            base = st[17] - 4 * len(regs)
            for k, n in enumerate(regs):
                if st[n] == ("LR",):
                    lr.setdefault(a, set()).add(n)
                    lr_slots.add(base + 4 * k)
                elif st[n] and st[n][0] == "CS":
                    cs.setdefault(a, set()).add(n)
        from_lr, ok = {}, True
        for a in self.code if lr_slots else ():
            st = self.states.get(a)
            if st is None:
                ok = False
                break
            for slot, n, word in self.stack_reads(a, st):
                if slot is None:
                    ok = False
                elif slot & ~3 in lr_slots:
                    if word and not slot & 3 and st[18].get(slot) == ("LR",):
                        from_lr.setdefault(a, set()).add(n)
                    else:
                        ok = False
        if lr_slots and not ok:
            self.p.stats["lr kept on the stack"] += 1
        self.skip = {a: cs.get(a, set()) | (lr.get(a, set()) if ok else set()) for a in cs.keys() | lr.keys()}
        self.from_lr = from_lr if ok else {}
        self.p.stats["stack stores dropped"] += sum(map(len, self.skip.values()))

    @staticmethod
    def merge_slots(x, y):
        # a slot stored on one path only was never stored on the other, where reading it would
        # read garbage: keep the value (GCC sometimes initializes a spill on one path only)
        taint = "?" in x or "?" in y
        out = {}
        for k in x.keys() | y.keys():
            if k in x and k in y:
                a, b = x[k], y[k]
                out[k] = a if a == b else b if a == Thumb.U else a if b == Thumb.U else None
            else:
                out[k] = None if taint else x.get(k, y.get(k))
        if taint:
            out["?"] = True
        return out

    def table_jump(self, a, m, st):
        """("JT", table, n) for a jump through rm, also when the index went through a spill:
        ldr rT, [..]; add rm, rT, rB (rB = the table); mov pc, rm, bounded by the last cmp."""
        v = st[m]
        if v and v[0] == "JT":
            return v
        add, ld, prev = self.elf.u16(a - 2), self.elf.u16(a - 4), self.states.get(a - 2)
        if not prev or not st[16] or a - 4 not in self.code:
            return None
        if add >> 9 == 0x0c and add & 7 == m:  # adds rd, rs, rn
            ops = [((add >> 3) & 7, prev[(add >> 3) & 7]), ((add >> 6) & 7, prev[(add >> 6) & 7])]
        elif add >> 8 == 0x44 and ((add >> 7) & 1) << 3 | (add & 7) == m and m < 13:  # add rd, rm
            n2 = ((add >> 6) & 1) << 3 | ((add >> 3) & 7)
            ops = [(m, prev[m]), (n2, prev[n2] if n2 < 13 else None)]
        else:
            return None
        base = [r for r, x in ops if x and x[0] == "B"]
        loaded = [r for r, x in ops if x is None or x == self.U]
        if len(base) != 1 or len(loaded) != 1:
            return None
        if not (ld >> 11 == 0x0d or ld >> 9 == 0x2c) or ld & 7 != loaded[0]:  # ldr rT, [rb, #k] / [rb, ro]
            return None
        return ("JT", prev[base[0]][1], st[16][1])

    def find_tables(self):
        """Dataflow over the decoded code; returns True if it found a new switch table."""
        regs = [None] * 4 + [("CS", n) for n in range(4, 12)] + [None, None, ("LR",), None]
        state = {self.entry: regs + [None, 0, {}]}
        work = [self.entry]
        visits = Counter()
        while work:
            a = work.pop()
            visits[a] += 1
            if visits[a] > 200:  # each value changes a few times at most (U, then known, then None)
                continue
            size, _lines, fall = self.code[a]
            succ = list(self.succ.get(a, []))
            if fall:
                succ.append(a + size)
            for t in succ:
                if t not in self.code:
                    continue
                out = self.transfer(a, state[a], t)
                old = state.get(t)
                if old is None:
                    new = out
                else:
                    new = [x if x == y else y if x == self.U else x if y == self.U else None
                           for x, y in zip(old[:18], out[:18])]
                    new.append(self.merge_slots(old[18], out[18]))
                if new != old:
                    state[t] = new
                    work.append(t)
        self.states = state
        found = False
        for a, st in state.items():
            i = self.elf.u16(a)
            if a in self.tables or i >> 10 != 0x11 or (i >> 8) & 3 not in (2, 3):
                continue
            m = ((i >> 6) & 1) << 3 | ((i >> 3) & 7)
            if (i >> 8) & 3 == 2 and ((i >> 7) & 1) << 3 | (i & 7) != 15:
                continue
            v = self.table_jump(a, m, st) if m != 15 else None
            if not v or v[2] > 2048:
                continue
            table, n = v[1], v[2]
            hi = self.table_end
            targets = []
            for k in range(n + 1):
                t = (table + self.lit(table + 4 * k)) & 0xfffffffe
                if not self.entry <= t < hi:
                    targets = None
                    break
                targets.append(t)
            if targets:
                self.tables[a] = (m, targets)
                self.p.stats["jump tables"] += 1
                found = True
        return found

    # instructions -------------------------------------------------------------------------
    def insn(self, a):
        """-> (size, C lines, falls through, branch targets inside this function)"""
        i = self.read16(a)
        r = lambda n: self.r(n, a)
        top5 = i >> 11
        rd, rs = i & 7, (i >> 3) & 7

        if top5 < 3:  # shift by immediate
            op, n = top5, (i >> 6) & 31
            s, d = REG[rs], REG[rd]
            if op == 0:
                if n == 0:
                    return 2, [f"{d} = {s}; NZ({d});"], True, []
                return 2, [f"C = ({s} >> {32 - n}) & 1; {d} = {s} << {n}; NZ({d});"], True, []
            if op == 1:
                if n == 0:
                    return 2, [f"C = {s} >> 31; {d} = 0; NZ({d});"], True, []
                return 2, [f"C = ({s} >> {n - 1}) & 1; {d} = {s} >> {n}; NZ({d});"], True, []
            if n == 0:
                return 2, [f"C = {s} >> 31; {d} = (u32)((s32){s} >> 31); NZ({d});"], True, []
            return 2, [f"C = ({s} >> {n - 1}) & 1; {d} = (u32)((s32){s} >> {n}); NZ({d});"], True, []

        if top5 == 3:  # add/sub register or imm3
            imm, sub, rn = (i >> 10) & 1, (i >> 9) & 1, (i >> 6) & 7
            b = f"{rn}u" if imm else REG[rn]
            return 2, [f"{'SUBS' if sub else 'ADDS'}({REG[rd]}, {REG[rs]}, {b});"], True, []

        if top5 < 8:  # mov/cmp/add/sub imm8
            op, d, imm = top5 - 4, REG[(i >> 8) & 7], i & 0xff
            line = [f"{d} = {imm}u; N = 0; Z = {int(imm == 0)};",
                    f"CMP({d}, {imm}u);", f"ADDS({d}, {d}, {imm}u);", f"SUBS({d}, {d}, {imm}u);"][op]
            return 2, [line], True, []

        if i >> 10 == 0x10:  # ALU
            op, d, s = (i >> 6) & 15, REG[rd], REG[rs]
            line = [f"{d} &= {s}; NZ({d});", f"{d} ^= {s}; NZ({d});", f"LSLR({d}, {s});",
                    f"LSRR({d}, {s});", f"ASRR({d}, {s});", f"ADCS({d}, {d}, {s});",
                    f"SBCS({d}, {d}, {s});", f"RORR({d}, {s});", f"{{ u32 t_ = {d} & {s}; NZ(t_); }}",
                    f"SUBS({d}, 0u, {s});", f"CMP({d}, {s});", f"CMN({d}, {s});",
                    f"{d} |= {s}; NZ({d});", f"{d} *= {s}; NZ({d});", f"{d} &= ~{s}; NZ({d});",
                    f"{d} = ~{s}; NZ({d});"][op]
            return 2, [line], True, []

        if i >> 10 == 0x11:  # hi registers and bx/blx
            op = (i >> 8) & 3
            m = ((i >> 6) & 1) << 3 | rs
            d = ((i >> 7) & 1) << 3 | rd
            if op == 0:
                if d == 15:
                    raise Unsupported("add pc")
                return 2, [f"{REG[d]} += {r(m)};"], True, []
            if op == 1:
                return 2, [f"CMP({r(d)}, {r(m)});"], True, []
            if a in self.tables and (op == 2 and d == 15 or op == 3 and not i & 0x80):
                reg, targets = self.tables[a]
                cases = " ".join(f"case 0x{t:x}u: goto L_{t:x};" for t in sorted(set(targets)))
                return 2, [f"switch (({REG[reg]} - B) & ~1u) {{ {cases} }}"] + self.jump_reg(REG[reg]), False, targets
            if op == 2:
                if d == 15:
                    return 2, self.jump_reg(r(m)), False, []
                return 2, [f"{REG[d]} = {r(m)};"], True, []
            if i & 0x80:  # blx register
                ret = self.B((a + 2) | 1)
                cached = (f"{{ static std::atomic<u64> c_{{0}}; u64 v_ = rc::call_cached(c_, {r(m)}, r0, r1, r2, r3, sp, {ret});"
                          f" r0 = (u32)v_; r1 = (u32)(v_ >> 32); }}")
                target = self.got_calls.get(a)
                if isinstance(target, str):  # a libc import through the GOT
                    self.p.stats["inlined " + target] += 1
                    cached = f"if ({r(m)} == IMP[IMP_{target}]) {{ C_{target} }} else " + cached
                elif target in self.p.helpers:  # a libgcc helper through the GOT
                    self.p.stats["inlined " + self.p.helpers[target]] += 1
                    cached = f"if ({r(m)} == {self.B(target)}) {{ H_{self.p.helpers[target][2:]} }} else " + cached
                elif target is not None:  # one of the library's functions through the GOT
                    self.p.stats["direct GOT calls"] += 1
                    cached = (f"if ({r(m)} == {self.B(target)}) {{ u64 t_ = CALLF({self.p.index[target]}, {self.B(target)}, {ret});"
                              f" r0 = (u32)t_; r1 = (u32)(t_ >> 32); }} else " + cached)
                return 2, [cached, f"lr = {ret};"], True, []
            return 2, self.jump_reg(r(m)), False, []

        if top5 == 9:  # ldr literal
            lit = self.lit(((a + 4) & ~3) + (i & 0xff) * 4)
            return 2, [f"{REG[(i >> 8) & 7]} = 0x{lit:x}u;"], True, []

        if i >> 12 == 5:  # load/store register offset
            ro = REG[(i >> 6) & 7]
            addr = f"{REG[rs]}, {ro}" if a in self.const_off else f"{REG[rs]} + {ro}"
            op = (i >> 9) & 7
            if self.from_lr.get(a):
                return 2, [f"{REG[rd]} = lr_in;"], True, []
            line = [f"ST32({addr}, {REG[rd]});", f"ST16({addr}, {REG[rd]});", f"ST8({addr}, {REG[rd]});",
                    f"{REG[rd]} = (u32)(s32)(int8_t)LD8({addr});", f"{REG[rd]} = LD32({addr});",
                    f"{REG[rd]} = LD16({addr});", f"{REG[rd]} = LD8({addr});",
                    f"{REG[rd]} = (u32)(s32)(int16_t)LD16({addr});"][op]
            return 2, [line], True, []

        if i >> 13 == 3:  # load/store immediate offset (word, byte)
            byte, load, off = (i >> 12) & 1, (i >> 11) & 1, (i >> 6) & 31
            addr = f"{REG[rs]}, {off if byte else off * 4}u"
            if load:
                if self.from_lr.get(a):
                    return 2, [f"{REG[rd]} = lr_in;"], True, []
                return 2, [f"{REG[rd]} = {'LD8' if byte else 'LD32'}({addr});"], True, []
            return 2, [f"{'ST8' if byte else 'ST32'}({addr}, {REG[rd]});"], True, []

        if i >> 12 == 8:  # halfword immediate
            addr = f"{REG[rs]}, {((i >> 6) & 31) * 2}u"
            if i & 0x800:
                return 2, [f"{REG[rd]} = LD16({addr});"], True, []
            return 2, [f"ST16({addr}, {REG[rd]});"], True, []

        if i >> 12 == 9:  # sp-relative
            d, addr = REG[(i >> 8) & 7], f"sp, {(i & 0xff) * 4}u"
            if self.from_lr.get(a):
                return 2, [f"{d} = lr_in;"], True, []
            return 2, [f"{d} = LD32({addr});" if i & 0x800 else f"ST32({addr}, {d});"], True, []

        if i >> 12 == 10:  # add rd, pc/sp, imm
            d, imm = REG[(i >> 8) & 7], (i & 0xff) * 4
            if i & 0x800:
                return 2, [f"{d} = sp + {imm}u;"], True, []
            return 2, [f"{d} = {self.B(((a + 4) & ~3) + imm)};"], True, []

        if i >> 8 == 0xbe:  # bkpt: the game's asserts
            return 2, [f"rc::bkpt({self.B(a)});"], False, []

        if i >> 8 == 0xb0:  # add/sub sp, imm7
            imm = (i & 0x7f) * 4
            return 2, [f"sp {'-' if i & 0x80 else '+'}= {imm}u;"], True, []

        if i & 0xf600 == 0xb400:  # push/pop
            regs = [n for n in range(8) if i >> n & 1]
            if i & 0x800:  # pop
                extra = 15 if i & 0x100 else None
                lr = self.from_lr.get(a, ())
                lines = [f"{REG[n]} = {'lr_in' if n in lr else f'LD32(sp, {4 * k}u)'};" for k, n in enumerate(regs)]
                total = len(regs) + (extra is not None)
                if extra is None:
                    return 2, lines + [f"sp += {4 * total}u;"], True, []
                if 15 in lr:
                    return 2, lines + ["return RET;"], False, []
                return 2, lines + [f"{{ u32 t_ = LD32(sp, {4 * len(regs)}u); sp += {4 * total}u; JUMP(t_); }}"], False, []
            if i & 0x100:
                regs.append(14)
            n, skip = len(regs), self.skip.get(a, ())
            lines = [f"sp -= {4 * n}u;"] + [f"ST32(sp, {4 * k}u, {REG[r_]});" for k, r_ in enumerate(regs) if r_ not in skip]
            return 2, lines, True, []

        if i >> 12 == 12:  # stmia/ldmia
            base, regs = (i >> 8) & 7, [n for n in range(8) if i >> n & 1]
            b = REG[base]
            if not regs:
                raise Unsupported("empty ldm/stm")
            if i & 0x800:
                lr = self.from_lr.get(a, ())
                lines = [f"{{ u32 a_ = {b};"] + [f"{REG[n]} = {'lr_in' if n in lr else f'LD32(a_, {4 * k}u)'};"
                                               for k, n in enumerate(regs)]
                if base not in regs:
                    lines.append(f"{b} = a_ + {4 * len(regs)}u;")
                return 2, lines + ["}"], True, []
            lines = [f"{{ u32 a_ = {b};"] + [f"ST32(a_, {4 * k}u, {REG[n]});" for k, n in enumerate(regs)]
            return 2, lines + [f"{b} = a_ + {4 * len(regs)}u; }}"], True, []

        if i >> 12 == 13:  # conditional branch / swi
            cond = (i >> 8) & 15
            if cond >= 14:
                raise Unsupported("swi/undefined")
            t = a + 4 + sext(i & 0xff, 8) * 2
            if self.is_entry(t):
                return 2, [f"if ({COND[cond]}) {self.tail(t)}"], True, []
            return 2, [f"if ({COND[cond]}) {self.goto(t)}"], True, [t]

        if top5 == 0x1c:  # b
            t = a + 4 + sext(i & 0x7ff, 11) * 2
            if self.is_entry(t):
                return 2, [self.tail(t)], False, []
            return 2, [self.goto(t)], False, [t]

        if top5 == 0x1e:  # bl/blx pair
            lo = self.read16(a + 2)
            if lo >> 11 not in (0x1f, 0x1d):
                raise Unsupported("lone bl prefix")
            t = a + 4 + (sext(i & 0x7ff, 11) << 12) + ((lo & 0x7ff) << 1)
            ret = a + 4
            if lo >> 11 == 0x1d:  # blx to ARM
                t &= ~3
                return 4, self.call(t, ret), True, []
            if self.far_jump(t):
                # bl to a label of this function: GCC's far jump, which clobbers lr
                self.p.stats["bl as far jump"] += 1
                return 4, [f"lr = {self.B(ret | 1)};", self.goto(t)], False, [t]
            return 4, self.call(t | 1, ret), True, []

        raise Unsupported(f"insn {i:04x}")

    # output -------------------------------------------------------------------------------
    def emit(self):
        out = [f"u64 {self.p.fn_name(self.entry | 1)}(u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr) {{",
               "  const u32 lr_in = lr; u32 r4 = 0, r5 = 0, r6 = 0, r7 = 0, r8 = 0, r9 = 0, r10 = 0, r11 = 0, r12 = 0;",
               "  u32 N = 0, Z = 0, C = 0, V = 0; (void)r12; (void)V;"]
        addrs = sorted(self.code)
        first = True
        for k, a in enumerate(addrs):
            if first and a != self.entry:
                out.append(f"  goto L_{self.entry:x};")
            first = False
            size, lines, fall = self.code[a]
            if a in self.labels or a == self.entry:
                out.append(f"L_{a:x}:")
            out.extend("  " + l for l in lines)
            if fall:
                nxt = a + size
                if k + 1 >= len(addrs) or addrs[k + 1] != nxt:
                    self.labels.add(nxt)
                    if nxt not in self.code:
                        raise Unsupported("falls off decoded code")
                    out.append(f"  goto L_{nxt:x};")
        return "\n".join(out) + "\n}\n"


# ---------------------------------------------------------------- ARM: C++ this-adjusting thunks
def arm_imm(w):
    rot = (w >> 8) & 15
    v = w & 0xff
    return ((v >> (2 * rot)) | (v << (32 - 2 * rot))) & 0xffffffff


def translate_arm_thunk(prog, entry):
    """ldr ip, [pc, #k]; add ip, pc, ip; (sub|add r0, r0, #imm)*; bx ip; .word off"""
    elf = prog.elf
    w = [elf.u32(entry + 4 * k) for k in range(8)]
    if w[0] & 0xfffff000 != 0xe59fc000 or w[1] != 0xe08fc00c:
        raise Unsupported("arm")
    k, adj, n, reg = w[0] & 0xfff, 0, 2, 0
    # sub/add rN, rN, #imm: `this` is r0, or r1 when the method returns a struct through r0
    while w[n] & 0xfff00000 in (0xe2400000, 0xe2800000) and (w[n] >> 16) & 15 == (w[n] >> 12) & 15 < 4:
        if n > 2 and (w[n] >> 16) & 15 != reg:
            break
        reg = (w[n] >> 16) & 15
        imm = arm_imm(w[n])
        adj += -imm if w[n] & 0xfff00000 == 0xe2400000 else imm
        n += 1
    if w[n] != 0xe12fff1c:
        raise Unsupported("arm")
    lit = elf.u32(entry + 8 + k)
    target = (entry + 4 + 8 + lit) & 0xffffffff
    if not target & 1:
        raise Unsupported("thunk to arm")
    calls = {target}
    adj &= 0xffffffff
    t = Thumb(prog, entry)  # for call_expr only
    body = (f"u64 {prog.fn_name(entry)}(u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr) {{\n"
            f"  r{reg} += 0x{adj:x}u;\n  return {t.call_expr(target, 'lr')};\n}}\n")
    return body, calls, [(entry, 4 * (n + 1)), (entry + 8 + k, 4)]


# ---------------------------------------------------------------- driver
def merge(ranges):
    out = []
    for a, n in sorted(set(ranges)):
        if out and a <= out[-1][0] + out[-1][1]:
            out[-1][1] = max(out[-1][1], a + n - out[-1][0])
        else:
            out.append([a, n])
    return out


def fnv(elf, ranges):
    """FNV-1a over the merged ranges, in address order (the loader recomputes it the same way)"""
    h = 0x811c9dc5
    for a, n in ranges:
        for b in elf.data[elf.off(a):elf.off(a) + n]:
            h = ((h ^ b) * 0x01000193) & 0xffffffff
    return h


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("lib")
    ap.add_argument("out")
    ap.add_argument("--chunk", type=int, default=400, help="functions per generated .cpp")
    ap.add_argument("--limit", type=int, default=0, help="only the first N functions (testing)")
    args = ap.parse_args()

    elf = Elf(args.lib)
    prog = Program(elf)
    # discover static functions: bl targets that have no symbol
    entries = sorted(e for e in prog.entries if e not in prog.helpers)
    if args.limit:
        entries = entries[:args.limit]
    for n, e in enumerate(entries):
        prog.index[e] = n

    # pass 1: find static functions (called with bl, no symbol) so pass 2 can call them directly
    pending, seen = list(entries), set(entries)
    while pending and not args.limit:
        e = pending.pop()
        if not e & 1:
            continue
        try:
            t = Thumb(prog, e).run()
        except (Unsupported, KeyError):
            continue
        for c in t.calls | t.code_pointers():
            if c & 1 and c not in seen and c not in prog.helpers:
                seen.add(c)
                prog.entries[c] = f"sub_{c:x}"
                prog.index[c] = len(prog.index)
                if c not in t.calls:
                    prog.pointer_only.add(c)
                pending.append(c)
    print(f"{len(prog.index)} functions ({len(prog.index) - len(entries)} without a symbol)", file=sys.stderr)

    # pass 2: translate
    results = {}
    reasons = Counter()
    prog.stats.clear()
    for e in sorted(prog.index):
        try:
            if e & 1:
                t = Thumb(prog, e).run()
                body, ranges = t.emit(), t.checksum_ranges
            else:
                body, _calls, ranges = translate_arm_thunk(prog, e)
            ranges = merge(ranges)
            results[e] = (body, fnv(elf, ranges), ranges)
        except Unsupported as ex:
            reasons[str(ex).split(" at ")[0] if "leaves" in str(ex) else str(ex)[:24]] += 1
        except KeyError:
            reasons["outside the file"] += 1

    order = sorted(prog.index, key=prog.index.get)
    header = '#include "recomp_rt.h"\nusing namespace rc;\n'
    done = [e for e in order if e in results]
    out = {}
    # declarations first: every translation unit can call every function
    out["recomp_decls.h"] = "#pragma once\n" + "".join(
        f"u64 {prog.fn_name(e)}(u32, u32, u32, u32, u32, u32);\n" for e in done)
    files = 0
    for k in range(0, len(done), args.chunk):
        out[f"recomp_{files:04d}.cpp"] = header + '#include "recomp_decls.h"\n' + "".join(
            results[e][0] for e in done[k:k + args.chunk])
        files += 1
    t = [header + '#include "recomp_decls.h"\n', f"const u32 rc::kCount = {len(order)};\n",
         "const rc::Entry rc::kEntries[] = {\n"]
    for e in order:
        flags = int(e in prog.pointer_only)
        if e in results:
            t.append(f"  {{0x{e:x}u, 0x{results[e][1]:08x}u, {flags}u, {prog.fn_name(e)}}},\n")
        else:
            t.append(f"  {{0x{e:x}u, 0u, {flags}u, nullptr}},\n")
    t.append("};\n")
    starts, ranges = [], []
    for e in order:
        starts.append(len(ranges))
        ranges.extend(results[e][2] if e in results else [])
    starts.append(len(ranges))
    t.append(f"const u32 rc::kRangeCount = {len(ranges)};\n")
    t.append("const rc::Range rc::kRanges[] = {" + ",".join(f"{{0x{a:x}u,{n}u}}" for a, n in ranges) + "};\n")
    t.append("const u32 rc::kEntryRanges[] = {" + ",".join(map(str, starts)) + "};\n")
    t.append(f"rc::Fn rc::T[{max(1, len(order))} + rc::kExtra];\n")
    out["recomp_table.cpp"] = "".join(t)

    os.makedirs(args.out, exist_ok=True)
    for old in os.listdir(args.out):  # never compile leftovers of an earlier, larger run
        if old.startswith("recomp_") and old.endswith(".cpp") and old not in out:
            os.remove(os.path.join(args.out, old))
    for name, text in out.items():  # unchanged files keep their date, so the C++ isn't rebuilt
        path = os.path.join(args.out, name)
        if not os.path.exists(path) or open(path).read() != text:
            with open(path, "w") as f:
                f.write(text)
    total = len(order)
    print(f"{len(results)}/{total} functions translated into {files} files", file=sys.stderr)
    for k, v in reasons.most_common(12):
        print(f"  skipped {v:6d}: {k}", file=sys.stderr)
    for k, v in sorted(prog.stats.items(), key=lambda x: -x[1])[:8]:
        print(f"  {v:7d} {k}", file=sys.stderr)


if __name__ == "__main__":
    main()
