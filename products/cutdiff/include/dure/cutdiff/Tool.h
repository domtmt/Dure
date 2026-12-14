#pragma once

namespace dure::cutdiff {

enum class ToolType { Ball, Flat, BullNose };

// 공구 정의. 단위 mm. M2에서 공구 하면 Z 계산에 사용.
struct Tool {
    int number{0};
    ToolType type{ToolType::Ball};
    double diameter{0.0};
    double cornerRadius{0.0};  // Ball은 diameter / 2, Flat은 0
    double fluteLength{0.0};
};

}  // namespace dure::cutdiff
