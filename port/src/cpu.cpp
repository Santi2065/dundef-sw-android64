#include <cxxabi.h>
#include <dynarmic/frontend/A32/a32_ir_emitter.h>
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "core.h"

extern GuestLib g_lib;
extern std::atomic<u64> g_svc_count;
extern bool g_profile;
extern std::atomic<u32> g_svc_hist[];

// ---------------------------------------------------------------- thunks
namespace {
constexpr u32 kRetSvc = 0xFFFFFF;
constexpr u32 kNoSvc = 0xFFFFFFFF;
constexpr u32 kMaxThunks = 8192;

struct Thunk {
    Handler h;
    const char* name;
    bool reenters;  // may call back into the guest: must run outside Jit::Run
    bool hook;      // replaces a guest function in place: return straight to LR
    RecompFn direct;
};
std::vector<Thunk> thunks;
u32 thunk_area = 0, ret_stub = 0;
std::mutex thunk_lock;
struct Import {
    Handler h;
    RecompFn direct;
};
std::unordered_map<std::string, Import> imports;
std::unordered_map<std::string, u32> data_imports;

void init_thunks() {
    if (thunk_area) return;
    thunk_area = mem::g(mem::alloc_aligned(16, kMaxThunks * 8));
    ret_stub = mem::g(mem::alloc_aligned(16, 8));
    mem::wr32(ret_stub, 0xEF000000 | kRetSvc);  // svc #RET
    mem::wr32(ret_stub + 4, 0xE12FFF1E);         // bx lr (never reached)
    thunks.reserve(kMaxThunks);
}

// ids are SVC numbers; a Thumb SVC can only carry 0-255, and 255 marks recompiled entries
u32 next_id() {
    if (thunks.size() == kRecompThumbSvc) thunks.push_back({nullptr, "(recompiled entry marker)", false, false});
    return thunks.size();
}
}  // namespace

u32 make_thunk(Handler h, const char* name, bool reenters, RecompFn direct) {
    std::lock_guard lk(thunk_lock);
    init_thunks();
    u32 id = next_id();
    if (id >= kMaxThunks) fatal("out of thunks");
    thunks.push_back({h, name ? strdup(name) : "?", reenters, false, direct});
    u32 a = thunk_area + id * 8;
    mem::wr32(a, 0xEF000000 | id);  // svc #id
    mem::wr32(a + 4, 0xE12FFF1E);    // bx lr
    return a;
}

// Overwrites the first instruction of an ARM-mode guest function with "svc #id". dynarmic stores
// PC+4 before calling the SVC handler and reloads PC from state afterwards, so the handler can
// return to LR directly: one word is patched, so functions that fall through into each other
// (libgcc's fsub -> fadd) can each be hooked.
void hook_guest(u32 addr, Handler h, const char* name) {
    if (addr & 3) fatal("hook %s: not an ARM-mode function (%08x)", name, addr);
    std::lock_guard lk(thunk_lock);
    init_thunks();
    u32 id = next_id();
    if (id >= kMaxThunks) fatal("out of thunks");
    thunks.push_back({h, name, false, true});
    mem::wr32(addr, 0xEF000000 | id);  // svc #id
}

void register_import(const char* name, Handler h, RecompFn direct) { imports[name] = {h, direct}; }
void register_data(const char* name, u32 a) { data_imports[name] = a; }

u32 import_address(const char* name) {
    if (auto it = data_imports.find(name); it != data_imports.end()) return it->second;
    if (auto it = imports.find(name); it != imports.end())
        return make_thunk(it->second.h, name, !strcmp(name, "qsort"), it->second.direct);
    return 0;
}

std::vector<std::pair<u32, RecompFn>> direct_imports() {
    std::lock_guard lk(thunk_lock);
    std::vector<std::pair<u32, RecompFn>> v;
    for (u32 id = 0; id < thunks.size(); id++)
        if (thunks[id].direct) v.push_back({thunk_area + id * 8, thunks[id].direct});
    return v;
}

u32 import_thunk(const char* name) {
    std::lock_guard lk(thunk_lock);
    for (u32 id = 0; id < thunks.size(); id++)
        if (thunks[id].h && !thunks[id].hook && !strcmp(thunks[id].name, name)) return thunk_area + id * 8;
    return 0;
}

// ---------------------------------------------------------------- guest threads
namespace {
struct GuestThread final : Dynarmic::A32::UserCallbacks {
    std::unique_ptr<Dynarmic::A32::Jit> jit;
    u32 svc = kNoSvc;
    u32 stack_top = 0, stack_base = 0, errno_addr = 0, tid = 0;
    u32 sp_hint = 0;  // see guest_sp_hint()
    int depth = 0;

    explicit GuestThread(u32 id) : tid(id) {
        constexpr u32 kStack = 8u << 20;
        stack_base = mem::g(mem::alloc_aligned(16, kStack));
        stack_top = stack_base + kStack - 64;
        errno_addr = mem::g(mem::calloc(1, 4));
        Dynarmic::A32::UserConfig cfg;
        cfg.callbacks = this;
        cfg.processor_id = id;
        cfg.arch_version = Dynarmic::A32::ArchVersion::v7;  // code is v5TE but shipped on v7 cores
        cfg.fastmem_pointer = 0;                             // identity-mapped guest memory
        cfg.enable_cycle_counting = false;
        cfg.define_unpredictable_behaviour = true;
        cfg.always_little_endian = true;
        cfg.code_cache_size = 64u << 20;
        jit = std::make_unique<Dynarmic::A32::Jit>(cfg);
    }
    ~GuestThread() override {
        jit.reset();
        mem::free(mem::h(stack_base));
        mem::free(mem::h(errno_addr));
    }

    // only reached when fastmem faulted: check before touching the address
    void check(u32 a) {
        if (a < 0x10000 || a >= 0xfff00000)  // null plus or minus a field offset
            fatal("guest null access at %08x: pc=%08x lr=%08x r0=%08x r1=%08x r2=%08x r3=%08x (lib base %08x)", a,
                  jit->Regs()[15], jit->Regs()[14], jit->Regs()[0], jit->Regs()[1], jit->Regs()[2], jit->Regs()[3],
                  g_lib.base);
    }
    template <class T> T rd(u32 a) { check(a); T v; memcpy(&v, mem::h(a), sizeof v); return v; }
    template <class T> void wr(u32 a, T v) { check(a); memcpy(mem::h(a), &v, sizeof v); }
    u8 MemoryRead8(u32 a) override { return rd<u8>(a); }
    u16 MemoryRead16(u32 a) override { return rd<u16>(a); }
    u32 MemoryRead32(u32 a) override { return rd<u32>(a); }
    u64 MemoryRead64(u32 a) override { return rd<u64>(a); }
    void MemoryWrite8(u32 a, u8 v) override { wr(a, v); }
    void MemoryWrite16(u32 a, u16 v) override { wr(a, v); }
    void MemoryWrite32(u32 a, u32 v) override { wr(a, v); }
    void MemoryWrite64(u32 a, u64 v) override { wr(a, v); }
    void InterpreterFallback(u32 pc, size_t) override { fatal("interpreter fallback at %08x", pc); }
    // Leaf imports (most of them: libc, GL) run right here inside the JIT callback; only calls
    // that can re-enter the guest leave Jit::Run first, since Run is not reentrant.
    void CallSVC(u32 swi) override {
        if (swi == kRecompThumbSvc || swi == kRecompArmSvc) {  // translated code runs outside Run
            svc = swi;
            jit->HaltExecution();
            return;
        }
        if (swi < thunks.size() && thunks[swi].h && !thunks[swi].reenters) {
            dispatch(swi);
            return;
        }
        svc = swi;
        jit->HaltExecution();
    }
    void dispatch(u32 swi) {
        const Thunk& t = thunks[swi];
        if (!t.h) fatal("guest called unimplemented %s (lr=%08x)", t.name, jit->Regs()[14]);
        if (g_profile) {
            g_svc_count.fetch_add(1, std::memory_order_relaxed);
            g_svc_hist[swi].fetch_add(1, std::memory_order_relaxed);
        }
        Ctx c{jit->Regs()};
        t.h(c);
        if (t.hook) {
            u32 lr = c.r[14];
            c.r[15] = lr & ~1u;
            jit->SetCpsr((jit->Cpsr() & ~0x20u) | ((lr & 1) << 5));  // Thumb callers come back in Thumb
        } else {
            mem::wr32(errno_addr, errno);
        }
    }
    void ExceptionRaised(u32 pc, Dynarmic::A32::Exception e) override {
        fatal("guest exception %d at pc=%08x lr=%08x", static_cast<int>(e), pc, jit->Regs()[14]);
    }
    void PreCodeTranslationHook(bool, u32 pc, Dynarmic::A32::IREmitter& ir) override;
    void AddTicks(u64) override {}
    u64 GetTicksRemaining() override { return 0; }

    // the JIT reached a translated function's entry: run it natively and return to LR
    void enter_recompiled(bool thumb) {
        auto& r = jit->Regs();
        u32 entry = thumb ? (r[15] - 2) | 1 : r[15] - 4;
        RecompFn f = recomp_lookup(entry);
        if (!f) fatal("no translation at %08x (pc %08x)", entry, r[15]);
        u64 v = f(r[0], r[1], r[2], r[3], r[13], r[14]);
        r[0] = static_cast<u32>(v);
        r[1] = static_cast<u32>(v >> 32);
        u32 lr = r[14];
        r[15] = lr & ~1u;
        jit->SetCpsr((jit->Cpsr() & ~0x20u) | ((lr & 1) << 5));
    }

    void run() {
        for (;;) {
            svc = kNoSvc;
            jit->Run();
            if (svc == kRetSvc) return;
            if (svc == kNoSvc) fatal("jit stopped without svc, pc=%08x", jit->Regs()[15]);
            if (svc == kRecompThumbSvc || svc == kRecompArmSvc) {
                enter_recompiled(svc == kRecompThumbSvc);
                continue;
            }
            dispatch(svc);
        }
    }
};

std::atomic<u32> next_tid{1};
}  // namespace
std::atomic<u64> g_svc_count{0};
bool g_profile;  // adb shell setprop debug.ddport.profile 1: count host calls, log the busiest imports/hooks
std::atomic<u32> g_svc_hist[kMaxThunks];
void log_svc_top() {
    std::vector<std::pair<u32, u32>> v;
    for (u32 i = 0; i < thunks.size(); i++)
        if (u32 n = g_svc_hist[i].exchange(0)) v.push_back({n, i});
    std::sort(v.rbegin(), v.rend());
    for (size_t i = 0; i < v.size() && i < 15; i++) LOGI("  %9u %s", v[i].first, thunks[v[i].second].name);
}
namespace {
thread_local std::unique_ptr<GuestThread> tls_thread;
thread_local u32 tls_preassigned_tid = 0;

GuestThread& cur() {
    if (!tls_thread) {
        u32 id = tls_preassigned_tid ? tls_preassigned_tid : next_tid++;
        tls_thread = std::make_unique<GuestThread>(id);
    }
    return *tls_thread;
}
}  // namespace

u32 guest_errno_addr() { return cur().errno_addr; }
void invalidate_guest_code(u32 addr, u32 len) { cur().jit->InvalidateCacheRange(addr, len); }
u32 guest_thread_id() { return cur().tid; }

u32& guest_sp_hint() { return cur().sp_hint; }

namespace {
// Runs fn in the JIT with r0-r3 and sp as given, saving the state of a JIT run it interrupts.
u64 run_jit(GuestThread& t, u32 fn, const u32* r0_3, u32 sp) {
    auto& jit = *t.jit;
    std::array<u32, 16> regs{};
    std::array<u32, 64> ext{};
    u32 cpsr = 0, fpscr = 0;
    bool nested = t.depth > 0;
    if (nested) {
        regs = jit.Regs();
        ext = jit.ExtRegs();
        cpsr = jit.Cpsr();
        fpscr = jit.Fpscr();
    }
    for (int i = 0; i < 4; i++) jit.Regs()[i] = r0_3[i];
    jit.Regs()[13] = sp;
    jit.Regs()[14] = ret_stub;
    jit.Regs()[15] = fn & ~1u;
    jit.SetCpsr(0x10 | ((fn & 1) << 5));  // user mode, Thumb if bit0
    jit.SetFpscr(0);

    t.depth++;
    t.run();
    t.depth--;
    u64 r = jit.Regs()[0] | (u64(jit.Regs()[1]) << 32);
    if (nested) {
        jit.Regs() = regs;
        jit.ExtRegs() = ext;
        jit.SetCpsr(cpsr);
        jit.SetFpscr(fpscr);
    }
    return r;
}
}  // namespace

u64 call_guest(u32 fn, const u32* args, size_t nargs) {
    GuestThread& t = cur();
    // below whatever guest frames are live: the JIT's, or translated code that called out
    u32 sp = t.depth > 0 ? t.jit->Regs()[13] : t.stack_top;
    if (t.sp_hint && t.sp_hint < sp) sp = t.sp_hint;
    if (sp != t.stack_top) sp = (sp - 256) & ~7u;
    u32 nstack = nargs > 4 ? nargs - 4 : 0;
    sp = (sp - nstack * 4) & ~7u;
    u32 r[4] = {};
    for (u32 i = 0; i < nargs; i++) {
        if (i < 4) r[i] = args[i];
        else mem::wr32(sp + 4 * (i - 4), args[i]);
    }
    if (RecompFn f = recomp_lookup(fn)) return f(r[0], r[1], r[2], r[3], sp, ret_stub);
    return run_jit(t, fn, r, sp);
}

u64 call_guest_exact(u32 fn, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp) {
    u32 r[4] = {r0, r1, r2, r3};
    return run_jit(cur(), fn, r, sp);
}

// The id is the thunk's offset into the thunk area, so translated code reaches an import's handler
// without a lookup.
bool call_import(u32 addr, u32 r0, u32 r1, u32 r2, u32 r3, u32 sp, u32 lr, u64& ret) {
    if (addr - thunk_area >= kMaxThunks * 8 || addr & 7) return false;
    u32 id = (addr - thunk_area) / 8;
    if (id >= thunks.size() || !thunks[id].h) fatal("guest called unimplemented %s", id < thunks.size() ? thunks[id].name : "?");
    const Thunk& th = thunks[id];
    if (g_profile) {
        g_svc_count.fetch_add(1, std::memory_order_relaxed);
        g_svc_hist[id].fetch_add(1, std::memory_order_relaxed);
    }
    std::array<u32, 16> r{r0, r1, r2, r3};
    r[13] = sp;
    r[14] = lr;
    Ctx c{r};
    // the guest's errno is only written when a call fails (as libc does), so most calls skip
    // cur(), an emulated-TLS lookup below API 29
    errno = 0;
    if (th.reenters) {
        // anything the handler calls back into the guest must start below the caller's frame
        u32& hint = cur().sp_hint;
        u32 saved = hint;
        hint = sp;
        th.h(c);
        hint = saved;
    } else {
        th.h(c);
    }
    if (int e = errno) mem::wr32(cur().errno_addr, e);
    ret = r[0] | u64(r[1]) << 32;
    return true;
}

// ---------------------------------------------------------------- pthread for the guest
// Old 32-bit bionic mutex/cond are a single int (zero = statically initialised), so we
// lazily hang a real host object off that word. The host objects live in guest memory
// so the pointer fits in 32 bits.
namespace {
template <class T, class Init>
T* lazy_obj(u32 word, Init init) {
    auto* w = mem::h<std::atomic<u32>>(word);
    u32 v = w->load(std::memory_order_acquire);
    if (v >= 0x10000) return mem::h<T>(v);
    auto* o = static_cast<T*>(mem::alloc_aligned(16, sizeof(T)));
    init(o);
    if (w->compare_exchange_strong(v, mem::g(o))) return o;
    mem::free(o);  // lost the race, use the winner
    return mem::h<T>(v);
}
pthread_mutex_t* host_mutex(u32 m) {
    // ponytail: every guest mutex is recursive (old bionic attrs aren't imported); safe superset
    return lazy_obj<pthread_mutex_t>(m, [](pthread_mutex_t* o) {
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(o, &a);
    });
}
pthread_cond_t* host_cond(u32 c) {
    return lazy_obj<pthread_cond_t>(c, [](pthread_cond_t* o) { pthread_cond_init(o, nullptr); });
}

struct ThreadRec {
    pthread_t host;
    u32 ret = 0;
};
std::mutex threads_lock;
std::map<u32, ThreadRec> threads;

struct StartInfo {
    u32 fn, arg, tid;
};
void* thread_main(void* p) {
    auto* si = static_cast<StartInfo*>(p);
    tls_preassigned_tid = si->tid;
    u32 ret = static_cast<u32>(call_guest(si->fn, {si->arg}));
    {
        std::lock_guard lk(threads_lock);
        threads[si->tid].ret = ret;
    }
    delete si;
    return nullptr;
}

void ts32_to_host(u32 g, timespec* ts) {
    ts->tv_sec = static_cast<s32>(mem::rd32(g));
    ts->tv_nsec = static_cast<s32>(mem::rd32(g + 4));
}
}  // namespace

void init_pthread() {
    register_import("pthread_mutex_init", [](Ctx& c) {
        mem::wr32(c.arg(0), 0);
        host_mutex(c.arg(0));
        c.ret(0);
    });
    register_import("pthread_mutex_destroy", [](Ctx& c) {
        u32 v = mem::rd32(c.arg(0));
        if (v >= 0x10000) {
            pthread_mutex_destroy(mem::h<pthread_mutex_t>(v));
            mem::free(mem::h(v));
        }
        mem::wr32(c.arg(0), 0);
        c.ret(0);
    });
    register_import("pthread_mutex_lock", [](Ctx& c) { c.ret(pthread_mutex_lock(host_mutex(c.arg(0)))); });
    register_import("pthread_mutex_unlock", [](Ctx& c) { c.ret(pthread_mutex_unlock(host_mutex(c.arg(0)))); });
    register_import("pthread_cond_init", [](Ctx& c) {
        mem::wr32(c.arg(0), 0);
        host_cond(c.arg(0));
        c.ret(0);
    });
    register_import("pthread_cond_destroy", [](Ctx& c) {
        u32 v = mem::rd32(c.arg(0));
        if (v >= 0x10000) {
            pthread_cond_destroy(mem::h<pthread_cond_t>(v));
            mem::free(mem::h(v));
        }
        mem::wr32(c.arg(0), 0);
        c.ret(0);
    });
    register_import("pthread_cond_signal", [](Ctx& c) { c.ret(pthread_cond_signal(host_cond(c.arg(0)))); });
    register_import("pthread_cond_broadcast", [](Ctx& c) { c.ret(pthread_cond_broadcast(host_cond(c.arg(0)))); });
    register_import("pthread_cond_wait", [](Ctx& c) {
        c.ret(pthread_cond_wait(host_cond(c.arg(0)), host_mutex(c.arg(1))));
    });
    register_import("pthread_cond_timedwait", [](Ctx& c) {
        timespec ts;
        ts32_to_host(c.arg(2), &ts);
        c.ret(pthread_cond_timedwait(host_cond(c.arg(0)), host_mutex(c.arg(1)), &ts));
    });

    register_import("pthread_key_create", [](Ctx& c) {
        pthread_key_t k;
        int r = pthread_key_create(&k, nullptr);  // ponytail: guest TLS destructors are not run
        mem::wr32(c.arg(0), static_cast<u32>(k));
        c.ret(r);
    });
    IMPORT(pthread_key_delete);
    register_import("pthread_getspecific", [](Ctx& c) {
        c.ret(static_cast<u32>(reinterpret_cast<uintptr_t>(pthread_getspecific(c.arg(0)))));
    });
    register_import("pthread_setspecific", [](Ctx& c) {
        c.ret(pthread_setspecific(c.arg(0), reinterpret_cast<void*>(static_cast<uintptr_t>(c.arg(1)))));
    });

    register_import("pthread_self", [](Ctx& c) { c.ret(guest_thread_id()); });
    register_import("pthread_create", [](Ctx& c) {
        u32 tid = next_tid++;
        auto* si = new StartInfo{c.arg(2), c.arg(3), tid};
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 8u << 20);  // recompiled guest code runs on this stack
        std::lock_guard lk(threads_lock);
        int r = pthread_create(&threads[tid].host, &attr, thread_main, si);
        pthread_attr_destroy(&attr);
        if (r) {
            threads.erase(tid);
            delete si;
        } else {
            mem::wr32(c.arg(0), tid);
        }
        c.ret(r);
    });
    register_import("pthread_join", [](Ctx& c) {
        pthread_t h;
        {
            std::lock_guard lk(threads_lock);
            auto it = threads.find(c.arg(0));
            if (it == threads.end()) return c.ret(ESRCH);
            h = it->second.host;
        }
        int r = pthread_join(h, nullptr);
        std::lock_guard lk(threads_lock);
        if (c.arg(1)) mem::wr32(c.arg(1), threads[c.arg(0)].ret);
        threads.erase(c.arg(0));
        c.ret(r);
    });
    register_import("pthread_detach", [](Ctx& c) {
        std::lock_guard lk(threads_lock);
        auto it = threads.find(c.arg(0));
        if (it == threads.end()) return c.ret(ESRCH);
        c.ret(pthread_detach(it->second.host));
    });

    // old bionic atomics: cmpxchg returns 0 on success, the others return the old value
    register_import("__atomic_cmpxchg", [](Ctx& c) {
        s32 expected = c.arg(0);
        c.ret(!mem::h<std::atomic<s32>>(c.arg(2))->compare_exchange_strong(expected, c.arg(1)));
    });
    register_import("__atomic_swap", [](Ctx& c) { c.ret(mem::h<std::atomic<s32>>(c.arg(1))->exchange(c.arg(0))); });
    register_import("__atomic_inc", [](Ctx& c) { c.ret(mem::h<std::atomic<s32>>(c.arg(0))->fetch_add(1)); });
    register_import("__atomic_dec", [](Ctx& c) { c.ret(mem::h<std::atomic<s32>>(c.arg(0))->fetch_sub(1)); });
}

// ---------------------------------------------------------------- guest profiler
// Every translated guest instruction gets a counter increment prepended (2 memory ops), so this
// is slow and only for finding hot spots: counts are summed per function every 5 s.
namespace {
u32 prof_lo, prof_hi, prof_counters;  // guest code range and one u32 counter per halfword
struct ProfFn {
    u32 lo, hi;
    std::string name;
};
std::vector<ProfFn> prof_fns;
}  // namespace

void GuestThread::PreCodeTranslationHook(bool, u32 pc, Dynarmic::A32::IREmitter& ir) {
    if (!prof_counters || pc < prof_lo || pc >= prof_hi) return;
    auto slot = ir.Imm32(prof_counters + ((pc - prof_lo) >> 1) * 4);
    auto n = ir.ReadMemory32(slot, Dynarmic::IR::AccType::NORMAL);
    ir.WriteMemory32(slot, Dynarmic::IR::U32{ir.Add(n, ir.Imm32(1))}, Dynarmic::IR::AccType::NORMAL);
}

void guest_profile_init(const GuestLib& lib) {
    struct Sym { u32 name, value, size; u8 info, other; u16 shndx; };
    auto* syms = mem::h<Sym>(lib.symtab);
    for (u32 i = 1; i < lib.nsyms; i++) {
        if ((syms[i].info & 0xf) != 2 || !syms[i].size || !syms[i].shndx) continue;  // STT_FUNC
        const char* raw = mem::h<char>(lib.strtab + syms[i].name);
        int st;
        char* dem = abi::__cxa_demangle(raw, nullptr, nullptr, &st);
        u32 lo = lib.base + (syms[i].value & ~1u);
        prof_fns.push_back({lo, lo + syms[i].size, dem ? dem : raw});
        free(dem);
    }
    std::sort(prof_fns.begin(), prof_fns.end(), [](auto& a, auto& b) { return a.lo < b.lo; });
    prof_lo = lib.base;
    prof_hi = lib.code_end;
    prof_counters = mem::g(mem::calloc((prof_hi - prof_lo) / 2, 4));
    LOGI("guest profiler on: %zu functions", prof_fns.size());
}

void log_guest_top() {
    if (!prof_counters) return;
    auto* c = mem::h<u32>(prof_counters);
    std::vector<std::pair<u64, size_t>> per_fn;
    u64 total = 0;
    size_t f = 0;
    for (u32 i = 0, n = (prof_hi - prof_lo) / 2; i < n; i++) {
        u32 v = c[i];
        if (!v) continue;
        c[i] = 0;
        total += v;
        u32 pc = prof_lo + i * 2;
        while (f < prof_fns.size() && prof_fns[f].hi <= pc) f++;
        if (f < prof_fns.size() && prof_fns[f].lo <= pc) {
            if (per_fn.empty() || per_fn.back().second != f) per_fn.push_back({0, f});
            per_fn.back().first += v;
        }
    }
    std::sort(per_fn.rbegin(), per_fn.rend());
    LOGI("guest: %llu instructions in 5 s", (unsigned long long)total);
    for (size_t i = 0; i < per_fn.size() && i < 25; i++)
        LOGI("  %5.2f%% %.150s", 100.0 * per_fn[i].first / total, prof_fns[per_fn[i].second].name.c_str());
}
