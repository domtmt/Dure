#include "platform/FileDialog.h"

#include <commdlg.h>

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

} // namespace dure::viewer
