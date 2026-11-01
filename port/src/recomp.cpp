// Statically recompiled game code (port/recomp/recomp.py): enabling it, and the calls between it,
// the JIT and the host imports.
//
// A translated function is entered three ways: directly from other translated code, from
// call_guest (JNI, thread entry, callbacks), or from the JIT, which finds the function's first
// instruction replaced by a marker SVC. Each translation carries a checksum of the bytes it was
// made from; functions the loader has patched (soft-float helpers, HUD and gamepad fixes) no
// longer match and stay in the JIT, as does anything the translator skipped.
#include <sys/system_properties.h>

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core.h"
#include "recomp_rt.h"

namespace rc {
u32 B;
u32 IMP[kImports];
u32 guest_malloc(u32 n) {
    if (n >= (256u << 20)) LOGW("guest malloc(%u MB)", n >> 20);
    return mem::g(mem::alloc(n));
}
void guest_free(u32 p) { mem::free(mem::h(p)); }
}  // namespace rc

namespace {
// open addressing, guest address (Thumb bit included) -> translation
struct Slot {
    u32 addr;
    u32 index;  // into rc::kEntries / rc::T
};
std::vector<Slot> slots;
u32 mask;

u32 hash(u32 a) { return (a * 0x9E3779B1u) >> 7; }

void insert(u32 a, u32 index) {
    for (u32 i = hash(a) & mask;; i = (i + 1) & mask) {
        if (!slots[i].addr) {
            slots[i] = {a, index};
            return;
        }
    }
}

const Slot* find(u32 a) {
    if (slots.empty()) return nullptr;
    for (u32 i = hash(a) & mask;; i = (i + 1) & mask) {
        if (slots[i].addr == a) return &slots[i];
        if (!slots[i].addr) return nullptr;
    }
}

// Call sites that reach many targets (virtual calls, the script VM's natives) keep missing their
// one-entry caches; this table of recent targets stays in the CPU cache, unlike `slots`.
std::atomic<u64> recent[4096];  // encoded like a call site's cache

u64 lookup(u32 a) {
    std::atomic<u64>& r = recent[(a * 0x9E3779B1u) >> 20];
    u64 v = r.load(std::memory_order_relaxed);
    if (u32(v) == a && v >> 32) return v;
    const Slot* s = find(a);
    if (!s) return 0;
    v = u64(rc::fn_off(rc::T[s->index])) << 32 | a;
    r.store(v, std::memory_order_relaxed);
    return v;
}

u32 fnv(u32 base, u32 entry) {
    u32 h = 0x811c9dc5;
    for (u32 k = rc::kEntryRanges[entry]; k < rc::kEntryRanges[entry + 1]; k++) {
        const u8* p = mem::h<u8>(base + rc::kRanges[k].addr);
        for (u32 n = 0; n < rc::kRanges[k].len; n++) h = (h ^ p[n]) * 0x01000193;
    }
    return h;
}
}  // namespace

// libgcc helpers as native functions, for the calls the translator could not inline (a GOT
// value it lost track of, a function pointer). Helpers that answer in the flags (__aeabi_cfcmp*)
// or in r2:r3 (__aeabi_*ldivmod) cannot be expressed this way and stay in the JIT.
#define HELPER(name)                                                               \
    u64 native_##name(u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32) {               \
        (void)r2;                                                                  \
        (void)r3;                                                                  \
        (void)sp;                                                                  \
        H_##name return u64(r0) | u64(r1) << 32;                                   \
    }
#define HELPERS(X)                                                                                 \
    X(aeabi_fadd) X(aeabi_fsub) X(aeabi_frsub) X(aeabi_fmul) X(aeabi_fdiv) X(aeabi_fcmpeq)          \
    X(aeabi_fcmplt) X(aeabi_fcmple) X(aeabi_fcmpge) X(aeabi_fcmpgt) X(aeabi_fcmpun) X(aeabi_f2iz)   \
    X(aeabi_f2uiz) X(aeabi_f2d) X(aeabi_i2f) X(aeabi_ui2f) X(aeabi_l2f) X(aeabi_ul2f) X(aeabi_dadd) \
    X(aeabi_dsub) X(aeabi_drsub) X(aeabi_dmul) X(aeabi_ddiv) X(aeabi_dcmpeq) X(aeabi_dcmplt)        \
    X(aeabi_dcmple) X(aeabi_dcmpge) X(aeabi_dcmpgt) X(aeabi_d2iz) X(aeabi_d2uiz) X(aeabi_d2f)       \
    X(aeabi_i2d) X(aeabi_ui2d) X(aeabi_l2d) X(aeabi_ul2d) X(aeabi_idiv) X(aeabi_uidiv)              \
    X(aeabi_idivmod) X(aeabi_uidivmod) X(aeabi_lmul) X(aeabi_ulcmp) X(muldi3) X(divdi3) X(udivdi3)          \
    X(cmpsf2) X(lesf2) X(gtsf2) X(cmpdf2) X(ledf2) X(gtdf2) X(gnu_ldivmod_helper) X(gnu_uldivmod_helper)
namespace {
using namespace rc;
HELPERS(HELPER)
#define HELPER_ENTRY(name) {"__" #name, native_##name},
const struct {
    const char* name;
    rc::Fn fn;
} kNativeHelpers[] = {HELPERS(HELPER_ENTRY)};
}  // namespace

rc::Fn recomp_lookup(u32 a) {
    u64 v = lookup(a);
    return v ? rc::fn_at(u32(v >> 32)) : nullptr;
}

u64 rc::call_miss(std::atomic<u64>& site, u32 t, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr) {
    if (u64 v = lookup(t)) {  // a translation, a helper or an import's direct entry
        site.store(v, std::memory_order_relaxed);
        return fn_at(u32(v >> 32))(r0, r1, r2, r3, sp, lr);
    }
    return call_addr(t, r0, r1, r2, r3, sp, lr);
}

namespace {
std::mutex prof_lock;
std::unordered_map<u32, u64> prof_jit;  // debug.ddport.profile: calls from translated code into the JIT
}  // namespace

void log_recomp_top() {
    std::vector<std::pair<u64, u32>> v;
    {
        std::lock_guard lk(prof_lock);
        for (auto& [a, n] : prof_jit) v.push_back({n, a});
        prof_jit.clear();
    }
    std::sort(v.rbegin(), v.rend());
    for (size_t i = 0; i < v.size() && i < 10; i++)
        LOGI("  %9llu calls from native code into the JIT at lib +%x", (unsigned long long)v[i].first, v[i].second - rc::B);
}

u64 rc::call_addr(u32 t, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr) {
    if (Fn f = recomp_lookup(t)) return f(r0, r1, r2, r3, sp, lr);
    u64 v;
    if (call_import(t, r0, r1, r2, r3, sp, lr, v)) return v;
    if (g_profile) {
        std::lock_guard lk(prof_lock);
        prof_jit[t]++;
    }
    // leaving translated code: anything that calls back into the guest must start below sp
    u32& hint = guest_sp_hint();
    u32 saved = hint;
    hint = sp;
    v = call_guest_exact(t, r0, r1, r2, r3, sp);
    hint = saved;
    return v;
}

void rc::bad_jump(u32 target, u32 fn) {
    fatal("recompiled function %08x (lib +%x) jumped into its own body at +%x: unresolved switch table",
          fn, fn - rc::B, target - rc::B);
}

void rc::bkpt(u32 pc) { fatal("guest breakpoint (assert) at %08x (lib +%x)", pc, pc - rc::B); }

void init_recomp(const GuestLib& lib) {
    if (!rc::kCount) return;
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.ddport.recomp", v);
    if (v[0] == '0' && !v[1]) {
        LOGI("recompiled code: off (debug.ddport.recomp=0)");
        return;
    }
    // debug.ddport.recomp=N enables only the first N functions: bisecting a broken translation
    u32 limit = v[0] ? static_cast<u32>(strtoul(v, nullptr, 0)) : rc::kCount;

    rc::B = lib.base;
    u32 cap = 1;
    while (cap < (rc::kCount + rc::kExtra) * 2) cap <<= 1;
    slots.assign(cap, {0, 0});
    mask = cap - 1;
    // verify everything before patching any entry: one function's bytes can include another's
    std::vector<u32> on;
    u32 skipped = 0, changed = 0;
    for (u32 i = 0; i < rc::kCount && i < limit; i++) {
        const rc::Entry& e = rc::kEntries[i];
        if (!e.fn) {
            skipped++;
            continue;
        }
        if (fnv(lib.base, i) != e.checksum) {
            changed++;
            continue;
        }
        on.push_back(i);
    }
    for (u32 i : on) {
        const rc::Entry& e = rc::kEntries[i];
        u32 a = lib.base + e.addr;
        rc::T[i] = e.fn;
        insert(a, i);
        if (e.flags & rc::kPointerOnly) continue;
        if (a & 1) {
            u16 svc = 0xDF00 | kRecompThumbSvc;
            memcpy(mem::h(a & ~1u), &svc, 2);
        } else {
            mem::wr32(a, 0xEF000000 | kRecompArmSvc);
        }
    }
    u32 extra = 0;
    auto add = [&](u32 a, rc::Fn fn) {
        if (!a || find(a) || extra >= rc::kExtra) return;
        rc::T[rc::kCount + extra] = fn;
        insert(a, rc::kCount + extra);
        extra++;
    };
    for (const auto& h : kNativeHelpers) add(lib.sym(h.name), h.fn);
    // imports with a direct entry (IMPORT) are reached like translations, through the per-site cache
    for (auto [a, fn] : direct_imports()) add(a, fn);
#define RC_IMPORT_NAME(name) #name,
    const char* imports[] = {RC_IMPORTS(RC_IMPORT_NAME)};
    for (u32 k = 0; k < rc::kImports; k++) rc::IMP[k] = import_thunk(imports[k]);
    invalidate_guest_code(lib.base, lib.code_end - lib.base);
    LOGI("recompiled code: %zu of %u functions native (%u left to the JIT by the translator, %u patched)",
         on.size(), rc::kCount, skipped, changed);
}
