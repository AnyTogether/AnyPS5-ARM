#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTTHREAD_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTTHREAD_HPP

#include <cstddef>
#include <exception>
#include <functional>
#include <thread>
#include <stop_token>
#include <tuple>
#include <type_traits>
#include <utility>

#ifndef _WIN32
#include <pthread.h>
#endif

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <immintrin.h>
#define ANYPS5_HOST_HAS_MXCSR 1
#endif

namespace Libc {

inline void SetHostMxcsr() {
#ifdef ANYPS5_HOST_HAS_MXCSR
    _mm_setcsr(0x1f80u);
#endif
}

template<class Function, class... Arguments>
std::thread StartHostThread(Function&& function, Arguments&&... arguments) {
    return std::thread([task = std::decay_t<Function>(std::forward<Function>(function)), values = std::tuple<std::decay_t<Arguments>...>(std::forward<Arguments>(arguments)...)]() mutable {
        SetHostMxcsr();
        std::apply(std::move(task), std::move(values));
    });
}

struct LargeStackRun {
    std::function<void()> work;
    std::exception_ptr error;
};

inline void RunLargeStackWork(LargeStackRun& run) {
    SetHostMxcsr();
    try {
        run.work();
    } catch (...) {
        run.error = std::current_exception();
    }
}

#ifndef _WIN32
inline void* LargeStackEntry(void* argument) {
    RunLargeStackWork(*static_cast<LargeStackRun*>(argument));
    return nullptr;
}
#endif

inline void RunOnLargeStack(std::size_t stackBytes, std::function<void()> work) {
    LargeStackRun run{std::move(work), nullptr};
#ifdef _WIN32
    static_cast<void>(stackBytes);
    run.work();
    return;
#else
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, stackBytes);
    pthread_t thread;
    const bool started = pthread_create(&thread, &attributes, &LargeStackEntry, &run) == 0;
    pthread_attr_destroy(&attributes);
    if (!started) {
        run.work();
        return;
    }
    pthread_join(thread, nullptr);
#endif
    if (run.error != nullptr) std::rethrow_exception(run.error);
}

template<class Function, class... Arguments>
std::jthread StartHostJThread(Function&& function, Arguments&&... arguments) {
    return std::jthread([task = std::decay_t<Function>(std::forward<Function>(function)), values = std::tuple<std::decay_t<Arguments>...>(std::forward<Arguments>(arguments)...)](std::stop_token token) mutable {
        SetHostMxcsr();
        if constexpr (std::is_invocable_v<std::decay_t<Function>, std::stop_token, std::decay_t<Arguments>...>) {
            std::apply(std::move(task), std::tuple_cat(std::tuple<std::stop_token>(std::move(token)), std::move(values)));
        } else {
            std::apply(std::move(task), std::move(values));
        }
    });
}

}

#endif