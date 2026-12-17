#include "platform/MainFrame.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdlib>
#include <stdexcept>

// 상태 표시줄과 대화 상자가 현재 Windows 모양으로 보이도록 공용 컨트롤 6판을 쓴다.
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace dure::viewer {

namespace {

const wchar_t* const kFrameClass = L"DureViewerFrame";
const wchar_t* const kViewClass = L"DureViewerView";

constexpr int kCodePanelWidth = 420; // NC 코드 패널의 폭 (픽셀). 창이 좁으면 창 폭의 절반까지만 쓴다
constexpr int kClickSlop = 4;        // 이만큼(픽셀) 넘게 움직이면 클릭이 아니라 끌기로 본다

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
    // (툴바와 상태 표시줄 높이만큼은 뷰가 조금 작아진다.)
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
    createToolbar();
    codePanel_ = std::make_unique<CodePanel>(hwnd_, hinstance_);
    if (!status_ || !view_ || !toolbar_) throw std::runtime_error("window: child window creation failed");

    layout(false);
    resized_ = false;
    ShowWindow(hwnd_, SW_SHOW);
}

MainFrame::~MainFrame() {
    codePanel_.reset(); // 프레임 창이 없어지기 전에 먼저 정리한다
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
    AppendMenuW(file, MF_STRING | MF_GRAYED, kCmdCloseAllPrograms, L"NC 프로그램 모두 닫기(&C)");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, kCmdExit, L"끝내기(&X)\tAlt+F4");

    HMENU verify = CreatePopupMenu();
    AppendMenuW(verify, MF_STRING | MF_GRAYED, kCmdRunVerification, L"검증 실행(&R)\tF5");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, kCmdFitAll, L"화면 맞춤(&F)\tF");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, kCmdViewIso, L"등각 뷰(&I)\tI");
    AppendMenuW(view, MF_STRING, kCmdViewTop, L"평면 뷰(&T)\tT");
    AppendMenuW(view, MF_STRING, kCmdViewBottom, L"저면 뷰(&B)");
    AppendMenuW(view, MF_STRING, kCmdViewFront, L"정면 뷰(&R)");
    AppendMenuW(view, MF_STRING, kCmdViewBack, L"배면 뷰(&K)");
    AppendMenuW(view, MF_STRING, kCmdViewLeft, L"좌측면 뷰(&L)");
    AppendMenuW(view, MF_STRING, kCmdViewRight, L"우측면 뷰(&G)");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING | MF_CHECKED, kCmdShowDesign, L"설계 형상 보이기(&D)");
    AppendMenuW(view, MF_STRING | MF_CHECKED, kCmdShowResult, L"검증 결과 보이기(&V)");
    AppendMenuW(view, MF_STRING | MF_CHECKED, kCmdResultOnDesign, L"편차를 설계 형상에 표시(&M)\tM");
    toolpathMenu_ = CreatePopupMenu();
    fillToolpathMenu(toolpathMenu_);
    AppendMenuW(view, MF_POPUP, reinterpret_cast<UINT_PTR>(toolpathMenu_), L"툴패스(&P)");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING | MF_CHECKED, kCmdShowLabels, L"NC 줄 레이블 보이기(&A)\tL");
    AppendMenuW(view, MF_STRING | MF_CHECKED, kCmdShowCode, L"NC 코드 패널(&N)\tN");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, kCmdAbout, L"Dure Viewer 정보(&A)");

    menu_ = CreateMenu();
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"파일(&F)");
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"보기(&W)");
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(verify), L"검증(&V)");
    AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"도움말(&H)");
}

// 보기 툴바. 그림 없이 글자만 있는 단추를 쓴다 (그림 파일이 필요 없다).
// 단추의 번호는 메뉴 명령과 같아서, 누르면 메뉴를 고른 것과 똑같이 WM_COMMAND가 온다.
void MainFrame::createToolbar() {
    toolbar_ = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr,
                               WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_LIST | CCS_TOP,
                               0, 0, 0, 0, hwnd_, nullptr, hinstance_, nullptr);
    if (!toolbar_) return;
    SendMessageW(toolbar_, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    SendMessageW(toolbar_, TB_SETBITMAPSIZE, 0, MAKELPARAM(0, 0)); // 그림 자리를 없앤다

    struct Item {
        int id;              // 0이면 구분선
        const wchar_t* text;
        BYTE style;
    };
    const BYTE kPush = BTNS_BUTTON;         // 누르면 바로 실행
    const BYTE kToggle = BTNS_CHECK;        // 켜짐/꺼짐이 눌린 모양으로 남는다
    const BYTE kDrop = BTNS_WHOLEDROPDOWN;  // 누르면 목록이 펼쳐진다
    const Item items[] = {
        { kCmdFitAll, L"화면 맞춤", kPush },
        { 0, nullptr, 0 },
        { kCmdViewIso, L"등각", kPush },
        { kCmdViewTop, L"평면", kPush },
        { kCmdViewBottom, L"저면", kPush },
        { kCmdViewFront, L"정면", kPush },
        { kCmdViewBack, L"배면", kPush },
        { kCmdViewLeft, L"좌측면", kPush },
        { kCmdViewRight, L"우측면", kPush },
        { 0, nullptr, 0 },
        { kCmdShowDesign, L"설계 형상", kToggle },
        { kCmdShowResult, L"검증 결과", kToggle },
        { kCmdResultOnDesign, L"형상에 표시", kToggle },
        { kCmdToolpathMenu, L"툴패스", kDrop },
        { 0, nullptr, 0 },
        { kCmdShowLabels, L"NC 줄 레이블", kToggle },
        { kCmdShowCode, L"NC 코드", kToggle },
    };

    std::vector<TBBUTTON> buttons;
    for (const Item& item : items) {
        TBBUTTON b{};
        if (item.id == 0) {
            b.fsStyle = BTNS_SEP;
        } else {
            b.iBitmap = I_IMAGENONE;
            b.idCommand = item.id;
            b.fsState = TBSTATE_ENABLED;
            b.fsStyle = static_cast<BYTE>(item.style | BTNS_AUTOSIZE | BTNS_SHOWTEXT);
            b.iString = reinterpret_cast<INT_PTR>(item.text);
        }
        buttons.push_back(b);
    }
    SendMessageW(toolbar_, TB_ADDBUTTONSW, buttons.size(), reinterpret_cast<LPARAM>(buttons.data()));
    SendMessageW(toolbar_, TB_AUTOSIZE, 0, 0);
}

// 툴패스 목록을 메뉴 항목으로 채운다. 보기 메뉴의 하위 메뉴와 툴바의 펼침 목록이 함께 쓴다.
void MainFrame::fillToolpathMenu(HMENU menu) const {
    while (GetMenuItemCount(menu) > 0) DeleteMenu(menu, 0, MF_BYPOSITION);

    const UINT enabled = toolpathItems_.empty() ? MF_GRAYED : MF_ENABLED;
    AppendMenuW(menu, MF_STRING | enabled, kCmdToolpathShowAll, L"모두 보이기(&S)");
    AppendMenuW(menu, MF_STRING | enabled, kCmdToolpathHideAll, L"모두 숨기기(&H)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (toolpathItems_.empty()) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"(열린 NC 프로그램 없음)");
        return;
    }
    const std::size_t count = (std::min)(toolpathItems_.size(),
                                         static_cast<std::size_t>(kCmdToolpathLast - kCmdToolpathFirst + 1));
    for (std::size_t i = 0; i < count; ++i) {
        // 메뉴에서 &는 밑줄 표시이므로, 파일 이름의 &는 두 번 적어 글자 그대로 보이게 한다.
        std::wstring text;
        for (wchar_t c : toolpathItems_[i].name) {
            text.push_back(c);
            if (c == L'&') text.push_back(c);
        }
        AppendMenuW(menu, MF_STRING | (toolpathItems_[i].visible ? MF_CHECKED : MF_UNCHECKED),
                    static_cast<UINT_PTR>(kCmdToolpathFirst + i), text.c_str());
    }
}

void MainFrame::setToolpathItems(std::vector<ToolpathItem> items) {
    toolpathItems_ = std::move(items);
    fillToolpathMenu(toolpathMenu_);
}

void MainFrame::showToolpathDropDown() {
    // 단추의 왼쪽 아래 모서리(화면 좌표)에 맞춰 목록을 띄운다.
    RECT rect{};
    SendMessageW(toolbar_, TB_GETRECT, kCmdToolpathMenu, reinterpret_cast<LPARAM>(&rect));
    MapWindowPoints(toolbar_, nullptr, reinterpret_cast<POINT*>(&rect), 2);

    HMENU popup = CreatePopupMenu();
    fillToolpathMenu(popup);
    // 고른 항목은 WM_COMMAND로 프레임 창에 온다 (메뉴에서 고른 것과 같다).
    TrackPopupMenu(popup, TPM_LEFTALIGN | TPM_TOPALIGN, rect.left, rect.bottom, 0, hwnd_, nullptr);
    DestroyMenu(popup);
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
        { FVIRTKEY, 'L', static_cast<WORD>(kCmdShowLabels) },
        { FVIRTKEY, 'M', static_cast<WORD>(kCmdResultOnDesign) },
        { FVIRTKEY, 'N', static_cast<WORD>(kCmdShowCode) },
        { FVIRTKEY, VK_ESCAPE, static_cast<WORD>(kCmdCancelLoad) },
    };
    accel_ = CreateAcceleratorTableW(table, static_cast<int>(std::size(table)));
}

void MainFrame::layout(bool minimized) {
    if (!status_ || !view_ || !toolbar_ || !codePanel_) return;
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

    // 툴바는 스스로 위쪽에 붙는다.
    SendMessageW(toolbar_, TB_AUTOSIZE, 0, 0);
    RECT toolbarRect{};
    GetWindowRect(toolbar_, &toolbarRect);
    const int toolbarHeight = toolbarRect.bottom - toolbarRect.top;

    // 오른쪽에 NC 코드 패널, 나머지 영역 전체가 뷰
    const int viewHeight = (std::max)(0, height - statusHeight - toolbarHeight);
    const int panelWidth = codePanelVisible_ ? (std::min)(kCodePanelWidth, width / 2) : 0;
    const int viewWidth = width - panelWidth;
    ShowWindow(codePanel_->hwnd(), codePanelVisible_ ? SW_SHOWNA : SW_HIDE);
    if (codePanelVisible_) MoveWindow(codePanel_->hwnd(), viewWidth, toolbarHeight, panelWidth, viewHeight, TRUE);
    MoveWindow(view_, 0, toolbarHeight, viewWidth, viewHeight, TRUE);
    if (viewWidth != viewWidth_ || viewHeight != viewHeight_) {
        viewWidth_ = viewWidth;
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

bool MainFrame::consumeClick(int& x, int& y) {
    if (!clicked_) return false;
    clicked_ = false;
    x = clickX_;
    y = clickY_;
    return true;
}

void MainFrame::showCodePanel(bool visible) {
    if (visible == codePanelVisible_) return;
    codePanelVisible_ = visible;
    layout(IsIconic(hwnd_) != FALSE);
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
        clickArmed_ = false; // 가운데 버튼이 끼면 클릭이 아니다
        SetFocus(hwnd_);
        SetCapture(view_); // 뷰 밖으로 끌어도 계속 받는다
        dragMode_ = side ? DragMode::Rotate : DragMode::Pan;
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        // 가운데 버튼을 누른 채 다른 버튼을 누르면 회전
        if (middle) dragMode_ = DragMode::Rotate;
        // 왼쪽 버튼만 눌렀으면 클릭(위치 선택)의 시작일 수 있다.
        clickArmed_ = (msg == WM_LBUTTONDOWN && !middle && dragMode_ == DragMode::None);
        clickDownX_ = x;
        clickDownY_ = y;
        // 코드 패널을 누른 뒤에도 단축키와 휠이 뷰에서 듣도록 입력을 프레임으로 되돌린다.
        SetFocus(hwnd_);
        break;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        // 가운데 버튼은 그대로 두고 다른 버튼만 떼면 확대, 축소
        if (middle && !side && dragMode_ == DragMode::Rotate) dragMode_ = DragMode::Zoom;
        if (msg == WM_LBUTTONUP && clickArmed_) {
            clicked_ = true;
            clickX_ = x;
            clickY_ = y;
        }
        clickArmed_ = false;
        break;
    case WM_MBUTTONUP:
        dragMode_ = DragMode::None;
        ReleaseCapture();
        break;
    case WM_MOUSEMOVE: {
        const double dx = x - lastMouseX_;
        const double dy = y - lastMouseY_;
        if (std::abs(x - clickDownX_) > kClickSlop || std::abs(y - clickDownY_) > kClickSlop) {
            clickArmed_ = false; // 끌었으면 클릭이 아니다
        }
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
    // 그 번호의 단추가 툴바에 없으면 아무 일도 일어나지 않는다.
    SendMessageW(toolbar_, TB_ENABLEBUTTON, static_cast<WPARAM>(id), MAKELPARAM(enabled ? TRUE : FALSE, 0));
}

void MainFrame::checkCommand(int id, bool checked) {
    CheckMenuItem(menu_, static_cast<UINT>(id), MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
    SendMessageW(toolbar_, TB_CHECKBUTTON, static_cast<WPARAM>(id), MAKELPARAM(checked ? TRUE : FALSE, 0));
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
        // 메뉴, 툴바, 단축키에서 온 명령. 여기서 바로 처리하지 않고 쌓아 두었다가
        // 주 반복문에서 꺼내 처리한다 (창 프로시저 밖으로 예외가 나가지 않도록).
        const int id = LOWORD(wparam);
        if (id == kCmdExit) self->closeRequested_ = true;
        else self->commands_.push_back(id);
        return 0;
    }
    case WM_NOTIFY: {
        // 툴바의 "툴패스" 단추를 눌렀다: 목록을 펼친다.
        const NMHDR* header = reinterpret_cast<const NMHDR*>(lparam);
        if (header->hwndFrom == self->toolbar_ && header->code == TBN_DROPDOWN) {
            self->showToolpathDropDown();
            return TBDDRET_DEFAULT;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    case WM_MOUSEWHEEL:
        // 마우스가 NC 코드 패널 위에 있으면 코드를 넘기고, 아니면 3차원 화면을 확대, 축소한다.
        // (Windows 설정에 따라 휠 메시지가 마우스 아래의 창이 아니라 입력을 가진 프레임으로 온다.)
        if (self->codePanelVisible_ && self->codePanel_ &&
            self->codePanel_->wheelAt(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam), GET_WHEEL_DELTA_WPARAM(wparam),
                                      (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) != 0)) {
            return 0;
        }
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
