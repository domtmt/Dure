#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dure::viewer {

// 이동 종류의 색. NC 코드 패널의 줄 표시와 3차원 화면의 툴패스 선(ViewerApp)이 같은 색을 쓴다.
constexpr COLORREF kRapidRgb = RGB(255, 153, 51); // 급속 이송: 주황
constexpr COLORREF kFeedRgb = RGB(178, 242, 77);  // 가공 이송: 연두

// NC 코드 한 줄이 만든 이동의 종류. 줄 번호 왼쪽에 색 띠로 표시한다.
enum class CodeLineKind : std::uint8_t {
    None,  // 이동이 없는 줄 (주석, 공구 호출, 설정)
    Rapid, // 급속 이송
    Feed,  // 가공 이송
};

// 코드 패널에 보여 줄 문서 하나 (NC 프로그램 파일 하나)
struct CodeDocument {
    std::wstring name;                       // 파일 이름 (위쪽 선택 상자에 보인다)
    std::shared_ptr<const std::string> text; // 파일 내용 그대로. 줄은 '\n'으로 나뉜다
    std::vector<CodeLineKind> lineKinds;     // lineKinds[i] = (i + 1)번째 줄의 이동 종류. 모자라는 줄은 None으로 본다
};

// NC 코드 패널: 프레임 창 오른쪽에 붙는 자식 창.
// 위에서부터 문서를 고르는 선택 상자, 코드 영역, 색 설명이 있는 아래 띠로 이루어진다.
// show(문서, 줄)을 부르면 그 줄을 강조하고 코드 영역 가운데로 오게 스크롤한다.
//
// 코드 영역은 목록 컨트롤을 쓰지 않고 직접 그린다 (어두운 바탕, 고정 폭 글꼴).
//   - 줄 번호 왼쪽의 색 띠: 그 줄이 급속 이송(주황)인지 가공 이송(연두)인지. 툴패스 선과 같은 색이다
//   - 글자 색: G/M 코드와 명령어, 좌표 주소(X, Y, Z...), 숫자, 이송/회전수/공구, 주석을 구분한다
// 그릴 때 화면에 보이는 줄만 파일 내용에서 꺼내 색을 나누므로, 수십만 줄짜리 NC 파일도 바로 열리고
// 메모리를 더 쓰지 않는다. 미리 해 두는 일은 줄의 시작 위치를 찾는 것뿐이다.
// 창과 메시지 처리만 담당하고 엔진이나 뷰어의 상태는 알지 못한다.
class CodePanel {
public:
    CodePanel(HWND parent, HINSTANCE hinstance);
    ~CodePanel();

    CodePanel(const CodePanel&) = delete;
    CodePanel& operator=(const CodePanel&) = delete;

    HWND hwnd() const { return hwnd_; }

    // 문서 목록을 바꾼다. 보던 문서가 새 목록에도 있으면(이름이 같으면) 계속 그 문서를 보여 준다.
    // 강조한 줄은 지운다.
    void setDocuments(std::vector<CodeDocument> documents);

    // index번째 문서의 line번째 줄(1부터)을 강조하고 보이게 한다.
    void show(std::size_t index, std::uint32_t line);
    // 강조를 지운다. 보던 위치는 그대로 둔다.
    void clearHighlight();

    // 화면 좌표 (x, y)가 코드 영역 위이면 휠 굴림(delta: WM_MOUSEWHEEL의 값)만큼 스크롤하고 true를 돌려준다.
    // 휠 메시지가 프레임 창으로 갔을 때 프레임이 넘겨준다.
    bool wheelAt(int screenX, int screenY, int delta, bool horizontal);

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);     // 패널 (선택 상자, 아래 띠)
    static LRESULT CALLBACK viewProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam); // 코드 영역
    void layout();
    void selectDocument(std::size_t index); // 코드 영역을 그 문서에 맞춘다 (맨 위 줄부터)
    void paintFooter(HDC dc);               // 아래 띠: 색 설명과 줄 수
    void paintView(HDC dc, int width, int height); // 코드 영역: 보이는 줄만 그린다
    void onViewPaint();
    void onScroll(int bar, WPARAM wparam); // 스크롤 막대 조작 (bar: SB_VERT 또는 SB_HORZ)
    void onKey(WPARAM key);
    void wheel(int delta, bool horizontal);
    void scrollTo(int topLine, int leftColumn); // 범위 안으로 맞춰 옮기고 스크롤 막대와 화면을 고친다
    void updateScrollBars();
    int lineCount() const;   // 지금 문서의 줄 수
    int visibleRows() const; // 코드 영역에 온전히 보이는 줄 수 (적어도 1)
    int visibleColumns() const;
    // 지금 문서의 row번째 줄(0부터)을 유니코드로 바꿔 scratch_에 담는다. 글자가 모두 ASCII이면 true.
    bool loadLine(std::size_t row);

    // 문서와 그 줄의 시작 위치
    struct Document {
        CodeDocument source;
        std::vector<std::uint32_t> lineStart; // 줄마다 text 안의 시작 위치. 마지막에 text 길이가 하나 더 들어 있다
        int maxColumns = 0;                   // 가장 긴 줄의 길이 (바이트 수. 가로 스크롤 범위)
    };

    HINSTANCE hinstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND combo_ = nullptr; // 문서 선택 상자
    HWND view_ = nullptr;  // 코드 영역
    HFONT codeFont_ = nullptr; // 고정 폭 글꼴 (줄 번호와 좌표의 자리가 맞게)
    HFONT uiFont_ = nullptr;
    int charWidth_ = 8;    // 고정 폭 글꼴의 글자 폭 (픽셀)
    int charHeight_ = 16;
    int lineHeight_ = 19;  // 줄 간격 (글자 높이 + 여백)

    // 깜박이지 않게, 보이지 않는 비트맵에 다 그린 뒤 화면으로 옮긴다. 크기가 바뀔 때만 다시 만든다.
    HDC backDc_ = nullptr;
    HBITMAP backBitmap_ = nullptr;
    int backWidth_ = 0, backHeight_ = 0;

    std::vector<Document> documents_;
    std::size_t current_ = 0;           // 지금 보여 주는 문서
    std::size_t highlightDocument_ = 0; // 강조한 줄이 있는 문서
    std::uint32_t highlightLine_ = 0;   // 강조한 줄 (1부터). 0이면 없음

    int topLine_ = 0;      // 맨 위에 보이는 줄 (0부터)
    int leftColumn_ = 0;   // 가로로 넘긴 글자 수
    int numberDigits_ = 4; // 줄 번호 칸의 자릿수 (문서의 줄 수에 맞춘다)
    int gutterWidth_ = 0;  // 색 띠 + 줄 번호 칸의 폭 (픽셀)
    int wheelRemainder_ = 0; // 한 칸에 못 미쳐 남은 휠 굴림
    std::wstring scratch_;   // 그릴 줄을 담는 버퍼 (줄마다 새로 잡지 않도록 계속 쓴다)
};

} // namespace dure::viewer
