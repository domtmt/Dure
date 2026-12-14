#pragma once

namespace dure::nc {

// 공구 종류
enum class ToolType {
    Ball,     // 볼 엔드밀
    Flat,     // 평 엔드밀
    BullNose, // 코너 반경 엔드밀
};

// 공구 정의. 길이 단위는 mm.
struct Tool {
    int number = 0;                // 공구 번호 (T 지령)
    ToolType type = ToolType::Ball;
    double diameter = 0.0;         // 지름
    double cornerRadius = 0.0;     // 코너 반경 (볼은 지름의 절반)
    double fluteLength = 0.0;      // 날 길이

    double radius() const { return diameter * 0.5; }
};

} // namespace dure::nc
