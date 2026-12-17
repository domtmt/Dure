// DureViewer: 가공 검증 결과를 화면으로 보여 주는 뷰어.
// 메뉴에서 설계 형상(STL, STEP, IGES)과 NC 파일을 열고 검증을 실행하면, 가공 후 형상을 편차 색과 NC 줄 번호 레이블로 보여 준다.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

#include "app/ViewerApp.h"
#include "gfx/Renderer.h"
#include "gfx/VulkanDevice.h"
#include "platform/MainFrame.h"

namespace {

void printUsage() {
    std::fprintf(stderr,
        "usage: dureviewer [design.stl|.stp|.igs] [program.nc|.h ...] [options]\n"
        "options:\n"
        "  --verify          run verification at startup (needs both files)\n"
        "  --frames <count>  exit after drawing <count> frames (for automated checks)\n"
        "  --on-stock        show the deviation colors on the cut stock (default: on the design shape)\n"
        "  --no-vsync        do not wait for the display refresh (to measure frame time)\n");
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    bool verifyAtStartup = false;
    bool vsync = true;
    bool onDesign = true;
    long maxFrames = 0; // 0이면 창을 닫을 때까지 실행
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            maxFrames = std::strtol(argv[++i], nullptr, 10);
        } else if (std::strcmp(argv[i], "--no-vsync") == 0) {
            vsync = false;
        } else if (std::strcmp(argv[i], "--on-stock") == 0) {
            onDesign = false;
        } else if (std::strcmp(argv[i], "--verify") == 0) {
            verifyAtStartup = true;
        } else if (std::strncmp(argv[i], "--", 2) != 0) {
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
        // 창과 그리기를 맡는 이 스레드의 우선순위를 한 단계 올린다. 읽기, 검증 준비, 검증은 작업 스레드들이
        // 모든 코어를 쓰는데, 그동안에도 마우스 조작과 화면 갱신이 밀리지 않게 하기 위해서다.
        // (이 스레드는 대부분의 시간을 화면 주사율을 기다리며 쉬므로 작업 속도에는 거의 영향이 없다.)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        MainFrame frame(L"Dure Viewer", 1280, 720);
        VulkanDevice device(frame.hinstance(), frame.viewHwnd());
        Renderer renderer(device, frame.viewWidth(), frame.viewHeight(), vsync);
        ViewerApp app(frame, renderer);
        app.setGpuName(device.gpuName());
        app.setShowOnDesign(onDesign);

        std::printf("gpu: %s\n", device.gpuName().c_str());
        std::printf("validation: %s\n", device.validationEnabled() ? "on" : "off");
        std::printf("swapchain: %u x %u, %u images, %dx antialiasing\n",
                    renderer.extent().width, renderer.extent().height, renderer.imageCount(),
                    renderer.sampleCount());

        // 명령줄로 받은 파일을 연다. 설계 형상은 다른 스레드에서 읽기 시작하고 바로 돌아온다.
        if (files.size() >= 1) app.openDesign(files[0]);
        // 첫 파일이 설계 형상이고, 그 뒤는 모두 NC 프로그램이다 (적은 순서가 가공 순서).
        // NC 프로그램도 다른 스레드에서 읽는다. 읽지 못한 파일은 콘솔에 오류를 적고 건너뛴다.
        if (files.size() >= 2) {
            app.openPrograms(std::vector<std::filesystem::path>(files.begin() + 1, files.end()), false);
        }
        if (verifyAtStartup) app.runVerificationWhenReady(); // 설계 형상과 NC 프로그램을 다 읽은 뒤 시작된다

        long frames = 0;
        double frameSeconds = 0.0; // 센 프레임들을 그리는 데 걸린 시간의 합 (수직 동기를 기다린 시간 포함)
        while (frame.pumpMessages()) {
            // 메뉴 명령 처리
            int command = 0;
            while (frame.pollCommand(command)) app.handleCommand(command);
            app.update(); // 다른 스레드의 작업(읽기, 검증)이 끝났으면 결과를 받는다

            if (frame.consumeResized()) {
                renderer.resize(frame.viewWidth(), frame.viewHeight());
            }
            app.applyInput(frame.consumeInput(), frame.viewHeight());
            // 뷰 영역을 클릭했으면 검증 결과 형상에서 그 위치를 고른다.
            int clickX = 0, clickY = 0;
            if (frame.consumeClick(clickX, clickY)) {
                app.pick(clickX, clickY, frame.viewWidth(), frame.viewHeight());
            }
            const auto drawStart = std::chrono::steady_clock::now();
            if (!app.drawFrame(frame.viewWidth(), frame.viewHeight())) {
                Sleep(10); // 최소화 등으로 그릴 수 없을 때는 잠시 쉰다
                continue;
            }
            if (!app.busy()) { // --frames는 읽기와 검증이 끝난 뒤의 프레임만 센다
                ++frames;
                frameSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - drawStart).count();
            }
            if (maxFrames > 0 && frames >= maxFrames) break;
        }

        // 평균 프레임 시간: 수직 동기(보통 60 Hz, 16.7 ms)보다 길면 그리기가 화면 주사율을 따라가지 못한 것이다.
        std::printf("frames: %ld, average %.1f ms, validation issues: %d\n", frames,
                    frames > 0 ? frameSeconds * 1000.0 / frames : 0.0, VulkanDevice::validationIssueCount());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
