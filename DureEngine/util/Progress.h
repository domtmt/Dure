#pragma once

#include <functional>
#include <stdexcept>

namespace dure::util {

// 오래 걸리는 일(파일 읽기, NC 해석)의 진행 상황을 받는 함수. fraction은 끝난 비율(0~1)이고 줄어들지 않는다.
// 일을 하는 스레드에서 불린다. false를 돌려주면 일을 그만두고 Canceled를 던진다.
// 비어 있으면(기본값) 알리지 않는다.
using Progress = std::function<bool(double fraction)>;

// Progress가 false를 돌려주어 일을 그만두었음을 알리는 예외
struct Canceled : std::runtime_error {
    Canceled() : std::runtime_error("canceled") {}
};

// 진행 상황을 알리고, 그만두라는 답을 받으면 Canceled를 던진다.
inline void report(const Progress& progress, double fraction) {
    if (progress && !progress(fraction)) throw Canceled();
}

} // namespace dure::util
