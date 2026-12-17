#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <thread>
#include <vector>

namespace dure::util {

// 한 번에 쓸 스레드 수: CPU의 논리 코어 수 (알 수 없으면 1)
inline std::size_t threadCount() {
    return (std::max)(static_cast<std::size_t>(std::thread::hardware_concurrency()),
                      static_cast<std::size_t>(1));
}

// work(0), work(1), ..., work(count - 1)을 여러 스레드에 나누어 부르고, 모두 끝나면 돌아온다.
// 어느 스레드가 어느 번호를 맡을지는 정해져 있지 않다. 먼저 끝난 스레드가 다음 번호를 가져간다.
// 따라서 work는 서로 다른 번호끼리 같은 메모리에 쓰지 않아야 한다.
// work가 예외를 던지면 남은 번호는 건너뛰고, 처음 잡힌 예외를 부른 쪽에 다시 던진다.
// count가 1 이하이면 스레드를 만들지 않고 부른 스레드에서 바로 실행한다.
template <typename Work>
void parallelFor(std::size_t count, Work&& work) {
    if (count == 0) return;
    const std::size_t threads = (std::min)(count, threadCount());
    if (threads <= 1) {
        for (std::size_t i = 0; i < count; ++i) work(i);
        return;
    }

    std::atomic<std::size_t> next{ 0 };
    std::atomic<bool> failed{ false };
    std::exception_ptr error; // failed를 처음 true로 바꾼 스레드만 쓴다
    const auto run = [&] {
        for (;;) {
            const std::size_t i = next.fetch_add(1);
            if (i >= count || failed.load()) return;
            try {
                work(i);
            } catch (...) {
                if (!failed.exchange(true)) error = std::current_exception();
                return;
            }
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(threads - 1);
    for (std::size_t t = 0; t + 1 < threads; ++t) pool.emplace_back(run);
    run(); // 부른 스레드도 함께 일한다
    for (std::thread& t : pool) t.join();
    if (error) std::rethrow_exception(error);
}

} // namespace dure::util
