// check_runtime.cpp: the kernel's waits, threads and files and the texture decode checked on the PC, no game needed.
// Prints what fails and returns how many did. Build and run from the repo root, with any clang++:
//   clang++ -std=c++20 -O1 -w -fno-strict-aliasing -msse4.1 -Isdk/runtime -o out/check_runtime.exe
//     sdk/harness/check_runtime.cpp sdk/runtime/gpu/{texture,vertex,shaders}.cpp sdk/runtime/core/log.cpp
//     sdk/runtime/cpu/dispatch.cpp sdk/runtime/kernel/{objects,threads,xboxkrnl,rtl,files,disc,memory,ordinals,crypto}.cpp
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <set>
#include <thread>

#include "../../native/astc.h"
#include "../../native/mem_sig.h"
#include "app/app.h"
#include "gpu/shaders.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xbe/xbe.h"

// what boot.cpp, the host and the recompiled code give the runtime
const X86FuncMapping X86FuncMappings[] = {{0, nullptr}};
const uint32_t X86Continuations[] = {0};
const uint32_t X86CodeBase = 0x11000, X86CodeEnd = 0x12000, X86ImageBase = 0x10000, X86ImageEnd = 0x12000,
               X86EntryPoint = 0x11000, X86KernelThunk = 0;
namespace app {
bool Widescreen() { return true; }
}  // namespace app
namespace kernel {
uint8_t* g_base = nullptr;
const xbe::Image* g_image = nullptr;
std::string g_launch_file;
uint32_t SavedDataAddress() { return 0; }
void SetSavedDataAddress(uint32_t) {}
void Relaunch(const char*) { std::abort(); }
void Shutdown(int code) { std::exit(code); }
const char* ImageExe(std::string) { return nullptr; }
}  // namespace kernel
namespace dispatch {
uint32_t HostThunk(X86Func* fn);
uint32_t KernelThunkAddress(uint32_t ordinal);
}  // namespace dispatch

using namespace kernel;
using Clock = std::chrono::steady_clock;

static std::atomic<int> g_failed{0};
#define CHECK(c)                                                       \
    do {                                                               \
        if (!(c)) g_failed++, std::printf("line %d: %s\n", __LINE__, #c); \
    } while (0)

static double Ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
template <class F>
static bool Within(int ms, F done) {
    for (auto t = Clock::now(); !done();) {
        if (Ms(t) > ms) return false;
        std::this_thread::yield();
    }
    return true;
}

static uint32_t Call(X86Context& ctx, uint32_t ordinal, std::initializer_list<uint32_t> args) {
    return CallGuest(ctx, dispatch::KernelThunkAddress(ordinal), args);
}

static std::atomic<int> g_apcs{0}, g_ran{0};
static void Apc(X86Context& ctx, uint8_t*) { g_apcs++, Return(ctx, 0, 3); }
static void Routine(X86Context& ctx, uint8_t*) { g_ran++, Return(ctx, 7, 1); }
static void Exits(X86Context&, uint8_t*) { g_ran++, ExitThread(9); }

static void Waits() {
    constexpr int kApcs = 20000;
    uint32_t apc = dispatch::HostThunk(Apc);
    std::atomic<Thread*> waiter{nullptr};
    std::atomic<int> woken{0};
    StartHostThread("waiter", [&](X86Context&) {
        waiter = Current();
        // INT64_MIN is XAPI's INFINITE: it must not come back on its own
        while (woken < kApcs)
            if (uint32_t st = Wait({}, false, INT64_MIN, true); st == 0xC0) woken = g_apcs.load();
            else { CHECK(st == 0xC0); break; }
        waiter = nullptr;
    });
    CHECK(Within(2000, [&] { return waiter.load() != nullptr; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(waiter.load() && !woken);
    // each alone, so that no later APC covers for one whose wake was lost
    for (int i = 1; i <= kApcs && waiter.load(); i++) {
        QueueApc(*waiter.load(), apc, 0, 0, 0);
        if (!Within(1000, [&] { return woken >= i || !waiter.load(); })) {
            std::printf("APC %d never woke its thread\n", i);
            g_failed++;
            std::_Exit(g_failed);  // the thread cannot be ended
        }
    }
    CHECK(Within(2000, [&] { return !waiter.load(); }));
}

static void Threads(X86Context& ctx) {
    // three times the threads the stack range has room for at once
    constexpr int kThreads = 3000;
    std::set<uint32_t> stacks;
    for (int i = 0; i < kThreads; i++) {
        ThreadRef t = CreateThread(0x40000, 0x100, 0, dispatch::HostThunk(i & 1 ? Exits : Routine), 0, false);
        CHECK(t->stack_top && t->kpcr);
        stacks.insert(t->stack_top);
        StartThread(t);
        CHECK(Wait({t}, false, -10000ll * 5000, false) == 0);
        CHECK(t->exit_code == (i & 1 ? 9u : 7u));
        if (g_failed) return;
    }
    CHECK(g_ran == kThreads);
    CHECK(stacks.size() < 32);

    uint32_t dpc = mem::AllocSystem(0x20), due = mem::AllocSystem(8);
    std::memset(HostPtr(dpc), 0, 0x20);
    CHECK(QueueDpc(dpc, 0, 0) && !QueueDpc(dpc, 0, 0));
    RemoveDpc(dpc);
    CHECK(!RemoveDpc(dpc));

    W64(due, uint64_t(-30000));  // 3 ms
    for (uint32_t alertable = 0; alertable < 2; alertable++) {
        auto at = Clock::now();
        CHECK(Call(ctx, 99, {0, alertable, due}) == 0);
        CHECK(Ms(at) >= 3);
    }
}

static void Files(X86Context& ctx) {
    namespace fs = std::filesystem;
    fs::path root = fs::temp_directory_path() / "xbe_check_runtime", e = root / "E";
    fs::remove_all(root);
    MountDefaults((root / "D").string(), root.string());
    uint32_t g = mem::AllocSystem(0x1000), handle = g, iosb = g + 8, attrs = g + 0x10, str = g + 0x20, text = g + 0x100,
             data = g + 0x300;
    auto name = [&](const char* n) {
        std::string s = std::string("\\Device\\Harddisk0\\Partition1\\") + n;
        std::memcpy(HostPtr(text), s.c_str(), s.size() + 1);
        W32(str, uint32_t(s.size()) * 0x10001);
        W32(str + 4, text);
        W32(attrs, 0), W32(attrs + 4, str), W32(attrs + 8, 0);
    };
    auto create = [&](const char* n, uint32_t disposition, uint32_t options) {
        name(n);
        return Call(ctx, 190, {handle, 0, attrs, iosb, 0, 0, 0, disposition, options});
    };
    auto open = [&](const char* n, uint32_t options) {
        name(n);
        return Call(ctx, 202, {handle, 0, attrs, iosb, 0, options});
    };
    CHECK(create("save", 2, 0x40) == 0);
    std::memset(HostPtr(data), 0x5A, 100);
    CHECK(Call(ctx, 236, {R32(handle), 0, 0, 0, iosb, data, 100, 0}) == 0);
    CHECK(fs::file_size(e / "save") == 100);  // on the disk before the close
    // replaced only when asked
    uint32_t saved = R32(handle);
    CHECK(create("other", 2, 0x40) == 0);
    Call(ctx, 187, {R32(handle)});
    name("other");
    uint32_t info = g + 0x400;
    W32(info, 0), W32(info + 4, 0), W32(info + 8, R32(str)), W32(info + 12, text);
    CHECK(Call(ctx, 226, {saved, iosb, info, 16, 10}) == 0xC0000035);
    CHECK(fs::file_size(e / "save") == 100);
    Call(ctx, 187, {saved});

    CHECK(open("save", 1) == 0xC0000103);      // a file, asked for as a directory
    CHECK(create("dir", 2, 1) == 0);
    Call(ctx, 187, {R32(handle)});
    CHECK(open("dir", 0x40) == 0xC00000BA);    // the other way round
    CHECK(open("other", 0x1040) == 0);         // FILE_DELETE_ON_CLOSE
    Call(ctx, 187, {R32(handle)});
    CHECK(!fs::exists(e / "other"));

    // an entry the buffer had no room for is given again
    CHECK(open("", 1) == 0);
    uint32_t h = R32(handle), out = g + 0x500;
    auto next = [&](uint32_t len) { return Call(ctx, 207, {h, 0, 0, 0, iosb, out, len, 1, 0, 0}); };
    CHECK(next(0x41) == 0xC0000023);
    CHECK(next(0x100) == 0 && R32(out + 0x3C) == 3 && !std::memcmp(HostPtr(out + 0x40), "dir", 3));
    CHECK(next(0x100) == 0 && R32(out + 0x3C) == 4);
    CHECK(next(0x100) == 0x80000006);
    Call(ctx, 187, {h});
    std::error_code ec;
    fs::remove_all(root, ec);
}

static void Textures() {
    using namespace gpu;
    CHECK(TypeBytes(0x72) == 12 && TypeBytes(0x32) == 12 && TypeBytes(0x40) == 4 && TypeBytes(0x16) == 4);
    CHECK(Format(0x0C).host == Host::BC1 && Format(0x41).bits == 32 && !Format(0x00).compressed);
    CHECK(Format(0x08).host == Host::None && Format(0x100).host == Host::None && Format(~0u).host == Host::None);
    std::vector<uint8_t> guest(1 << 20);
    uint32_t r = 1;
    for (uint8_t& b : guest) b = uint8_t((r = r * 1664525 + 1013904223) >> 24);
    // A8R8G8B8's own path against A8B8G8R8's, texel by texel: the same bytes with red and blue changed over
    struct { uint32_t argb, xrgb, abgr; bool linear; } kinds[] = {{0x06, 0x07, 0x3A, false}, {0x12, 0x1E, 0x3F, true}};
    struct { uint32_t w, h, d; bool cube; } sizes[] = {{1, 1, 1}, {64, 64, 1}, {128, 16, 1}, {4, 32, 1}, {16, 8, 4}, {32, 32, 1, true}};
    for (auto& k : kinds)
        for (auto& s : sizes) {
            if (k.linear && (s.d > 1 || s.cube)) continue;
            TextureDesc t;
            t.width = s.w, t.height = s.h, t.depth = s.d, t.cube = s.cube, t.linear = k.linear;
            t.levels = k.linear ? 1 : 3, t.pitch = k.linear ? s.w * 4 + 64 : 0;
            for (uint32_t level = 0; level < t.levels; level++)
                for (uint32_t face = 0; face < (s.cube ? 6u : 1u); face++) {
                    std::vector<uint8_t> a, x, b;
                    uint32_t pa, px, pb;
                    t.format = k.argb, DecodeLevel(t, level, face, guest.data(), nullptr, a, pa);
                    t.format = k.xrgb, DecodeLevel(t, level, face, guest.data(), nullptr, x, px);
                    t.format = k.abgr, DecodeLevel(t, level, face, guest.data(), nullptr, b, pb);
                    bool same = !a.empty() && a.size() == b.size() && a.size() == x.size() && pa == pb && pa == px;
                    for (size_t i = 0; same && i < a.size(); i += 4)
                        same = a[i] == b[i + 2] && a[i + 1] == b[i + 1] && a[i + 2] == b[i] && a[i + 3] == b[i + 3] &&
                               !std::memcmp(&a[i], &x[i], 3) && x[i + 3] == 255;
                    CHECK(same);
                }
        }
}

// DXT1 to ASTC: no decoder here, so the sum of blocks a phone's GPU (Mali) decoded to within 2 of 255 of DXT1's colours
static void Astc() {
    uint32_t seed = 7, sum = 2166136261u;
    auto next = [&] { return seed = seed * 1664525 + 1013904223, seed >> 16; };
    for (int i = 0; i < 65536; i++) {
        uint8_t in[8], out[16];
        for (int j = 0; j < 8; j += 2) in[j] = uint8_t(next()), in[j + 1] = uint8_t(next());
        if (i % 7 == 0) in[2] = in[0], in[3] = in[1];
        if (astc::HasCutout(in, 8)) in[4] = in[5] = in[6] = in[7] = uint8_t(i % 2 ? 0x24 : 0x91);
        astc::FromDxt1(in, out);
        for (uint8_t b : out) sum = (sum ^ b) * 16777619u;
    }
    CHECK(sum == 0x833329F8u);
    const uint8_t cutout[8] = {0, 0, 1, 0, 3}, opaque[8] = {1, 0, 0, 0, 3};
    CHECK(astc::HasCutout(cutout, 8) && !astc::HasCutout(opaque, 8));
}

// a texture's signature: any byte changed, or the length, gives another
static void Signature() {
    if (!sig::HasCrc()) return;
    auto of = [](const std::vector<uint8_t>& v) {
        sig::Lanes l;
        sig::Add(l, v.data(), v.size());
        return sig::Finish(l, uint32_t(v.size()));
    };
    std::set<uint64_t> seen;
    size_t made = 0;
    for (size_t n : {1, 31, 32, 33, 200, 4096}) {
        std::vector<uint8_t> v(n);
        for (size_t i = 0; i < n; i++) v[i] = uint8_t(i * 7);
        seen.insert(of(v)), made++;
        for (size_t i = 0; i < n; i++) v[i] ^= 1, seen.insert(of(v)), made++, v[i] ^= 1;
    }
    CHECK(seen.size() == made);
}

// paused, every clock the title reads stands still, and goes on from there
static void StoppedClock() {
    using std::this_thread::sleep_for;
    int64_t a = GuestClockNs();
    PauseGuestClock(true);
    PauseGuestClock(true);
    int64_t b = GuestClockNs();
    uint64_t t = x86_rdtsc();
    sleep_for(std::chrono::milliseconds(200));
    CHECK(a >= 0 && b >= a && GuestClockNs() == b && x86_rdtsc() == t);
    PauseGuestClock(false);
    PauseGuestClock(false);
    int64_t c = GuestClockNs();
    CHECK(c >= b && c - b < 100'000'000);
    sleep_for(std::chrono::milliseconds(20));
    CHECK(GuestClockNs() - c >= 20'000'000);
}

int main() {
    if (!mem::Init()) return std::puts("no guest memory"), 1;
    g_base = mem::Base();
    InitKernelData();
    Textures();
    Astc();
    Signature();
    StoppedClock();
    Waits();
    std::atomic<bool> done{false};
    StartHostThread("checks", [&](X86Context& ctx) {
        Files(ctx);
        Threads(ctx);
        done = true;
    });
    if (!Within(60000, [&] { return done.load(); })) g_failed++, std::puts("the checks hang");
    std::puts(g_failed ? "FAILED" : "all passed");
    std::fflush(stdout);
    std::_Exit(g_failed);
}
