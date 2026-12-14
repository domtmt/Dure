# Dure

검증 소프트웨어를 구매하기 어려운 소규모 가공 업체를 위한 무료 가공 검증 도구.

두레는 마을 사람들이 일손을 모아 서로 돕던 공동 작업 조직을 뜻한다.

Created by Shin Dongjin

## 구성

| 경로 | 내용 |
|---|---|
| engine/geom | 벡터, AABB, 삼각형 Mesh. 가공 개념을 넣지 않는 순수 기하 |
| engine/io | STL 읽기 (ASCII, Binary) |
| products/cutdiff | 가공 검증 제품. 공구, NC 해석, 명령행 프로그램 |
| tests | 단위 테스트 |
| samples | 공개 가능한 예제 STL, NC |
| docs/devlog | 학습과 개발 기록 |

의존 방향은 engine, products, app 순의 한 방향만 허용한다.

## 빌드 (Visual Studio 2022 이상)

1. `Dure.sln`을 Visual Studio로 연다
2. 구성(Debug 또는 Release)과 플랫폼 x64를 고르고 솔루션 빌드 (Ctrl+Shift+B)
3. `dure_tests`를 시작 프로젝트로 지정해 실행하면 단위 테스트가 돈다

| 프로젝트 | 종류 | 내용 |
|---|---|---|
| dure_engine | 정적 라이브러리 | engine/geom, engine/io |
| dure_cutdiff | 정적 라이브러리 | products/cutdiff의 NC 파서, 공구 |
| cutdiff | 콘솔 앱 | products/cutdiff/app_cli |
| dure_tests | 콘솔 앱 | tests |

모든 프로젝트가 공유하는 설정(C++20, 경고 수준, /utf-8, 출력 폴더)은 루트의 `Dure.props`에 있다.
결과물은 `build/x64/<구성>/`에 생긴다.

명령행 빌드 (Developer PowerShell)

```
msbuild Dure.sln -m -p:Configuration=Debug -p:Platform=x64
build\x64\Debug\dure_tests.exe
```

## 실행

```
build\x64\Debug\cutdiff.exe samples\cube.stl samples\sample.nc
```

## 규약

| 항목 | 기준 |
|---|---|
| 단위 | mm |
| 좌표계 | NC 공작물 좌표, Z 상향 |
| 실수형 | 엔진은 double, GPU는 타일 원점 기준 float |
| NC 라인 | 모든 구간에 원본 파일의 줄 번호(1부터) 유지 |
| 네임스페이스 | `dure::geom`, `dure::io`, `dure::cutdiff` |

## 진행 단계

| 단계 | 목표 | 상태 |
|---|---|---|
| M0 | 저장소, 솔루션, 테스트 골격 | 완료 |
| M1 | STL 로더, NC 파서 (G00, G01, G90, G91) | 완료 |
| M2 | CPU Z-map, 볼 엔드밀, 편차 계산 | 예정 |
| M3 | Vulkan 초기화, Mesh 뷰어 | 예정 |
| M4 | GPU Z-map 패스 (깊이 + NC 라인 ID) | 예정 |
| M5 | MFC 화면 결합, 편차 색상, NC 라인 조회 | 예정 |
| M6 | 타일 분할, 평 엔드밀과 불노즈, 원호 | 예정 |

## 알려진 제한 (M1)

- G02, G03 원호는 끝점까지의 직선으로 대체하고 경고를 남긴다.
- 공구 보정(G41, G42, G43), 좌표계 선택(G54~G59), 서브프로그램, 매크로는 해석하지 않는다.

## 면책

본 프로그램은 참고용 사전 검증 도구이다. 가공 전 최종 판단과 그 결과에 대한 책임은 사용자에게 있다.

## 라이선스

미확정. 공개 전 LICENSE 파일을 추가한다 (후보: Apache License 2.0).
