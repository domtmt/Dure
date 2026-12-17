#include "platform/CodePanel.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <stdexcept>

#pragma comment(lib, "uxtheme.lib")

namespace dure::viewer {

namespace {

const wchar_t* const kPanelClass = L"DureViewerCodePanel";
const wchar_t* const kViewClass = L"DureViewerCodeView";

constexpr int kHeaderHeight = 32; // 위쪽 선택 상자가 놓이는 띠
constexpr int kFooterHeight = 24; // 아래쪽 색 설명 띠
constexpr int kMarkerWidth = 4;   // 줄 번호 왼쪽의 이동 종류 색 띠
constexpr int kCodePad = 10;      // 줄 번호 칸과 코드 사이의 여백
constexpr int kLineGap = 3;       // 글자 높이에 더하는 줄 사이 여백
constexpr int kMinDigits = 4;     // 줄 번호 칸의 최소 자릿수

// 색 모음. 3차원 화면의 어두운 판과 어울리는 어두운 바탕에, 뜻이 다른 글자를 서로 다른 색으로 적는다.
constexpr COLORREF kBackground = RGB(24, 28, 35);
constexpr COLORREF kGutterBackground = RGB(31, 36, 45); // 줄 번호 칸, 아래 띠
constexpr COLORREF kGutterText = RGB(104, 116, 132);    // 줄 번호
constexpr COLORREF kNumber = RGB(220, 225, 232);        // 숫자 (좌표값): 가장 밝게
constexpr COLORREF kAddress = RGB(138, 156, 180);       // 좌표 주소 (X, Y, Z, I, J, K, R ...)
constexpr COLORREF kKeyword = RGB(110, 178, 255);       // G/M 코드, 하이덴하인 명령어 (L, CC, TOOL CALL ...)
constexpr COLORREF kParameter = RGB(206, 162, 255);     // 이송 속도, 회전수, 공구 (F, S, T, H, D)
constexpr COLORREF kComment = RGB(112, 124, 138);       // 주석, 블록 번호, 그 밖의 기호
constexpr COLORREF kHighlight = RGB(255, 226, 110);     // 강조한 줄의 줄 번호 (3차원 화면에서 고른 위치의 테두리와 같은 색)
constexpr COLORREF kHighlightBackground = RGB(86, 72, 24); // 강조한 줄의 바탕

// 사각형을 한 색으로 채운다.
void fill(HDC dc, int left, int top, int right, int bottom, COLORREF color) {
    const RECT rect{ left, top, right, bottom };
    SetBkColor(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rect, nullptr, 0, nullptr);
}

bool isDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool isAlpha(wchar_t c) { return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'); }

// NC 코드 한 줄을 뜻이 같은 조각으로 나누어 emit(시작, 끝, 색)을 차례로 부른다. 빈칸은 건너뛴다.
// ISO(G 코드)와 하이덴하인 대화형을 구분하지 않고 같은 규칙으로 나눈다:
//   ; 뒤, ( ) 안, %나 *로 시작하는 줄   → 주석
//   줄 맨 앞의 숫자, N+숫자              → 블록 번호 (주석과 같은 색)
//   글자 하나 + 숫자                     → G, M은 명령어 / F, S, T, H, D는 매개변수 / 나머지는 주소 + 숫자
//   글자 둘 이상, 또는 숫자가 안 붙은 글자 → 명령어 (L, CC, TOOL, CALL, FMAX ...)
// 색만 정하는 것이라 해석기(nc::parseNc)와는 무관하다. 틀리게 나눠도 화면 색만 달라진다.
template <typename Emit>
void tokenize(const wchar_t* s, std::size_t n, Emit emit) {
    // i에서 숫자(부호, 소수점 포함)가 시작하는가
    const auto numberAt = [&](std::size_t i) {
        if (i >= n) return false;
        if (isDigit(s[i]) || s[i] == L'.') return true;
        return (s[i] == L'+' || s[i] == L'-') && i + 1 < n && (isDigit(s[i + 1]) || s[i + 1] == L'.');
    };
    const auto numberEnd = [&](std::size_t i) {
        if (s[i] == L'+' || s[i] == L'-') ++i;
        while (i < n && (isDigit(s[i]) || s[i] == L'.')) ++i;
        return i;
    };

    bool first = true; // 아직 줄의 첫 조각을 만나지 않았다
    std::size_t i = 0;
    while (i < n) {
        const wchar_t c = s[i];
        if (c == L' ') {
            ++i;
            continue;
        }
        if (c == L';' || (first && (c == L'%' || c == L'*'))) {
            emit(i, n, kComment);
            return;
        }
        if (c == L'(') {
            std::size_t end = i + 1;
            while (end < n && s[end - 1] != L')') ++end;
            emit(i, end, kComment);
            i = end;
        } else if (first && isDigit(c)) {
            // 하이덴하인의 블록 번호. 그 뒤의 명령어가 여전히 줄의 첫 조각이다.
            std::size_t end = i;
            while (end < n && isDigit(s[end])) ++end;
            emit(i, end, kComment);
            i = end;
            continue;
        } else if (isAlpha(c)) {
            std::size_t end = i + 1;
            while (end < n && isAlpha(s[end])) ++end;
            if (end - i == 1 && numberAt(end)) {
                const std::size_t valueEnd = numberEnd(end);
                const wchar_t letter = static_cast<wchar_t>(c & ~0x20); // 대문자로
                if (first && letter == L'N') {
                    emit(i, valueEnd, kComment); // ISO의 블록 번호
                    i = valueEnd;
                    continue;
                }
                if (letter == L'G' || letter == L'M') {
                    emit(i, valueEnd, kKeyword);
                } else if (letter == L'F' || letter == L'S' || letter == L'T' || letter == L'H' || letter == L'D') {
                    emit(i, valueEnd, kParameter);
                } else {
                    emit(i, end, kAddress);
                    emit(end, valueEnd, kNumber);
                }
                i = valueEnd;
            } else {
                emit(i, end, kKeyword);
                i = end;
            }
        } else if (numberAt(i)) {
            const std::size_t end = numberEnd(i);
            emit(i, end, kNumber);
            i = end;
        } else {
            emit(i, i + 1, kComment);
            ++i;
        }
        first = false;
    }
}

} // namespace

CodePanel::CodePanel(HWND parent, HINSTANCE hinstance) : hinstance_(hinstance) {
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = &CodePanel::proc;
    cls.hInstance = hinstance_;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    cls.lpszClassName = kPanelClass;

    WNDCLASSEXW viewCls{};
    viewCls.cbSize = sizeof(viewCls);
    viewCls.lpfnWndProc = &CodePanel::viewProc;
    viewCls.hInstance = hinstance_;
    viewCls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    viewCls.lpszClassName = kViewClass; // 바탕은 직접 칠하므로 붓을 두지 않는다
    if (!RegisterClassExW(&cls) || !RegisterClassExW(&viewCls)) {
        throw std::runtime_error("window: RegisterClassEx failed (code panel)");
    }

    hwnd_ = CreateWindowExW(0, kPanelClass, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                            0, 0, 0, 0, parent, nullptr, hinstance_, this);
    if (!hwnd_) throw std::runtime_error("window: code panel creation failed");

    combo_ = CreateWindowExW(0, WC_COMBOBOXW, nullptr,
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
                             0, 0, 0, 300, hwnd_, nullptr, hinstance_, nullptr);
    view_ = CreateWindowExW(0, kViewClass, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL,
                            0, 0, 0, 0, hwnd_, nullptr, hinstance_, this);
    if (!combo_ || !view_) throw std::runtime_error("window: code panel control creation failed");
    // 스크롤 막대도 어두운 모양으로 (Windows 10 1809 이상. 그 전 판에서는 밝은 막대 그대로다).
    SetWindowTheme(view_, L"DarkMode_Explorer", nullptr);

    codeFont_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            FIXED_PITCH | FF_MODERN, L"Consolas");
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    uiFont_ = CreateFontIndirectW(&metrics.lfMessageFont);
    SendMessageW(combo_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);

    // 고정 폭 글꼴이므로 글자 폭 하나로 모든 글자의 자리를 계산한다 (그릴 때 폭을 재지 않는다).
    HDC dc = GetDC(view_);
    const HGDIOBJ old = SelectObject(dc, codeFont_);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(view_, dc);
    charWidth_ = (std::max)(1, static_cast<int>(tm.tmAveCharWidth));
    charHeight_ = (std::max)(1, static_cast<int>(tm.tmHeight));
    lineHeight_ = charHeight_ + kLineGap;

    setDocuments({});
}

CodePanel::~CodePanel() {
    if (view_) SetWindowLongPtrW(view_, GWLP_USERDATA, 0);
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_); // 자식 창(선택 상자, 코드 영역)도 함께 없어진다
    }
    if (backBitmap_) DeleteObject(backBitmap_);
    if (backDc_) DeleteDC(backDc_);
    if (codeFont_) DeleteObject(codeFont_);
    if (uiFont_) DeleteObject(uiFont_);
    UnregisterClassW(kViewClass, hinstance_);
    UnregisterClassW(kPanelClass, hinstance_);
}

void CodePanel::setDocuments(std::vector<CodeDocument> documents) {
    const std::wstring previous = current_ < documents_.size() ? documents_[current_].source.name
                                                               : std::wstring();
    documents_.clear();
    SendMessageW(combo_, CB_RESETCONTENT, 0, 0);
    std::size_t keep = 0;
    for (CodeDocument& source : documents) {
        Document document;
        document.source = std::move(source);
        // 줄의 시작 위치를 찾아 둔다. 파일이 줄바꿈으로 끝나면 그 뒤의 빈 줄은 세지 않는다.
        const std::string& text = *document.source.text;
        std::size_t start = 0;
        while (start < text.size()) {
            document.lineStart.push_back(static_cast<std::uint32_t>(start));
            const std::size_t end = text.find('\n', start);
            const std::size_t next = (end == std::string::npos) ? text.size() : end + 1;
            document.maxColumns = (std::max)(document.maxColumns, static_cast<int>(next - start));
            start = next;
        }
        document.lineStart.push_back(static_cast<std::uint32_t>(text.size()));

        if (document.source.name == previous) keep = documents_.size();
        SendMessageW(combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(document.source.name.c_str()));
        documents_.push_back(std::move(document));
    }
    if (documents_.empty()) {
        SendMessageW(combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(열린 NC 프로그램 없음)"));
    }
    EnableWindow(combo_, !documents_.empty());
    highlightLine_ = 0;
    selectDocument(keep);
}

void CodePanel::selectDocument(std::size_t index) {
    current_ = index;
    SendMessageW(combo_, CB_SETCURSEL, documents_.empty() ? 0 : static_cast<WPARAM>(index), 0);

    // 줄 번호 칸의 폭을 이 문서의 줄 수에 맞춘다.
    numberDigits_ = 1;
    for (int count = lineCount(); count >= 10; count /= 10) ++numberDigits_;
    numberDigits_ = (std::max)(numberDigits_, kMinDigits);
    gutterWidth_ = kMarkerWidth + (numberDigits_ + 2) * charWidth_; // 번호 앞뒤로 한 글자씩 여백

    topLine_ = 0;
    leftColumn_ = 0;
    updateScrollBars();
    InvalidateRect(view_, nullptr, FALSE);
    // 아래 띠의 줄 수도 바뀐다.
    RECT client{};
    GetClientRect(hwnd_, &client);
    const RECT footer{ 0, client.bottom - kFooterHeight, client.right, client.bottom };
    InvalidateRect(hwnd_, &footer, FALSE);
}

void CodePanel::show(std::size_t index, std::uint32_t line) {
    if (index >= documents_.size() || line == 0) {
        clearHighlight();
        return;
    }
    if (index != current_) selectDocument(index);
    highlightDocument_ = index;
    highlightLine_ = line;

    // 강조한 줄이 코드 영역 가운데쯤 오게 한다. 가로로 넘겨 둔 것은 처음으로 되돌린다.
    const int row = (std::min)(static_cast<int>(line) - 1, lineCount() - 1);
    scrollTo(row - visibleRows() / 2, 0);
    InvalidateRect(view_, nullptr, FALSE);
}

void CodePanel::clearHighlight() {
    if (highlightLine_ == 0) return;
    highlightLine_ = 0;
    InvalidateRect(view_, nullptr, FALSE);
}

int CodePanel::lineCount() const {
    if (current_ >= documents_.size()) return 0;
    return static_cast<int>(documents_[current_].lineStart.size()) - 1;
}

int CodePanel::visibleRows() const {
    RECT client{};
    GetClientRect(view_, &client);
    return (std::max)(1, static_cast<int>(client.bottom) / lineHeight_);
}

int CodePanel::visibleColumns() const {
    RECT client{};
    GetClientRect(view_, &client);
    return (std::max)(1, (static_cast<int>(client.right) - gutterWidth_ - kCodePad) / charWidth_);
}

bool CodePanel::loadLine(std::size_t row) {
    scratch_.clear();
    const Document& document = documents_[current_];
    const std::string& text = *document.source.text;
    std::size_t begin = document.lineStart[row], end = document.lineStart[row + 1];
    while (end > begin && (text[end - 1] == '\n' || text[end - 1] == '\r')) --end; // 줄바꿈은 뺀다

    // NC 코드는 거의 모두 ASCII다. 그런 줄은 변환 없이 글자를 그대로 넓힌다.
    bool ascii = true;
    for (std::size_t i = begin; i < end; ++i) {
        if (static_cast<unsigned char>(text[i]) >= 0x80) {
            ascii = false;
            break;
        }
    }
    if (ascii) {
        scratch_.resize(end - begin);
        for (std::size_t i = begin; i < end; ++i) scratch_[i - begin] = static_cast<wchar_t>(text[i]);
    } else {
        // 주석에 한글 등이 있는 줄: UTF-8로 읽히지 않으면 시스템 코드 페이지(한글 Windows는 CP949)로 읽는다.
        const char* data = text.data() + begin;
        const int size = static_cast<int>(end - begin);
        UINT codePage = CP_UTF8;
        int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, size, nullptr, 0);
        if (length <= 0) {
            codePage = CP_ACP;
            length = MultiByteToWideChar(CP_ACP, 0, data, size, nullptr, 0);
        }
        scratch_.resize(static_cast<std::size_t>((std::max)(length, 0)));
        if (length > 0) MultiByteToWideChar(codePage, 0, data, size, scratch_.data(), length);
    }
    std::replace(scratch_.begin(), scratch_.end(), L'\t', L' '); // 탭은 빈칸 하나로 그린다
    return ascii;
}

void CodePanel::layout() {
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int width = client.right, height = client.bottom;
    MoveWindow(combo_, 6, 4, (std::max)(0, width - 12), 300, TRUE); // 높이는 펼친 목록의 높이
    MoveWindow(view_, 0, kHeaderHeight, width, (std::max)(0, height - kHeaderHeight - kFooterHeight), TRUE);
    InvalidateRect(hwnd_, nullptr, TRUE); // 아래 띠의 자리가 바뀐다
}

void CodePanel::updateScrollBars() {
    // 세로: 줄 단위. 줄이 적어도 막대 자리를 남겨 두어, 문서를 바꿀 때 코드 영역의 폭이 변하지 않게 한다.
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL;
    info.nMin = 0;
    info.nMax = (std::max)(0, lineCount() - 1);
    info.nPage = static_cast<UINT>(visibleRows());
    info.nPos = topLine_;
    SetScrollInfo(view_, SB_VERT, &info, TRUE);

    // 가로: 글자 단위. 가장 긴 줄이 다 보이면 막대가 사라진다.
    const int columns = current_ < documents_.size() ? documents_[current_].maxColumns + 1 : 0;
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMax = (std::max)(0, columns - 1);
    info.nPage = static_cast<UINT>(visibleColumns());
    info.nPos = leftColumn_;
    SetScrollInfo(view_, SB_HORZ, &info, TRUE);
}

void CodePanel::scrollTo(int topLine, int leftColumn) {
    const int columns = current_ < documents_.size() ? documents_[current_].maxColumns + 1 : 0;
    topLine = std::clamp(topLine, 0, (std::max)(0, lineCount() - visibleRows()));
    leftColumn = std::clamp(leftColumn, 0, (std::max)(0, columns - visibleColumns()));
    if (topLine == topLine_ && leftColumn == leftColumn_) return;
    topLine_ = topLine;
    leftColumn_ = leftColumn;
    updateScrollBars();
    InvalidateRect(view_, nullptr, FALSE);
}

void CodePanel::onScroll(int bar, WPARAM wparam) {
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_ALL;
    GetScrollInfo(view_, bar, &info);
    const int line = (bar == SB_VERT) ? 1 : 4; // 화살표 한 번에 옮기는 양
    const int page = (std::max)(1, static_cast<int>(info.nPage) - 1);
    int pos = info.nPos;
    switch (LOWORD(wparam)) { // SB_LINEUP 등은 가로 막대의 SB_LINELEFT 등과 값이 같다
    case SB_LINEUP:        pos -= line; break;
    case SB_LINEDOWN:      pos += line; break;
    case SB_PAGEUP:        pos -= page; break;
    case SB_PAGEDOWN:      pos += page; break;
    case SB_TOP:           pos = 0; break;
    case SB_BOTTOM:        pos = info.nMax; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: pos = info.nTrackPos; break; // 메시지에 실린 16비트 값이 아니라 온전한 값을 쓴다
    default: return;
    }
    if (bar == SB_VERT) scrollTo(pos, leftColumn_);
    else scrollTo(topLine_, pos);
}

void CodePanel::onKey(WPARAM key) {
    const int page = (std::max)(1, visibleRows() - 1);
    switch (key) {
    case VK_UP:    scrollTo(topLine_ - 1, leftColumn_); break;
    case VK_DOWN:  scrollTo(topLine_ + 1, leftColumn_); break;
    case VK_PRIOR: scrollTo(topLine_ - page, leftColumn_); break;
    case VK_NEXT:  scrollTo(topLine_ + page, leftColumn_); break;
    case VK_HOME:  scrollTo(0, 0); break;
    case VK_END:   scrollTo(lineCount(), 0); break;
    case VK_LEFT:  scrollTo(topLine_, leftColumn_ - 4); break;
    case VK_RIGHT: scrollTo(topLine_, leftColumn_ + 4); break;
    default: break;
    }
}

// delta가 양수이면 위(가로는 왼쪽)로 넘긴다.
void CodePanel::wheel(int delta, bool horizontal) {
    UINT lines = 3; // 휠 한 칸에 넘기는 줄 수 (Windows 설정)
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    const int perNotch = (lines == WHEEL_PAGESCROLL) ? (std::max)(1, visibleRows() - 1)
                                                     : (std::max)(1, static_cast<int>(lines));
    // 정밀 휠은 한 칸보다 작은 값을 여러 번 보내므로 모아서 쓴다.
    wheelRemainder_ += delta * perNotch;
    const int steps = wheelRemainder_ / WHEEL_DELTA;
    wheelRemainder_ -= steps * WHEEL_DELTA;
    if (steps == 0) return;
    if (horizontal) scrollTo(topLine_, leftColumn_ - steps * 2);
    else scrollTo(topLine_ - steps, leftColumn_);
}

bool CodePanel::wheelAt(int screenX, int screenY, int delta, bool horizontal) {
    if (!IsWindowVisible(view_)) return false;
    RECT rect{};
    GetWindowRect(view_, &rect);
    const POINT point{ screenX, screenY };
    if (!PtInRect(&rect, point)) return false;
    wheel(delta, horizontal);
    return true;
}

void CodePanel::paintFooter(HDC dc) {
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int top = client.bottom - kFooterHeight;
    fill(dc, 0, top, client.right, client.bottom, kGutterBackground);

    const HGDIOBJ old = SelectObject(dc, uiFont_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(170, 180, 194));
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int textY = top + (kFooterHeight - tm.tmHeight) / 2;

    // 왼쪽: 줄 번호 옆 색 띠의 뜻
    int x = 10;
    const auto legend = [&](COLORREF color, const wchar_t* label) {
        fill(dc, x, top + 7, x + 10, top + 17, color);
        x += 16;
        const int length = static_cast<int>(std::wcslen(label));
        TextOutW(dc, x, textY, label, length);
        SIZE size{};
        GetTextExtentPoint32W(dc, label, length, &size);
        x += size.cx + 16;
    };
    legend(kRapidRgb, L"급속 이송");
    legend(kFeedRgb, L"가공 이송");

    // 오른쪽: 줄 수 (자리가 모자라면 적지 않는다)
    if (lineCount() > 0) {
        wchar_t text[32];
        const int length = std::swprintf(text, std::size(text), L"%d줄", lineCount());
        SIZE size{};
        GetTextExtentPoint32W(dc, text, length, &size);
        if (client.right - 10 - size.cx > x) TextOutW(dc, client.right - 10 - size.cx, textY, text, length);
    }
    SelectObject(dc, old);
}

void CodePanel::paintView(HDC dc, int width, int height) {
    fill(dc, 0, 0, gutterWidth_, height, kGutterBackground);
    fill(dc, gutterWidth_, 0, width, height, kBackground);
    SetBkMode(dc, TRANSPARENT);

    if (current_ >= documents_.size()) {
        // 열린 프로그램이 없을 때의 안내
        const HGDIOBJ old = SelectObject(dc, uiFont_);
        SetTextColor(dc, kGutterText);
        RECT rect{ gutterWidth_, 0, width, height };
        DrawTextW(dc, L"NC 프로그램을 열면 코드가 여기에 보입니다", -1, &rect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, old);
        return;
    }

    const HGDIOBJ old = SelectObject(dc, codeFont_);
    const std::vector<CodeLineKind>& kinds = documents_[current_].source.lineKinds;
    const int lines = lineCount();
    const int textLeft = gutterWidth_ + kCodePad - leftColumn_ * charWidth_;
    const bool highlightHere = highlightLine_ != 0 && highlightDocument_ == current_;

    int line = topLine_;
    for (int y = 0; y < height && line < lines; y += lineHeight_, ++line) {
        const int bottom = y + lineHeight_;
        const int textY = y + kLineGap / 2;
        const bool highlighted = highlightHere && static_cast<std::uint32_t>(line) + 1 == highlightLine_;
        if (highlighted) fill(dc, 0, y, width, bottom, kHighlightBackground);

        // 이동 종류 색 띠
        const CodeLineKind kind = static_cast<std::size_t>(line) < kinds.size() ? kinds[line] : CodeLineKind::None;
        if (kind != CodeLineKind::None) {
            fill(dc, 0, y, kMarkerWidth, bottom, kind == CodeLineKind::Rapid ? kRapidRgb : kFeedRgb);
        }

        // 줄 번호: 오른쪽 맞춤. 뒤에서부터 숫자를 채운다.
        wchar_t digits[12];
        int count = 0;
        for (int value = line + 1; value > 0; value /= 10) {
            digits[std::size(digits) - 1 - count++] = static_cast<wchar_t>(L'0' + value % 10);
        }
        SetTextColor(dc, highlighted ? kHighlight : kGutterText);
        ExtTextOutW(dc, kMarkerWidth + (numberDigits_ + 1 - count) * charWidth_, textY, 0, nullptr,
                    digits + std::size(digits) - count, static_cast<UINT>(count), nullptr);

        // 코드: 조각마다 색을 바꿔 가며 그린다. 줄 번호 칸을 침범하지 않게 코드 영역으로 잘라 그린다.
        const bool ascii = loadLine(static_cast<std::size_t>(line));
        const wchar_t* text = scratch_.data();
        const RECT clip{ gutterWidth_, y, width, bottom };
        // [begin, end)가 차지하는 폭. ASCII 줄은 글자 수로 계산하고, 한글 등이 섞인 줄만 실제로 잰다.
        const auto advance = [&](std::size_t begin, std::size_t end) {
            if (ascii) return static_cast<int>(end - begin) * charWidth_;
            SIZE size{};
            GetTextExtentPoint32W(dc, text + begin, static_cast<int>(end - begin), &size);
            return static_cast<int>(size.cx);
        };
        int x = textLeft;
        std::size_t drawn = 0; // 여기까지 자리를 계산했다
        tokenize(text, scratch_.size(), [&](std::size_t begin, std::size_t end, COLORREF color) {
            if (x >= width) return; // 오른쪽 밖은 그리지 않는다
            x += advance(drawn, begin); // 조각 사이의 빈칸
            SetTextColor(dc, color);
            ExtTextOutW(dc, x, textY, ETO_CLIPPED, &clip, text + begin, static_cast<UINT>(end - begin), nullptr);
            x += advance(begin, end);
            drawn = end;
        });
    }
    SelectObject(dc, old);
}

void CodePanel::onViewPaint() {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(view_, &ps);
    RECT client{};
    GetClientRect(view_, &client);
    const int width = client.right, height = client.bottom;
    if (width > 0 && height > 0) {
        if (!backDc_) backDc_ = CreateCompatibleDC(dc);
        if (width != backWidth_ || height != backHeight_) {
            HBITMAP bitmap = CreateCompatibleBitmap(dc, width, height);
            SelectObject(backDc_, bitmap);
            if (backBitmap_) DeleteObject(backBitmap_);
            backBitmap_ = bitmap;
            backWidth_ = width;
            backHeight_ = height;
        }
        paintView(backDc_, width, height);
        BitBlt(dc, 0, 0, width, height, backDc_, 0, 0, SRCCOPY);
    }
    EndPaint(view_, &ps);
}

LRESULT CALLBACK CodePanel::proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    CodePanel* self = reinterpret_cast<CodePanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->view_) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_SIZE:
        self->layout();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        self->paintFooter(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        // 선택 상자에서 다른 문서를 골랐다.
        if (reinterpret_cast<HWND>(lparam) == self->combo_ && HIWORD(wparam) == CBN_SELCHANGE) {
            const LRESULT selected = SendMessageW(self->combo_, CB_GETCURSEL, 0, 0);
            if (selected >= 0 && static_cast<std::size_t>(selected) < self->documents_.size()) {
                self->selectDocument(static_cast<std::size_t>(selected));
                // 강조한 줄이 이 문서에 있으면 다시 그 줄로 간다.
                if (self->highlightLine_ != 0 && self->highlightDocument_ == self->current_) {
                    self->show(self->current_, self->highlightLine_);
                }
            }
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

LRESULT CALLBACK CodePanel::viewProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    CodePanel* self = reinterpret_cast<CodePanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || self->view_ != hwnd) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_SIZE:
        // 보이는 줄 수가 바뀌었다. 끝을 지나 있지 않게 위치를 다시 맞춘다.
        self->updateScrollBars();
        self->scrollTo(self->topLine_, self->leftColumn_);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1; // 바탕까지 한 번에 그리므로 지우지 않는다 (깜박임 방지)
    case WM_PAINT:
        self->onViewPaint();
        return 0;
    case WM_VSCROLL:
        self->onScroll(SB_VERT, wparam);
        return 0;
    case WM_HSCROLL:
        self->onScroll(SB_HORZ, wparam);
        return 0;
    case WM_MOUSEWHEEL:
        // Shift를 누르고 굴리면 가로로 넘긴다.
        self->wheel(GET_WHEEL_DELTA_WPARAM(wparam), (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) != 0);
        return 0;
    case WM_MOUSEHWHEEL:
        self->wheel(-GET_WHEEL_DELTA_WPARAM(wparam), true); // 가로 휠은 오른쪽이 양수
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd); // 누른 뒤에는 화살표, PageUp/PageDown, Home/End로 넘길 수 있다
        return 0;
    case WM_KEYDOWN:
        self->onKey(wparam);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

} // namespace dure::viewer
