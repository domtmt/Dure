#include "platform/FileDialog.h"

#include <commdlg.h>

#include <cwchar>

namespace dure::viewer {

std::optional<std::filesystem::path> showOpenFileDialog(HWND owner, const wchar_t* title,
                                                        const wchar_t* filter) {
    wchar_t buffer[MAX_PATH * 4] = L"";

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrTitle = title;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buffer));
    // NOCHANGEDIR: 대화 상자가 현재 작업 디렉터리를 바꾸지 않게 한다.
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;

    if (!GetOpenFileNameW(&ofn)) return std::nullopt;
    return std::filesystem::path(buffer);
}

std::vector<std::filesystem::path> showOpenFilesDialog(HWND owner, const wchar_t* title,
                                                       const wchar_t* filter) {
    std::vector<wchar_t> buffer(64 * 1024, L'\0'); // 파일 이름 여러 개가 들어가므로 넉넉히

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrTitle = title;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY |
                OFN_ALLOWMULTISELECT | OFN_EXPLORER;

    std::vector<std::filesystem::path> paths;
    if (!GetOpenFileNameW(&ofn)) return paths;

    // 하나만 고르면 전체 경로 하나가, 여러 개를 고르면 "폴더\0이름1\0이름2\0\0"이 들어온다.
    const wchar_t* p = buffer.data();
    const std::filesystem::path first(p);
    p += std::wcslen(p) + 1;
    if (*p == L'\0') {
        paths.push_back(first);
    } else {
        for (; *p != L'\0'; p += std::wcslen(p) + 1) paths.push_back(first / p);
    }
    return paths;
}

} // namespace dure::viewer
