// Runtime support for the statically recompiled game code (port/recomp/recomp.py generates it).
// Generated functions keep the guest registers in locals: r0-r12, sp, lr and the N Z C V flags
// as 0/1 values. Memory is the identity-mapped guest arena, so a guest address is a host one.
#pragma once
#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstring>

// everything here lives in the loader itself: generated code reaches B and T without the GOT
#pragma GCC visibility push(hidden)
namespace rc {
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s32 = int32_t;
using s64 = int64_t;

using Fn = u64 (*)(u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr);  // returns r1:r0
struct Entry {
    u32 addr;      // guest address relative to the library base, Thumb bit included
    u32 checksum;  // FNV-1a of the bytes the translation was made from
    u32 flags;     // kPointerOnly: found through a data pointer, entry not patched
    Fn fn;         // nullptr: the translator skipped it
};
constexpr u32 kPointerOnly = 1;
constexpr u32 kExtra = 512;  // T has room after the entries for libgcc helpers and direct imports
struct Range {
    u32 addr, len;
};
extern const u32 kCount, kRangeCount;
extern const Entry kEntries[];
extern const Range kRanges[];      // the bytes behind each entry's checksum, kEntryRanges[i]..[i+1]
extern const u32 kEntryRanges[];
extern Fn T[];  // per entry: the translation, or nullptr where the JIT must run the original
extern u32 B;   // library base

u64 call_addr(u32 target, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr);  // any guest address
[[noreturn]] void bkpt(u32 pc);
// Every Fn lives in the loader, so a call-site cache can hold one as its 32-bit distance from bkpt
// (never a call target): (fn - bkpt) << 32 | address, in one atomic word so threads never see a
// mismatched pair, and a hit calls without reading T.
inline u32 fn_off(Fn f) { return u32(reinterpret_cast<uintptr_t>(f) - reinterpret_cast<uintptr_t>(&bkpt)); }
inline Fn fn_at(u32 off) { return reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(&bkpt) + s32(off)); }
// a call through a register, with a one-entry cache per call site
u64 call_miss(std::atomic<u64>& site, u32 target, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr);
inline u64 call_cached(std::atomic<u64>& site, u32 t, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr) {
    u64 v = site.load(std::memory_order_relaxed);
    if (u32(v) == t && v >> 32) return fn_at(u32(v >> 32))(r0, r1, r2, r3, sp, lr);
    return call_miss(site, t, r0, r1, r2, r3, sp, lr);
}
[[noreturn]] void bad_jump(u32 target, u32 fn);  // an unresolved computed jump inside fn

inline u32 LD32(u32 a) { u32 v; memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a)), 4); return v; }
inline u32 LD16(u32 a) { u16 v; memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a)), 2); return v; }
inline u32 LD8(u32 a) { return *reinterpret_cast<const u8*>(uintptr_t(a)); }
inline void ST32(u32 a, u32 v) { memcpy(reinterpret_cast<void*>(uintptr_t(a)), &v, 4); }
inline void ST16(u32 a, u32 v) { u16 h = u16(v); memcpy(reinterpret_cast<void*>(uintptr_t(a)), &h, 2); }
inline void ST8(u32 a, u32 v) { *reinterpret_cast<u8*>(uintptr_t(a)) = u8(v); }
// base + immediate, the form of most guest loads and stores: added in 64 bits, so the host load or
// store takes the offset itself. Same address, as guest memory ends below 4GB.
inline void* PA(u32 b, u32 off) { return reinterpret_cast<void*>(uintptr_t(b) + off); }
inline u32 LD32(u32 b, u32 off) { u32 v; memcpy(&v, PA(b, off), 4); return v; }
inline u32 LD16(u32 b, u32 off) { u16 v; memcpy(&v, PA(b, off), 2); return v; }
inline u32 LD8(u32 b, u32 off) { return *static_cast<const u8*>(PA(b, off)); }
inline void ST32(u32 b, u32 off, u32 v) { memcpy(PA(b, off), &v, 4); }
inline void ST16(u32 b, u32 off, u32 v) { u16 h = u16(v); memcpy(PA(b, off), &h, 2); }
inline void ST8(u32 b, u32 off, u32 v) { *static_cast<u8*>(PA(b, off)) = u8(v); }

inline float u2f(u32 v) { float f; memcpy(&f, &v, 4); return f; }
inline u32 f2u(float f) { u32 v; memcpy(&v, &f, 4); return v; }
inline double u2d(u32 lo, u32 hi) { u64 v = lo | u64(hi) << 32; double d; memcpy(&d, &v, 8); return d; }
inline u64 d2u(double d) { u64 v; memcpy(&v, &d, 8); return v; }

// libgcc's conversions saturate and turn NaN into 0 (the game's own __aeabi_f2iz etc. do)
inline u32 f2iz(double f) {
    if (f != f) return 0;
    if (f >= 2147483648.0) return 0x7fffffffu;
    if (f <= -2147483649.0) return 0x80000000u;
    return u32(s32(f));
}
inline u32 f2uiz(double f) {
    if (!(f > -1.0)) return 0;  // NaN and negatives
    if (f >= 4294967296.0) return 0xffffffffu;
    return u32(f);
}
inline u32 sdiv(u32 a, u32 b) {
    if (!b) return 0;
    if (a == 0x80000000u && b == 0xffffffffu) return a;
    return u32(s32(a) / s32(b));
}
inline u32 udiv(u32 a, u32 b) { return b ? a / b : 0; }
inline u64 sdiv64(u64 a, u64 b) {
    if (!b) return 0;
    if (a == 0x8000000000000000ull && b == ~0ull) return a;
    return u64(s64(a) / s64(b));
}
inline u64 udiv64(u64 a, u64 b) { return b ? a / b : 0; }

// libc imports translated code runs in place when the GOT slot holds the loader's thunk for them
// (INLINE_IMPORTS in recomp.py)
#define RC_IMPORTS(X) X(memcpy) X(memmove) X(memset) X(memcmp) X(malloc) X(free) X(sqrtf) X(fmodf)
#define RC_IMPORT_ID(name) IMP_##name,
enum { RC_IMPORTS(RC_IMPORT_ID) kImports };
extern u32 IMP[kImports];  // each one's thunk, 0 if the loader has none
u32 guest_malloc(u32 n);
void guest_free(u32 p);
inline void* P(u32 a) { return reinterpret_cast<void*>(uintptr_t(a)); }
}  // namespace rc
#pragma GCC visibility pop

// generated code: `using namespace rc;`, then the macros below
#define RET (u64(r0) | u64(r1) << 32)
#define NZ(x) (N = (x) >> 31, Z = (x) == 0)
#define ADDS(d, a, b) do { u32 a_ = (a), b_ = (b), r_ = a_ + b_; C = r_ < a_; V = (~(a_ ^ b_) & (a_ ^ r_)) >> 31; d = r_; NZ(r_); } while (0)
#define SUBS(d, a, b) do { u32 a_ = (a), b_ = (b), r_ = a_ - b_; C = a_ >= b_; V = ((a_ ^ b_) & (a_ ^ r_)) >> 31; d = r_; NZ(r_); } while (0)
#define CMP(a, b) do { u32 a_ = (a), b_ = (b), r_ = a_ - b_; C = a_ >= b_; V = ((a_ ^ b_) & (a_ ^ r_)) >> 31; NZ(r_); } while (0)
#define CMN(a, b) do { u32 a_ = (a), b_ = (b), r_ = a_ + b_; C = r_ < a_; V = (~(a_ ^ b_) & (a_ ^ r_)) >> 31; NZ(r_); } while (0)
#define ADCS(d, a, b) do { u32 a_ = (a), b_ = (b); u64 s_ = u64(a_) + b_ + C; u32 r_ = u32(s_); C = u32(s_ >> 32); V = (~(a_ ^ b_) & (a_ ^ r_)) >> 31; d = r_; NZ(r_); } while (0)
#define SBCS(d, a, b) do { u32 a_ = (a), b_ = (b), nb_ = 1 - C, r_ = a_ - b_ - nb_; C = u64(a_) >= u64(b_) + nb_; V = ((a_ ^ b_) & (a_ ^ r_)) >> 31; d = r_; NZ(r_); } while (0)
#define LSLR(d, s) do { u32 n_ = (s) & 255; if (n_) { if (n_ < 32) { C = (d >> (32 - n_)) & 1; d <<= n_; } else { C = n_ == 32 ? d & 1 : 0; d = 0; } } NZ(d); } while (0)
#define LSRR(d, s) do { u32 n_ = (s) & 255; if (n_) { if (n_ < 32) { C = (d >> (n_ - 1)) & 1; d >>= n_; } else { C = n_ == 32 ? d >> 31 : 0; d = 0; } } NZ(d); } while (0)
#define ASRR(d, s) do { u32 n_ = (s) & 255; if (n_) { if (n_ < 32) { C = (d >> (n_ - 1)) & 1; d = u32(s32(d) >> n_); } else { C = d >> 31; d = u32(s32(d) >> 31); } } NZ(d); } while (0)
#define RORR(d, s) do { u32 n_ = (s) & 255; if (n_) { u32 m_ = n_ & 31; if (m_) d = (d >> m_) | (d << (32 - m_)); C = d >> 31; } NZ(d); } while (0)
// bx/pop pc/mov pc: back to the caller, or a tail call
#define JUMP(v) do { u32 j_ = (v); if (j_ == lr_in) return RET; return rc::call_addr(j_, r0, r1, r2, r3, sp, lr_in); } while (0)
// the same, for a jump that may land in this function's body [lo, hi): stop with a message
#define JUMPF(v, lo, hi) do { u32 j_ = (v); if (j_ == lr_in) return RET; \
    if (((j_ - B) & ~1u) - (lo) < (hi) - (lo) && ((j_ - B) & ~1u) != (lo)) rc::bad_jump(j_, B + (lo)); \
    return rc::call_addr(j_, r0, r1, r2, r3, sp, lr_in); } while (0)
#define CALLF(i, target, lr) (rc::T[i] ? rc::T[i](r0, r1, r2, r3, sp, lr) : rc::call_addr(target, r0, r1, r2, r3, sp, lr))

// ---- libgcc helpers as native operations (soft-float ABI: values travel in core registers)
#define F_(a) rc::u2f(a)
#define D_(lo, hi) rc::u2d(lo, hi)
#define SETD(v) do { u64 b_ = rc::d2u(v); r0 = u32(b_); r1 = u32(b_ >> 32); } while (0)
#define SET64(v) do { u64 b_ = (v); r0 = u32(b_); r1 = u32(b_ >> 32); } while (0)
#define A64 (u64(r0) | u64(r1) << 32)
#define B64 (u64(r2) | u64(r3) << 32)
#define CMPFLAGS(a, b) do { auto a_ = (a); auto b_ = (b); if (a_ != a_ || b_ != b_) { N = 0; Z = 0; C = 1; V = 0; } else { N = a_ < b_; Z = a_ == b_; C = a_ >= b_; V = 0; } } while (0)

#define H_aeabi_fadd { r0 = rc::f2u(F_(r0) + F_(r1)); }
#define H_aeabi_fsub { r0 = rc::f2u(F_(r0) - F_(r1)); }
#define H_aeabi_frsub { r0 = rc::f2u(F_(r1) - F_(r0)); }
#define H_aeabi_fmul { r0 = rc::f2u(F_(r0) * F_(r1)); }
#define H_aeabi_fdiv { r0 = rc::f2u(F_(r0) / F_(r1)); }
#define H_aeabi_fcmpeq { r0 = F_(r0) == F_(r1); }
#define H_aeabi_fcmplt { r0 = F_(r0) < F_(r1); }
#define H_aeabi_fcmple { r0 = F_(r0) <= F_(r1); }
#define H_aeabi_fcmpge { r0 = F_(r0) >= F_(r1); }
#define H_aeabi_fcmpgt { r0 = F_(r0) > F_(r1); }
#define H_aeabi_fcmpun { float a_ = F_(r0), b_ = F_(r1); r0 = a_ != a_ || b_ != b_; }
#define H_aeabi_cfcmpeq CMPFLAGS(F_(r0), F_(r1));
#define H_aeabi_cfcmple CMPFLAGS(F_(r0), F_(r1));
#define H_aeabi_cfrcmple CMPFLAGS(F_(r1), F_(r0));
#define H_aeabi_f2iz { r0 = rc::f2iz(F_(r0)); }
#define H_aeabi_f2uiz { r0 = rc::f2uiz(F_(r0)); }
#define H_aeabi_f2d SETD(double(F_(r0)));
#define H_aeabi_i2f { r0 = rc::f2u(float(s32(r0))); }
#define H_aeabi_ui2f { r0 = rc::f2u(float(r0)); }
#define H_aeabi_l2f { r0 = rc::f2u(float(int64_t(A64))); }
#define H_aeabi_ul2f { r0 = rc::f2u(float(A64)); }
#define H_aeabi_dadd SETD(D_(r0, r1) + D_(r2, r3));
#define H_aeabi_dsub SETD(D_(r0, r1) - D_(r2, r3));
#define H_aeabi_drsub SETD(D_(r2, r3) - D_(r0, r1));
#define H_aeabi_dmul SETD(D_(r0, r1) * D_(r2, r3));
#define H_aeabi_ddiv SETD(D_(r0, r1) / D_(r2, r3));
#define H_aeabi_dcmpeq { r0 = D_(r0, r1) == D_(r2, r3); }
#define H_aeabi_dcmplt { r0 = D_(r0, r1) < D_(r2, r3); }
#define H_aeabi_dcmple { r0 = D_(r0, r1) <= D_(r2, r3); }
#define H_aeabi_dcmpge { r0 = D_(r0, r1) >= D_(r2, r3); }
#define H_aeabi_dcmpgt { r0 = D_(r0, r1) > D_(r2, r3); }
#define H_aeabi_cdcmpeq CMPFLAGS(D_(r0, r1), D_(r2, r3));
#define H_aeabi_cdcmple CMPFLAGS(D_(r0, r1), D_(r2, r3));
#define H_aeabi_cdrcmple CMPFLAGS(D_(r2, r3), D_(r0, r1));
#define H_aeabi_d2iz { r0 = rc::f2iz(D_(r0, r1)); }
#define H_aeabi_d2uiz { r0 = rc::f2uiz(D_(r0, r1)); }
#define H_aeabi_d2f { r0 = rc::f2u(float(D_(r0, r1))); }
#define H_aeabi_i2d SETD(double(s32(r0)));
#define H_aeabi_ui2d SETD(double(r0));
#define H_aeabi_l2d SETD(double(int64_t(A64)));
#define H_aeabi_ul2d SETD(double(A64));
#define H_aeabi_idiv { r0 = rc::sdiv(r0, r1); }
#define H_aeabi_uidiv { r0 = rc::udiv(r0, r1); }
#define H_aeabi_idivmod { u32 q_ = rc::sdiv(r0, r1); r1 = r0 - q_ * r1; r0 = q_; }
#define H_aeabi_uidivmod { u32 q_ = rc::udiv(r0, r1); r1 = r0 - q_ * r1; r0 = q_; }
#define H_aeabi_ldivmod { u64 a_ = A64, b_ = B64, q_ = rc::sdiv64(a_, b_), m_ = a_ - q_ * b_; SET64(q_); r2 = u32(m_); r3 = u32(m_ >> 32); }
#define H_aeabi_uldivmod { u64 a_ = A64, b_ = B64, q_ = rc::udiv64(a_, b_), m_ = a_ - q_ * b_; SET64(q_); r2 = u32(m_); r3 = u32(m_ >> 32); }
#define H_aeabi_lmul SET64(A64 * B64);
#define H_muldi3 SET64(A64 * B64);
#define H_divdi3 SET64(rc::sdiv64(A64, B64));
#define H_udivdi3 SET64(rc::udiv64(A64, B64));
#define H_aeabi_ulcmp { u64 a_ = A64, b_ = B64; r0 = a_ < b_ ? 0xffffffffu : a_ > b_ ? 1u : 0u; }
#define H_aeabi_idiv0 { r0 = 0; }
#define H_aeabi_ldiv0 { r0 = 0; r1 = 0; }
// libgcc's three-way compares: -1, 0 or 1, and `un` when either value is NaN
#define CMP3(a, b, un) { auto a_ = (a); auto b_ = (b); r0 = a_ < b_ ? 0xffffffffu : a_ > b_ ? 1u : a_ == b_ ? 0u : u32(un); }
#define H_cmpsf2 CMP3(F_(r0), F_(r1), 1)
#define H_lesf2 CMP3(F_(r0), F_(r1), 1)
#define H_gtsf2 CMP3(F_(r0), F_(r1), -1)
#define H_cmpdf2 CMP3(D_(r0, r1), D_(r2, r3), 1)
#define H_ledf2 CMP3(D_(r0, r1), D_(r2, r3), 1)
#define H_gtdf2 CMP3(D_(r0, r1), D_(r2, r3), -1)
// quotient, and the remainder through the pointer passed on the stack
#define DIVMOD_HELPER(div) { u64 a_ = A64, b_ = B64, q_ = div(a_, b_), m_ = a_ - q_ * b_; u32 p_ = rc::LD32(sp); \
    rc::ST32(p_, u32(m_)); rc::ST32(p_ + 4, u32(m_ >> 32)); SET64(q_); }
#define H_gnu_ldivmod_helper DIVMOD_HELPER(rc::sdiv64)
#define H_gnu_uldivmod_helper DIVMOD_HELPER(rc::udiv64)

// ---- libc imports (guest pointers are host pointers)
#define C_memcpy memcpy(rc::P(r0), rc::P(r1), r2);
#define C_memmove memmove(rc::P(r0), rc::P(r1), r2);
#define C_memset memset(rc::P(r0), int(r1), r2);
#define C_memcmp { r0 = u32(memcmp(rc::P(r0), rc::P(r1), r2)); }
#define C_malloc { r0 = rc::guest_malloc(r0); }
#define C_free rc::guest_free(r0);
#define C_sqrtf { r0 = rc::f2u(sqrtf(rc::u2f(r0))); }
#define C_fmodf { r0 = rc::f2u(fmodf(rc::u2f(r0), rc::u2f(r1))); }
