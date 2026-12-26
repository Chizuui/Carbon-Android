// the frame's two threads told to Android: their priority, and through ADPF (Android 13 on) how long a frame's work took
// against the time it has, from which the system picks their cores and clocks. Without it a thread that sleeps out each
// frame looks idle, and gets a slow core at a low clock just before the frame that needs more
#include <android/performance_hint.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <mutex>
#include <vector>

#include "core/log.h"
#include "d3d/gpu_frame.h"

namespace gpu {

namespace {
constexpr size_t kFrameThreads = 2;  // the title's and the render thread
constexpr int kNice = -8;            // Process.THREAD_PRIORITY_URGENT_DISPLAY

std::mutex g_lock;
std::vector<int32_t> g_threads;

struct Adpf {
    APerformanceHintManager* (*manager)() = nullptr;
    APerformanceHintSession* (*create)(APerformanceHintManager*, const int32_t*, size_t, int64_t) = nullptr;
    int (*target)(APerformanceHintSession*, int64_t) = nullptr;
    int (*report)(APerformanceHintSession*, int64_t) = nullptr;
    APerformanceHintSession* session = nullptr;

    void Open(int64_t target_ns) {
        // by name: the app also runs on Android 10 to 12, whose library has none of them
        void* lib = dlopen("libandroid.so", RTLD_NOW);
        auto load = [lib](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(lib ? dlsym(lib, name) : nullptr);
            return fn != nullptr;
        };
        bool found = load(manager, "APerformanceHint_getManager") && load(create, "APerformanceHint_createSession") &&
                     load(target, "APerformanceHint_updateTargetWorkDuration") &&
                     load(report, "APerformanceHint_reportActualWorkDuration");
        if (APerformanceHintManager* m = found ? manager() : nullptr)
            session = create(m, g_threads.data(), g_threads.size(), target_ns);
        LOGR("hints: ADPF %s", session ? "on" : found ? "not supported by this phone" : "needs Android 13");
    }
};
}  // namespace

void FrameThread() {
    std::lock_guard lock(g_lock);
    int32_t tid = gettid();
    if (setpriority(PRIO_PROCESS, id_t(tid), kNice)) LOGW("hints: thread %d keeps its priority: %s", tid, std::strerror(errno));
    g_threads.push_back(tid);
}

void FrameWork(int64_t work_ns, int64_t target_ns) {
    static Adpf adpf;
    static int64_t last_target = 0;
    // a load or the app coming back is no frame to pick clocks by
    constexpr int64_t kNoFrame = 250'000'000;
    if (work_ns <= 0 || work_ns > kNoFrame) return;
    if (!last_target) {
        std::lock_guard lock(g_lock);
        if (g_threads.size() < kFrameThreads) return;
        adpf.Open(target_ns);
        last_target = target_ns;
    }
    if (!adpf.session) return;
    if (target_ns != last_target) adpf.target(adpf.session, target_ns);
    last_target = target_ns;
    adpf.report(adpf.session, work_ns);
}

}  // namespace gpu
