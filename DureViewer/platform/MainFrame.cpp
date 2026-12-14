#include "platform/MainFrame.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <stdexcept>

// 상태 표시줄과 대화 상자가 현재 Windows 모양으로 보이도록 공용 컨트롤 6판을 쓴다.
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace dure::viewer {

namespace {

const wchar_t* const kFrameClass = L"DureViewerFrame";
const wchar_t* const kViewClass = L"DureViewerView";

} // namespace

MainFrame::MainFrame(const wchar_t* title, int viewWidth, int viewHeight)
    : hinstance_(GetModuleHandleW(nullptr)) {
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW frameClass{};
    frameClass.cbSize = sizeof(frameClass);
    frameClass.lpfnWndProc = &MainFrame::frameProc;
    frameClass.hInstance = hinstance_;
    frameClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    frameClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    frameClass.lpszClassName = kFrameClass;

    WNDCLASSEXW viewClass{};
    viewClass.cbSize = sizeof(viewClass);
    viewClass.style = CS_OWNDC;
    viewClass.lpfnWndProc = &MainFrame::viewProc;
    viewClass.hInstance = hinstance_;
    viewClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    viewClass.lpszClassName = kViewClass;

    if (!RegisterClassExW(&frameClass) || !RegisterClassExW(&viewClass)) {
        throw std::runtime_error("window: RegisterClassEx failed");
    }

    createMenu();
    createAccelerators();

    // 요청한 크기는 뷰 영역 기준이므로 테두리와 메뉴를 포함한 창 크기로 바꾼다.
    // (상태 표시줄 높이만큼은 뷰가 조금 작아진다.)
    const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT rect{ 0, 0, viewWidth, viewHeight };
    AdjustWindowRect(&rect, style, TRUE);

    // WM_NCCREATE에서 this를 꺼내 쓸 수 있도록 마지막 인수로 넘긴다.
    hwnd_ = CreateWindowExW(0, kFrameClass, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                            rect.right - rect.left, rect.bottom - rect.top,
                            nullptr, menu_, hinstance_, this);
    if (!hwnd_) throw std::runtime_error("window: CreateWindowEx failed");

    status_ = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr,
                              WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                              0, 0, 0, 0, hwnd_, nullptr, hinstance_, nullptr);
    view_ = CreateWindowExW(0, kViewClass, nullptr, WS_CHILD | WS_VISIBLE,
                            0, 0, 0, 0, hwnd_, nullptr, hinstance_, this);
    if (!status_ || !view_) throw std::runtime_error("window: child window creation failed");

    layout(false);
    resized_ = false;
    ShowWindow(hwnd_, SW_SHOW);
}

MainFrame::~MainFrame() {
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_); // 자식 창과 메뉴도 함께 없어진다
    }
    if (accel_) DestroyAcceleratorTable(accel_);
    UnregisterClassW(kViewClass, hinstance_);
    UnregisterClassW(kFrameClass, hinstance_);
}

// 메뉴는 리소스 파일 없이 코드로 만든다. 항목을 추가하려면 Command에 번호를 더하고 여기에 한 줄을 넣는다.
void MainFrame::createMenu() {
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, kCmdOpenDesign, L"설계 형상 열기(&O)...\tCtrl+O");
    AppendMenuW(file, MF_STRING, kCmdOpenProgram, L"NC 프로그램 열기(&N)...\tCtrl+Shift+O");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, kCmdExit, L"끝내기(&X)\tAlt+F4");

    HMENU verify = CreatePopupMenu();
    AppendMenuW(verify, MF_STRING | MF_GRAYED, kCmdRunVerification, L"검증 실행(&R)\tF5");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, kCmdFitAll, L"화면 맞춤(&F)\tF");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, kCmdViewIso, L"등각 뷰(&I)\tI");
    AppendMenuW(view, MF_STRING, kCmdViewTop, L"평면 뷰(&T)\tT");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, kCmdAbout, L"Dure Viewer 정보(&A)");

    menu_ = CreateMenu();
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"파일(&F)");
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"보기(&W)");
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(verify), L"검증(&V)");
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"도움말(&H)");
}

// 단축키. 메뉴에 적힌 글자와 맞춰야 한다.
void MainFrame::createAccelerators() {
    ACCEL table[] = {
        { FCONTROL | FVIRTKEY, 'O', static_cast<WORD>(kCmdOpenDesign) },
        { FCONTROL | FSHIFT | FVIRTKEY, 'O', static_cast<WORD>(kCmdOpenProgram) },
        { FVIRTKEY, VK_F5, static_cast<WORD>(kCmdRunVerification) },
        { FVIRTKEY, 'F', static_cast<WORD>(kCmdFitAll) },
        { FVIRTKEY, 'I', static_cast<WORD>(kCmdViewIso) },
        { FVIRTKEY, 'T', static_cast<WORD>(kCmdViewTop) },
    };
    accel_ = CreateAcceleratorTableW(table, static_cast<int>(std::size(table)));
}

void MainFrame::layout(bool minimized) {
    if (!status_ || !view_) return;
    if (minimized) {
        viewWidth_ = 0;
        viewHeight_ = 0;
        resized_ = true;
        return;
    }

    RECT client{};
    GetClientRect(hwnd_, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;

    // 상태 표시줄은 스스로 아래쪽에 붙는다. 칸은 설계, 프로그램, 결과 순서.
    SendMessageW(status_, WM_SIZE, 0, 0);
    int parts[3] = { width / 4, width / 2, -1 };
    SendMessageW(status_, SB_SETPARTS, 3, reinterpret_cast<LPARAM>(parts));
    RECT statusRect{};
    GetWindowRect(status_, &statusRect);
    const int statusHeight = statusRect.bottom - statusRect.top;

    // 나머지 영역 전체가 뷰
    const int viewHeight = (std::max)(0, height - statusHeight);
    MoveWindow(view_, 0, 0, width, viewHeight, TRUE);
    if (width != viewWidth_ || viewHeight != viewHeight_) {
        viewWidth_ = width;
        viewHeight_ = viewHeight;
        resized_ = true;
    }
}

bool MainFrame::pumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (TranslateAcceleratorW(hwnd_, accel_, &msg)) continue; // 단축키는 WM_COMMAND로 바뀐다
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !closeRequested_;
}

bool MainFrame::pollCommand(int& id) {
    if (commands_.empty()) return false;
    id = commands_.front();
    commands_.erase(commands_.begin());
    return true;
}

bool MainFrame::consumeResized() {
    const bool r = resized_;
    resized_ = false;
    return r;
}

ViewInput MainFrame::consumeInput() {
    const ViewInput in = input_;
    input_ = ViewInput{};
    return in;
}

// CATIA 방식의 마우스 조작을 해석한다.
void MainFrame::onViewMouse(UINT msg, WPARAM wparam, LPARAM lparam) {
    const int x = GET_X_LPARAM(lparam);
    const int y = GET_Y_LPARAM(lparam);
    const bool middle = (wparam & MK_MBUTTON) != 0;
    const bool side = (wparam & (MK_LBUTTON | MK_RBUTTON)) != 0;

    switch (msg) {
    case WM_MBUTTONDOWN:
        SetCapture(view_); // 뷰 밖으로 끌어도 계속 받는다
        dragMode_ = side ? DragMode::Rotate : DragMode::Pan;
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        // 가운데 버튼을 누른 채 다른 버튼을 누르면 회전
        if (middle) dragMode_ = DragMode::Rotate;
        break;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        // 가운데 버튼은 그대로 두고 다른 버튼만 떼면 확대, 축소
        if (middle && !side && dragMode_ == DragMode::Rotate) dragMode_ = DragMode::Zoom;
        break;
    case WM_MBUTTONUP:
        dragMode_ = DragMode::None;
        ReleaseCapture();
        break;
    case WM_MOUSEMOVE: {
        const double dx = x - lastMouseX_;
        const double dy = y - lastMouseY_;
        if (dragMode_ == DragMode::Pan) { input_.panX += dx; input_.panY += dy; }
        else if (dragMode_ == DragMode::Rotate) { input_.rotateX += dx; input_.rotateY += dy; }
        else if (dragMode_ == DragMode::Zoom) { input_.zoomY += dy; }
        break;
    }
    default:
        break;
    }
    lastMouseX_ = x;
    lastMouseY_ = y;
}

void MainFrame::setTitle(const std::wstring& title) {
    SetWindowTextW(hwnd_, title.c_str());
}

void MainFrame::setStatus(StatusPart part, const std::wstring& text) {
    SendMessageW(status_, SB_SETTEXTW, static_cast<WPARAM>(part),
                 reinterpret_cast<LPARAM>(text.c_str()));
}

void MainFrame::enableCommand(int id, bool enabled) {
    EnableMenuItem(menu_, static_cast<UINT>(id), MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
}

LRESULT CALLBACK MainFrame::frameProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        // CreateWindowEx에 넘긴 this를 창에 저장해 둔다.
        const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    MainFrame* self = reinterpret_cast<MainFrame*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_SIZE:
        self->layout(wparam == SIZE_MINIMIZED);
        return 0;
    case WM_COMMAND: {
        // 메뉴와 단축키에서 온 명령. 여기서 바로 처리하지 않고 쌓아 두었다가
        // 주 반복문에서 꺼내 처리한다 (창 프로시저 밖으로 예외가 나가지 않도록).
        const int id = LOWORD(wparam);
        if (id == kCmdExit) self->closeRequested_ = true;
        else self->commands_.push_back(id);
        return 0;
    }
    case WM_MOUSEWHEEL:
        self->input_.wheel += GET_WHEEL_DELTA_WPARAM(wparam) / static_cast<double>(WHEEL_DELTA);
        return 0;
    case WM_CLOSE:
        // 창을 바로 없애지 않고 닫기 요청만 기록한다.
        self->closeRequested_ = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

LRESULT CALLBACK MainFrame::viewProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    MainFrame* self = reinterpret_cast<MainFrame*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MOUSEMOVE:
        if (self) self->onViewMouse(msg, wparam, lparam);
        return 0;
    case WM_CAPTURECHANGED:
        if (self) self->dragMode_ = DragMode::None;
        return 0;
    case WM_ERASEBKGND:
        return 1; // 배경은 Vulkan이 그리므로 지우지 않는다 (깜박임 방지)
    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

} // namespace dure::viewer
