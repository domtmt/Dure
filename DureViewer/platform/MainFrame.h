#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "platform/CodePanel.h"

namespace dure::viewer {

// 메뉴와 툴바의 명령 번호
enum Command : int {
    kCmdOpenDesign = 101,  // 설계 형상(STL, STEP, IGES) 열기
    kCmdOpenProgram,       // NC 프로그램 열기
    kCmdExit,              // 끝내기
    kCmdRunVerification,   // 검증 실행
    kCmdAbout,             // 정보
    kCmdFitAll,            // 화면 맞춤
    kCmdViewIso,           // 등각 뷰
    kCmdViewTop,           // 평면 뷰
    kCmdCancelLoad,        // 설계 형상 읽기 취소 (Esc, 메뉴에는 없음)
    kCmdViewBottom,        // 저면 뷰
    kCmdViewFront,         // 정면 뷰
    kCmdViewBack,          // 배면 뷰
    kCmdViewLeft,          // 좌측면 뷰
    kCmdViewRight,         // 우측면 뷰
    kCmdShowDesign,        // 설계 형상 보이기/숨기기
    kCmdShowResult,        // 검증 결과 보이기/숨기기
    kCmdToolpathMenu,      // 툴바의 "툴패스" 단추. 누르면 목록이 펼쳐진다 (명령으로 오지는 않는다)
    kCmdToolpathShowAll,   // 툴패스 모두 보이기
    kCmdToolpathHideAll,   // 툴패스 모두 숨기기
    kCmdCloseAllPrograms,  // NC 프로그램 모두 닫기
    kCmdShowCode,          // NC 코드 패널 보이기/숨기기
    kCmdShowLabels,        // 과삭, 미삭 위치의 NC 줄 레이블 보이기/숨기기
    kCmdResultOnDesign,    // 편차 색을 설계 형상 위에 직접 표시 (끄면 가공 후 형상에 표시)

    // 툴패스 하나 보이기/숨기기: kCmdToolpathFirst + (열린 순서, 0부터)
    kCmdToolpathFirst = 1000,
    kCmdToolpathLast = 1999,
};

// 툴패스 목록의 한 줄 (열린 NC 프로그램 하나)
struct ToolpathItem {
    std::wstring name;    // 파일 이름
    bool visible = true;  // 보이는 중이면 체크 표시가 붙는다
};

// 뷰 영역에서 일어난 마우스 조작의 누적량 (픽셀). CATIA와 같은 방식이다.
//   가운데 버튼 끌기                         = 이동
//   가운데 버튼 + 왼쪽(또는 오른쪽) 버튼 끌기 = 회전
//   가운데 버튼을 누른 채 왼쪽 버튼을 눌렀다 떼고 위아래로 끌기 = 확대, 축소
struct ViewInput {
    double panX = 0.0, panY = 0.0;
    double rotateX = 0.0, rotateY = 0.0;
    double zoomY = 0.0;  // 위로 끌면 음수 (확대)
    double wheel = 0.0;  // 휠 칸 수. 앞으로 굴리면 양수 (확대)
};

// 상태 표시줄 칸 번호
enum StatusPart : int {
    kStatusDesign = 0,
    kStatusProgram = 1,
    kStatusResult = 2,
};

// 메인 프레임: 메뉴, 보기 툴바, 상태 표시줄, 3차원 화면이 그려지는 뷰 영역(자식 창),
// 그리고 오른쪽의 NC 코드 패널(CodePanel)로 이루어진다.
// 툴바의 단추는 메뉴와 같은 명령 번호를 보내므로, 받는 쪽(ViewerApp)은 어디서 온 명령인지 구분하지 않는다.
// 창과 메시지 처리만 담당하고 Vulkan이나 엔진은 알지 못한다.
class MainFrame {
public:
    // viewWidth, viewHeight는 뷰 영역의 처음 크기(픽셀)
    MainFrame(const wchar_t* title, int viewWidth, int viewHeight);
    ~MainFrame();

    MainFrame(const MainFrame&) = delete;
    MainFrame& operator=(const MainFrame&) = delete;

    // 쌓인 메시지를 모두 처리한다. 사용자가 창을 닫으려 하면 false를 돌려준다.
    // 창은 소멸자에서 없애므로, 그 전에 그래픽 자원을 먼저 정리할 수 있다.
    bool pumpMessages();

    // 사용자가 고른 메뉴 명령을 하나 꺼낸다. 없으면 false.
    bool pollCommand(int& id);

    HINSTANCE hinstance() const { return hinstance_; }
    HWND hwnd() const { return hwnd_; }         // 프레임 창 (대화 상자의 부모)
    HWND viewHwnd() const { return view_; }     // 뷰 영역 (Vulkan이 그리는 곳)

    // 뷰 영역 크기 (픽셀). 최소화 상태에서는 0이다.
    int viewWidth() const { return viewWidth_; }
    int viewHeight() const { return viewHeight_; }

    // 마지막 호출 이후 뷰 영역 크기가 바뀌었으면 true를 돌려주고 표시를 지운다.
    bool consumeResized();

    // 마지막 호출 이후 쌓인 마우스 조작을 돌려주고 비운다.
    ViewInput consumeInput();

    // 뷰 영역을 왼쪽 버튼으로 눌렀다 뗀 일(끌지 않은 클릭)이 있었으면 그 위치(뷰 영역 픽셀)를 돌려준다.
    // 형상 위의 위치를 고르는 데 쓴다. 가운데 버튼과 함께 누른 것(회전, 확대)은 클릭이 아니다.
    bool consumeClick(int& x, int& y);

    // 오른쪽의 NC 코드 패널. 내용은 ViewerApp이 채운다.
    CodePanel& codePanel() { return *codePanel_; }
    // 패널을 보이거나 숨긴다. 뷰 영역이 그만큼 넓어지거나 좁아진다.
    void showCodePanel(bool visible);

    void setTitle(const std::wstring& title);
    void setStatus(StatusPart part, const std::wstring& text);
    // 아래 둘은 메뉴 항목과 툴바 단추에 함께 적용된다.
    void enableCommand(int id, bool enabled);
    void checkCommand(int id, bool checked); // 체크 표시 (툴바에서는 눌린 모양)

    // 툴패스 목록을 바꾼다. 보기 메뉴의 "툴패스" 하위 메뉴와 툴바의 "툴패스" 단추가 이 목록을 보여 준다.
    // i번째 항목을 고르면 kCmdToolpathFirst + i 명령이 온다.
    void setToolpathItems(std::vector<ToolpathItem> items);

private:
    static LRESULT CALLBACK frameProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK viewProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void createMenu();
    void createToolbar();
    void createAccelerators();
    void layout(bool minimized); // 툴바, 상태 표시줄, 뷰 영역을 프레임 크기에 맞춘다
    void fillToolpathMenu(HMENU menu) const; // 툴패스 목록을 메뉴 항목으로 채운다
    void showToolpathDropDown();             // 툴바의 "툴패스" 단추 아래에 목록을 펼친다
    void onViewMouse(UINT msg, WPARAM wparam, LPARAM lparam);

    HINSTANCE hinstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND view_ = nullptr;
    HWND status_ = nullptr;
    HWND toolbar_ = nullptr;
    std::unique_ptr<CodePanel> codePanel_;
    bool codePanelVisible_ = true;
    HMENU menu_ = nullptr;
    HMENU toolpathMenu_ = nullptr; // 보기 > 툴패스 하위 메뉴 (menu_가 없어질 때 함께 없어진다)
    std::vector<ToolpathItem> toolpathItems_;
    HACCEL accel_ = nullptr;

    int viewWidth_ = 0;
    int viewHeight_ = 0;
    bool resized_ = false;
    bool closeRequested_ = false;
    std::vector<int> commands_; // 아직 처리되지 않은 메뉴 명령

    // 마우스 조작 상태
    enum class DragMode { None, Pan, Rotate, Zoom };
    DragMode dragMode_ = DragMode::None;
    int lastMouseX_ = 0;
    int lastMouseY_ = 0;
    ViewInput input_;

    // 왼쪽 버튼 클릭 판정
    bool clickArmed_ = false;   // 왼쪽 버튼만 눌린 상태이고 아직 끌지 않았다
    int clickDownX_ = 0;
    int clickDownY_ = 0;
    bool clicked_ = false;      // 아직 꺼내 가지 않은 클릭이 있다
    int clickX_ = 0;
    int clickY_ = 0;
};

} // namespace dure::viewer
