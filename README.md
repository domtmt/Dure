# Dure

검증 소프트웨어를 구매하기 어려운 소규모 가공 업체를 위한 무료 가공 검증 도구.

두레는 마을 사람들이 일손을 모아 서로 돕던 공동 작업 조직을 뜻한다.

Created by Shin Dongjin

## 구성

| 경로 | 내용 |
|---|---|
| DureEngine/geom | 벡터, AABB, 삼각형 Mesh. 가공 개념을 넣지 않는 순수 기하 |
| DureEngine/io | STL 읽기 (ASCII, Binary) |
| DureEngine/nc | 공구, NC 프로그램, NC 해석 |
| DureEngine/zmap | 덱셀(Z-map) 격자, 소재 초기화, 설계 Z-map, 볼 엔드밀 절삭 |
| DureEngine/verify | 편차 계산, 과삭과 미삭 영역 묶기 |
| CutDiffCli | 명령행 검증 프로그램 |
| DureViewer | 검증 결과 뷰어 (Win32 창 + Vulkan 1.3) |
| DureTests | 단위 테스트 |
| samples | 공개 가능한 예제 STL, NC |
| docs/design.md | 계산 방식과 뷰어 설계 |
| docs/architecture.png | 전체 구성도 (원본은 architecture.svg) |
| docs/devlog | 학습과 개발 기록 |

엔진(DureEngine)에는 화면, 창, GPU 코드를 넣지 않는다. 실행 프로젝트가 엔진을 참조하는 한 방향만 허용한다.

## 빌드 (Visual Studio 2026)

1. `Dure.slnx`를 Visual Studio로 연다
2. 구성(Debug 또는 Release)과 플랫폼 x64를 고르고 솔루션 빌드 (Ctrl+Shift+B)
3. `DureTests`를 시작 프로젝트로 지정해 실행하면 단위 테스트가 돈다

| 프로젝트 | 종류 | 내용 |
|---|---|---|
| DureEngine | 정적 라이브러리 | geom, io, nc, zmap, verify |
| CutDiffCli | 콘솔 앱 | 명령행 검증 |
| DureViewer | 콘솔 앱 (창 포함) | 뷰어. 빌드에 Vulkan SDK(`VULKAN_SDK` 환경 변수)가 필요하다 |
| DureTests | 콘솔 앱 | 단위 테스트 |

공통 설정(C++20, 경고 수준 4, /utf-8, NOMINMAX)은 각 프로젝트 파일에 들어 있다.
결과물은 `x64/<구성>/`에 생긴다.

명령행 빌드 (Developer PowerShell)

```
msbuild Dure.slnx -m -p:Configuration=Debug -p:Platform=x64
x64\Debug\DureTests.exe
```

## 실행

```
x64\Debug\CutDiffCli.exe samples\cube.stl samples\sample.nc
x64\Debug\CutDiffCli.exe samples\cube.stl samples\sample.nc --tool ball:6 --cell 0.05 --stock 1 --tol 0.01
x64\Debug\DureViewer.exe samples\cube.stl samples\sample.nc --verify
```

| 옵션 (CutDiffCli) | 뜻 | 기본값 |
|---|---|---|
| --tool ball:<지름> | 볼 엔드밀 지름 (mm). 지정해야 검증을 실행한다 | 없음 |
| --cell | 격자 간격 (mm) | 0.1 |
| --stock | 설계 최상단 위로 남긴 소재 두께 (mm) | 1 |
| --tol | 과삭, 미삭으로 세는 기준 (mm) | 0.01 |

과삭 영역마다 최대 편차의 크기, 위치, 그 자리를 마지막으로 깎은 NC 줄 번호가 나온다.
예제는 20행의 의도된 0.2 mm 과삭과, 2 mm 간격 R3 볼이 남기는 골 높이 0.172 mm를 보고한다.

뷰어의 조작법과 메뉴는 `docs/design.md`의 4장에 있다.

## 규약

| 항목 | 기준 |
|---|---|
| 단위 | mm |
| 좌표계 | NC 공작물 좌표, Z 상향 |
| 실수형 | 엔진은 double, GPU는 타일 원점 기준 float |
| NC 라인 | 모든 구간에 원본 파일의 줄 번호(1부터) 유지 |
| 네임스페이스 | `dure::geom`, `dure::io`, `dure::nc`, `dure::zmap`, `dure::verify`, 뷰어는 `dure::viewer` |
| 편차 | 가공 후 소재 Z - 설계 Z. 음수는 과삭, 양수는 미삭 |

## 진행 단계

| 단계 | 목표 | 상태 |
|---|---|---|
| M0 | 저장소, 솔루션, 테스트 골격 | 완료 |
| M1 | STL 로더, NC 파서 (G00, G01, G90, G91) | 완료 |
| M2 | CPU Z-map, 볼 엔드밀, 편차 계산 | 완료 |
| M3 | Vulkan 초기화, 뷰어 (메뉴, 편차 색, NC 줄 레이블, CATIA 방식 조작) | 완료 |
| M4 | GPU Z-map 패스 (깊이 + NC 라인 ID) | 예정 |
| M5 | 검증 조건 설정 화면, NC 라인 조회 | 예정 |
| M6 | 타일 분할, 평 엔드밀과 불노즈, 원호 | 예정 |

## 알려진 제한 (M2)

- G02, G03 원호는 끝점까지의 직선으로 대체하고 경고를 남긴다.
- 공구 보정(G41, G42, G43), 좌표계 선택(G54~G59), 서브프로그램, 매크로는 해석하지 않는다.
- 공구는 볼 엔드밀 하나만 다룬다. NC의 T 번호는 구간에 기록하지만 공구 교환은 반영하지 않는다.
- 편차는 Z 방향 차이다. 급경사면에서는 면의 법선 방향 거리보다 크게 나온다.
- Z-map은 위에서 보이는 면만 다룬다. 언더컷과 수직 벽 자체는 검사하지 않는다.
- 급속 이동(G00)은 소재를 깎지 않으며, 급속 이동과 소재의 충돌은 검사하지 않는다.
- 소재는 설계의 XY 범위를 덮고 윗면이 평평한 블록으로 가정한다.

## 면책

본 프로그램은 참고용 사전 검증 도구이다. 가공 전 최종 판단과 그 결과에 대한 책임은 사용자에게 있다.

## 라이선스

미확정. 공개 전 LICENSE 파일을 추가한다 (후보: Apache License 2.0).

뷰어에 포함된 글꼴 Pretendard는 SIL Open Font License 1.1을 따른다 (`DureViewer/assets/fonts/Pretendard-LICENSE.txt`).
