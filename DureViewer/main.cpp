// DureViewer: 가공 검증 결과를 화면으로 보여 주는 뷰어.
// 메뉴에서 STL과 NC 파일을 열고 검증을 실행하면, 가공 후 형상을 편차 색과 NC 줄 번호 레이블로 보여 준다.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "app/ViewerApp.h"
#include "gfx/Renderer.h"
#include "gfx/VulkanDevice.h"
#include "platform/MainFrame.h"

namespace {

void printUsage() {
    std::fprintf(stderr,
        "usage: dureviewer [design.stl] [program.nc] [options]\n"
        "options:\n"
        "  --verify          run verification at startup (needs both files)\n"
        "  --frames <count>  exit after drawing <count> frames (for automated checks)\n");
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    bool verifyAtStartup = false;
    long maxFrames = 0; // 0이면 창을 닫을 때까지 실행
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            maxFrames = std::strtol(argv[++i], nullptr, 10);
        } else if (std::strcmp(argv[i], "--verify") == 0) {
            verifyAtStartup = true;
        } else if (std::strncmp(argv[i], "--", 2) != 0 && files.size() < 2) {
            files.push_back(argv[i]);
        } else {
            printUsage();
            return 2;
        }
    }

    try {
        using namespace dure::viewer;

        // 선언 순서가 중요하다. 없어질 때는 반대 순서이므로
        // 렌더러 → Vulkan 장치 → 창 순서로 정리된다.
        MainFrame frame(L"Dure Viewer", 1280, 720);
        VulkanDevice device(frame.hinstance(), frame.viewHwnd());
        Renderer renderer(device, frame.viewWidth(), frame.viewHeight());
        ViewerApp app(frame, renderer);
        app.setGpuName(device.gpuName());

        std::printf("gpu: %s\n", device.gpuName().c_str());
        std::printf("validation: %s\n", device.validationEnabled() ? "on" : "off");
        std::printf("swapchain: %u x %u, %u images, %dx antialiasing\n",
                    renderer.extent().width, renderer.extent().height, renderer.imageCount(),
                    renderer.sampleCount());

        // 명령줄로 받은 파일을 연다. 여기서 난 오류는 프로그램 오류로 처리한다.
        if (files.size() >= 1) app.openDesign(files[0]);
        if (files.size() >= 2) app.openProgram(files[1]);
        if (verifyAtStartup) app.runVerification();

        long frames = 0;
        while (frame.pumpMessages()) {
            // 메뉴 명령 처리
            int command = 0;
            while (frame.pollCommand(command)) app.handleCommand(command);

            if (frame.consumeResized()) {
                renderer.resize(frame.viewWidth(), frame.viewHeight());
            }
            app.applyInput(frame.consumeInput(), frame.viewHeight());
            if (!app.drawFrame(frame.viewWidth(), frame.viewHeight())) {
                Sleep(10); // 최소화 등으로 그릴 수 없을 때는 잠시 쉰다
                continue;
            }
            ++frames;
            if (maxFrames > 0 && frames >= maxFrames) break;
        }

        std::printf("frames: %ld, validation issues: %d\n", frames,
                    VulkanDevice::validationIssueCount());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
