#pragma once

#include <string>

#include "nc/NcParser.h"

namespace dure::nc {

// 하이덴하인 대화형(Klartext) 프로그램인지 본다. 보통 확장자가 .h인 파일이다.
// 주석과 빈 줄을 뺀 첫 블록이 "BEGIN PGM"이면 true. (ISO G코드에는 이 블록이 없다.)
bool isHeidenhain(const std::string& text);

// 하이덴하인 대화형 프로그램을 해석한다. 보통은 parseNc, parseNcFile이 형식을 알아보고 대신 부른다.
//
// 결과는 ISO와 같은 NcProgram이다 (공구 끝점의 직선 구간 목록, 단위 mm, 줄 번호는 파일의 실제 줄 번호).
//
// 해석하는 것
//   L          직선. X Y Z (IX IY IZ는 증분), 값은 숫자 또는 Q 파라미터(X+Q5).
//              FMAX가 있는 블록은 급속, 나머지는 절삭 (F 숫자, FQn은 다음 블록에도 유지된다)
//   CC, C      원의 중심과 원호. DR+는 반시계, DR-는 시계 방향. 평면은 CC에 적은 두 축(XY, ZX, YZ).
//              원호는 현의 오차가 kArcChordTolerance 이하인 짧은 직선 여러 개로 나눈다 (모두 같은 줄 번호).
//              나머지 한 축이 함께 움직이면 나선이다
//   CYCL DEF 7 데이텀 이동. 이후의 절대 좌표에 더한다
//   Qn = 값    Q 파라미터에 숫자를 넣는 것 (FN 0: Qn = 값 포함). 계산식은 다루지 않는다
//   TOOL CALL  공구 번호
//   BEGIN PGM ... INCH  좌표를 25.4배 한다
//
// 위치를 모르게 되는 블록: M91, M92(기계 좌표), M140(공구 축 방향으로 후퇴), 값을 모르는 Q 파라미터.
// 그 축의 위치는 다음에 좌표를 받을 때까지 "모름"으로 두고, 세 축을 모두 아는 두 점 사이에서만 구간을 만든다.
// (모르는 위치에서 오는 이동을 엉뚱한 곳에서 출발한 절삭으로 만들지 않기 위해서다.)
//
// 다루지 않아 경고만 남기는 것 (종류마다 한 번)
//   기울인 가공면(PLANE SPATIAL 등의 각이 0이 아님), 좌표 변환 사이클(대칭, 회전, 배율),
//   반경 보정(RL, RR), CR, CT(끝점까지의 직선으로 대체), 극좌표(LP, CP), RND, CHF, APPR, DEP,
//   이동이 들어 있는 레이블의 반복 호출(CALL LBL), 다른 프로그램 호출(CALL PGM)
// 프로그램은 위에서 아래로 한 번만 읽는다. 조건 분기(FN 9~12)와 반복은 따라가지 않는다.
// progress를 주면 해석한 양에 따라 진행 상황을 알린다 (util/Progress.h).
NcParseResult parseHeidenhain(const std::string& text, const util::Progress& progress = {});

// 원호를 직선으로 나눌 때 원호와 현 사이의 최대 거리 (mm)
constexpr double kArcChordTolerance = 0.001;

} // namespace dure::nc
