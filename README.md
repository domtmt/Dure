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
| DureCad/cad | STEP, IGES 읽기 (OpenCASCADE로 곡면을 삼각형으로 변환), 확장자에 맞는 리더 선택 |
| CutDiffCli | 명령행 검증 프로그램 |
| DureViewer | 검증 결과 뷰어 (Win32 창 + Vulkan 1.3) |
| DureTests | 단위 테스트 |
| samples | 공개 가능한 예제 STL, STEP, IGES, NC (ISO `sample.nc`, 하이덴하인 `sample.h`) |
| vcpkg.json, vcpkg-configuration.json | 외부 라이브러리 목록과 버전 기준점 (vcpkg) |
| docs/design.md | 계산 방식과 뷰어 설계 |
| docs/architecture.png | 전체 구성도 (원본은 architecture.svg) |
| docs/devlog | 학습과 개발 기록 |

엔진(DureEngine)에는 화면, 창, GPU 코드와 외부 라이브러리를 넣지 않는다. 실행 프로젝트가 엔진을 참조하는 한 방향만 허용한다.
외부 라이브러리(OpenCASCADE)가 필요한 코드는 DureCad에만 둔다. DureCad는 엔진을 참조하고, 엔진은 DureCad를 모른다.

## 빌드 (Visual Studio 2026)

1. PC에서 한 번만: Developer PowerShell에서 `vcpkg integrate install`을 실행한다 (vcpkg는 Visual Studio에 들어 있다)
2. `Dure.slnx`를 Visual Studio로 연다
3. 구성(Debug 또는 Release)과 플랫폼 x64를 고르고 솔루션 빌드 (Ctrl+Shift+B)
4. `DureTests`를 시작 프로젝트로 지정해 실행하면 단위 테스트가 돈다

첫 빌드에서는 vcpkg가 `vcpkg.json`에 적힌 OpenCASCADE를 내려받아 빌드한다. 인터넷 연결이 필요하고 수십 분이 걸린다.
결과는 `vcpkg_installed/` 폴더(git에 올리지 않음)에 생기고, 그다음 빌드부터는 다시 만들지 않는다.
실행에 필요한 OpenCASCADE DLL은 DureCad를 빌드할 때 실행 파일 옆(`x64/<구성>/`)으로 복사된다.
vcpkg의 DLL 자동 복사는 실행 프로젝트들이 출력 폴더를 함께 쓰면 DLL이 지워지는 문제가 있어 꺼 두었다.

| 프로젝트 | 종류 | 내용 |
|---|---|---|
| DureEngine | 정적 라이브러리 | geom, io, nc, zmap, verify |
| DureCad | 정적 라이브러리 | cad. STEP, IGES 읽기. OpenCASCADE(vcpkg) 사용 |
| CutDiffCli | 콘솔 앱 | 명령행 검증 |
| DureViewer | 콘솔 앱 (창 포함) | 뷰어. 빌드에 Vulkan SDK(`VULKAN_SDK` 환경 변수)가 필요하다 |
| DureTests | 콘솔 앱 | 단위 테스트 (엔진과 DureCad) |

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
x64\Debug\DureViewer.exe samples\cube.stl samples\sample.nc samples\sample.h
x64\Debug\CutDiffCli.exe samples\cube.step samples\sample.nc --tool ball:6
x64\Debug\CutDiffCli.exe samples\cube.stl samples\sample.h --tool ball:6
x64\Debug\DureViewer.exe samples\dome.step
```

설계 형상은 확장자로 형식을 판단한다: `.stl`, `.stp`, `.step`, `.igs`, `.iges` (대소문자 구분 없음).

| 옵션 (CutDiffCli) | 뜻 | 기본값 |
|---|---|---|
| --tool ball:<지름> | 볼 엔드밀 지름 (mm). 지정해야 검증을 실행한다 | 없음 |
| --cell | 격자 간격 (mm) | 0.1 |
| --stock | 설계 최상단 위로 남긴 소재 두께 (mm) | 1 |
| --tol | 과삭, 미삭으로 세는 기준 (mm) | 0.01 |
| --chord | STEP, IGES 곡면을 삼각형으로 나눌 때 곡면과 삼각형 사이의 최대 거리 (mm) | 0.001 |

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
| 네임스페이스 | `dure::geom`, `dure::io`, `dure::nc`, `dure::zmap`, `dure::verify`, CAD 리더는 `dure::cad`, 뷰어는 `dure::viewer` |
| 편차 | 가공 후 소재 Z - 설계 Z. 음수는 과삭, 양수는 미삭. 공구가 지나지 않은 곳은 미절삭으로 따로 분류한다 |

## 진행 단계

| 단계 | 목표 | 상태 |
|---|---|---|
| M0 | 저장소, 솔루션, 테스트 골격 | 완료 |
| M1 | STL 로더, NC 파서 (ISO: G00, G01, G90, G91 / 하이덴하인 대화형: L, CC, C) | 완료 |
| M2 | CPU Z-map, 볼 엔드밀, 편차 계산 | 완료 |
| M3 | Vulkan 초기화, 뷰어 (메뉴, 편차 색, NC 줄 레이블, CATIA 방식 조작) | 완료 |
| M4 | GPU Z-map 패스 (깊이 + NC 라인 ID) | 예정 |
| M5 | 검증 조건 설정 화면, NC 라인 조회 | 예정 |
| M6 | 타일 분할, 평 엔드밀과 불노즈, 원호 | 예정 |

## 알려진 제한 (M2)

- NC 형식은 내용으로 판별한다. 첫 블록이 `BEGIN PGM`이면 하이덴하인 대화형, 아니면 ISO G코드다.
- ISO: G02, G03 원호는 끝점까지의 직선으로 대체하고 경고를 남긴다.
- 하이덴하인: `L`, `CC` + `C` 원호(0.001 mm 오차의 직선으로 분할), `CYCL DEF 7` 데이텀 이동, 숫자를 넣은 Q 파라미터, `TOOL CALL`을 해석한다.
  기울인 가공면(`PLANE SPATIAL`의 각이 0이 아닌 3+2축 가공), 반경 보정(RL, RR), 레이블 반복과 조건 분기, 좌표 변환 사이클은 해석하지 않고 경고를 남긴다.
  `FMAX`가 붙은 블록만 급속으로 본다. `M91`(기계 좌표) 블록은 위치를 알 수 없으므로 그 축을 다시 지정할 때까지 구간을 만들지 않는다.
- 공구 보정(G41, G42, G43), 좌표계 선택(G54~G59), 서브프로그램, 매크로는 해석하지 않는다.
- 공구는 볼 엔드밀 하나만 다룬다. NC의 T 번호는 구간에 기록하지만 공구 교환은 반영하지 않는다.
- 편차는 Z 방향 차이다. 급경사면에서는 면의 법선 방향 거리보다 크게 나온다.
- Z-map은 위에서 보이는 면만 다룬다. 언더컷과 수직 벽 자체는 검사하지 않는다.
- 급속 이동(G00)은 소재를 깎지 않으며, 급속 이동과 소재의 충돌은 검사하지 않는다.
- 소재는 설계의 XY 범위를 덮고 윗면이 평평한 블록으로 가정한다.
- STEP, IGES는 곡면을 삼각형으로 바꾼 뒤 검증한다. 변환 오차(`--chord`, 기본 0.001 mm)가 편차에 더해진다.
- 뷰어는 설계 형상 읽기, NC 프로그램 읽기, 검증을 다른 스레드에서 하며 진행 막대(백분율, 남은 시간)를 보여 준다. Esc로 취소할 수 있다. STEP, IGES 원본 파일을 해석하는 단계만 진행률을 알 수 없고(움직이는 막대), 그 단계가 끝난 뒤에 멈춘다.
- 뷰어는 STEP, IGES의 변환 결과와 검증용 설계 높이를 `%LOCALAPPDATA%\Dure\cache`에 저장해 두고, 같은 파일을 다시 열 때 변환과 정밀 분할을 건너뛴다 (최대 4 GB, 지워도 된다).
- 뷰어는 화면에 오차 0.05 mm로 나눈 삼각형을 그리고, 검증에는 0.001 mm로 나눈 삼각형으로 만든 설계 높이를 쓴다. 두 값은 고정이다. 정밀 분할은 오래 걸리므로(큰 금형은 수십 초) 형상이 화면에 보인 뒤 백그라운드에서 미리 해 두고, 결과를 저장해 다음부터는 읽기만 한다. 준비 중에 F5를 누르면 준비가 끝나는 대로 검증한다.
- 뷰어는 검증 결과 형상을 확대율에 맞춰 줄여 그린다. 축소해 볼 때는 격자점을 건너뛰되 건너뛴 칸 중 가장 나쁜 편차의 색을 쓰므로 과삭이 빠지지 않고, 확대하면 보이는 부분만 격자 간격까지 정밀하게 올린다. 범례의 "화면 표시 간격"이 지금 그리는 간격이다.
- 뷰어의 회전은 화면 기준이며 한계가 없다. 화면이 기울면 보기 툴바의 표준 뷰(등각, 평면, 정면 등)로 되돌린다.
- 뷰어는 검증 결과 형상을 클릭하면 그 위치의 편차와 그 자리를 깎은 NC 줄을 오른쪽 NC 코드 패널에 강조해 보여 준다. 검증 직후에는 가장 큰 과삭이 골라져 있다.
- 뷰어는 NC 프로그램을 여러 개 열 수 있다. 연 순서대로 가공한 것으로 검증하며, 모든 프로그램에 같은 공구를 쓴다. 툴패스는 급속 이송이 주황, 가공 이송이 연두이고, 보기 툴바에서 프로그램마다 따로 숨길 수 있다(숨겨도 검증에는 포함된다).

## 면책

본 프로그램은 참고용 사전 검증 도구이다. 가공 전 최종 판단과 그 결과에 대한 책임은 사용자에게 있다.

## 라이선스

미확정. 공개 전 LICENSE 파일을 추가한다 (후보: Apache License 2.0).

STEP, IGES 읽기에 쓰는 Open CASCADE Technology는 LGPL 2.1(추가 예외 조항 포함)을 따르며 DLL로 연결한다.

뷰어에 포함된 글꼴 Pretendard는 SIL Open Font License 1.1을 따른다 (`DureViewer/assets/fonts/Pretendard-LICENSE.txt`).
