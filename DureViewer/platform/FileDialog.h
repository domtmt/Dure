#pragma once

#include <windows.h>

#include <filesystem>
#include <optional>
#include <vector>

namespace dure::viewer {

// 파일 열기 대화 상자를 띄운다. 사용자가 취소하면 빈 값을 돌려준다.
// filter는 "설명\0*.확장자\0...\0" 형식 (Win32 규칙).
std::optional<std::filesystem::path> showOpenFileDialog(HWND owner, const wchar_t* title,
                                                        const wchar_t* filter);

// 여러 파일을 한 번에 고를 수 있는 파일 열기 대화 상자. 사용자가 취소하면 빈 목록을 돌려준다.
std::vector<std::filesystem::path> showOpenFilesDialog(HWND owner, const wchar_t* title,
                                                       const wchar_t* filter);

} // namespace dure::viewer
