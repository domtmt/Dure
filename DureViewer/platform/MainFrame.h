#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace dure::viewer {

// 메뉴 명령 번호
enum Command : int {
    kCmdOpenDesign = 101,  // 설계 형상(STL) 열기
    kCmdOpenProgram,       // NC 프로그램 열기
    kCmdExit,              // 끝내기
    kCmdRunVerification,   // 검증 실행
    kCmdAbout,             // 정보
    kCmdFitAll,            // 화면 맞춤
    kCmdViewIso,           // 등각 뷰
    kCmdViewTop,           // 평면 뷰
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

// 메인 프레임: 메뉴, 상태 표시줄, 그리고 3차원 화면이 그려지는 뷰 영역(자식 창)으로 이루어진다.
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

    void setTitle(const std::wstring& title);
    void setStatus(StatusPart part, const std::wstring& text);
    void enableCommand(int id, bool enabled);

private:
    static LRESULT CALLBACK frameProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK viewProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void createMenu();
    void createAccelerators();
    void layout(bool minimized); // 상태 표시줄과 뷰 영역을 프레임 크기에 맞춘다
    void onViewMouse(UINT msg, WPARAM wparam, LPARAM lparam);

    HINSTANCE hinstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND view_ = nullptr;
    HWND status_ = nullptr;
    HMENU menu_ = nullptr;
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
};

} // namespace dure::viewer
