#pragma once

#include <cstdint>
#include <vector>

#include <vulkan/vulkan.h>

#include "gfx/VulkanDevice.h"

namespace dure::viewer {

// 3차원 형상의 정점. 면과 선이 같은 형식을 쓴다.
struct Vertex {
    float pos[3];
    float normal[3]; // 0이면 조명 없음 (선)
    float color[4];  // RGBA (0~1)
};

// 화면 위에 겹쳐 그리는 2차원 요소의 정점 (삼각형)
struct Vertex2D {
    float pos[2];   // 화면 좌표 (-1~1, 아래쪽이 +)
    float uv[2];    // 글자 텍스처 좌표. 단색은 흰 점을 가리킨다
    float color[4]; // RGBA (0~1)
};

// 형상 위에 입혀 그리는 색 지도. 위에서 내려다본 XY 평면의 격자이고, 형상의 각 점은 자기 XY 위치의 칸 색을 받는다.
// (설계 형상 위에 편차 색을 직접 표시하는 데 쓴다.)
struct ColorMap {
    double minX = 0.0, minY = 0.0;   // 격자가 덮는 범위의 왼쪽 아래 모서리
    double sizeX = 0.0, sizeY = 0.0; // 범위의 가로, 세로 크기 (mm)
    int nx = 0, ny = 0;              // 단계 0의 칸 수
    // 단계별 색. levels[k]는 가로 max(1, nx >> k), 세로 max(1, ny >> k)칸이고, 칸마다 4바이트(RGBA)다.
    // RGB에는 알파를 미리 곱해 둔다. 알파 0은 값이 없는 칸이다 (형상의 원래 색이 보인다).
    // 화면에서 칸이 픽셀보다 작아지면 더 높은 단계를 읽으므로, 높은 단계에는 묶인 칸을 대표하는 색을 넣는다.
    std::vector<std::vector<std::uint8_t>> levels;
};

// 한 프레임에 그릴 내용. 그리는 순서: 배경(2차원) → 3차원 형상 → 전경(2차원)
struct FrameScene {
    float mvp[16] = {};                         // 3차원 형상(면)에 적용할 변환 (열 우선)
    // 선 형상에 적용할 변환. 면 위에 놓인 선(툴패스)이 면에 묻혀 끊겨 보이지 않도록
    // 보는 사람 쪽으로 조금 당긴 것이다 (Camera::viewProjection의 towardEye).
    float lineMvp[16] = {};
    float light[3] = { 0.0f, 0.0f, 1.0f };      // 빛이 오는 방향
    float center[3] = {};                       // 화면 가운데에 오는 점 (면 법선을 정밀하게 구하는 기준)
    std::vector<int> meshes;                    // createMesh가 돌려준 번호들
    int colorMapMesh = -1;                      // meshes 가운데 색 지도를 입혀 그릴 형상 (setColorMap을 해 둔 경우만)

    const std::vector<Vertex2D>* overlay = nullptr; // 2차원 삼각형. 앞쪽 backgroundCount개가 배경
    std::uint32_t backgroundCount = 0;

    // 글자 텍스처가 바뀌었으면 새 내용(kTextAtlasSize x kTextAtlasSize, 1바이트/픽셀), 아니면 nullptr
    const std::uint8_t* atlasPixels = nullptr;
};

// 스왑체인(화면에 보여 줄 이미지 묶음), 깊이 버퍼, 파이프라인, 형상 버퍼, 글자 텍스처를 관리하고
// 한 프레임을 그리는 절차를 담당한다.
class Renderer {
public:
    static constexpr int kTextAtlasSize = 1024;

    // vsync가 false이면 화면 주사율을 기다리지 않고 그리는 대로 표시한다 (성능 측정용. 장치가 지원할 때만).
    Renderer(VulkanDevice& device, int width, int height, bool vsync = true);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // 창 크기가 바뀌었음을 알린다. 다음 프레임에서 스왑체인을 다시 만든다.
    void resize(int width, int height);

    // 형상을 GPU 버퍼에 올리고 번호를 돌려준다.
    // lines가 true이면 선(정점 2개씩), 아니면 삼각형(정점 3개씩)이다.
    // indices가 비어 있으면 정점 순서대로 그린다.
    // faceNormals가 true이면 정점의 법선을 쓰지 않고, 그릴 때 삼각형마다 면 법선을 구해 밝기를 정한다.
    // 이웃 삼각형이 정점을 함께 쓰면서도(정점 수가 1/6쯤으로 준다) 면마다 밝기가 다른 형상에 쓴다.
    int createMesh(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices,
                   bool lines, bool faceNormals = false);
    void destroyMesh(int id);

    // 색 지도를 GPU 텍스처로 올린다 (한 번에 하나. 이미 있으면 바꾼다). FrameScene::colorMapMesh가 이것을 입고 그려진다.
    void setColorMap(const ColorMap& map);
    void clearColorMap();
    bool hasColorMap() const { return colorMapImage_.image != VK_NULL_HANDLE; }
    int maxTextureSize() const; // 텍스처 한 변의 최대 칸 수

    // 한 프레임을 그려 화면에 표시한다.
    // 창이 최소화되어 그릴 수 없으면 아무것도 하지 않고 false를 돌려준다.
    bool drawFrame(const FrameScene& scene);

    VkExtent2D extent() const { return extent_; }
    std::uint32_t imageCount() const { return static_cast<std::uint32_t>(images_.size()); }
    int sampleCount() const { return static_cast<int>(samples_); } // 안티에일리어싱 표본 수

private:
    // GPU 버퍼 하나와 그 메모리. mapped는 CPU에서 쓸 수 있는 주소 (GPU 전용 메모리에 둔 버퍼는 nullptr).
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };
    // GPU 이미지 하나와 그 메모리, 뷰
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    struct Mesh {
        Buffer vertices;
        Buffer indices;
        std::uint32_t vertexCount = 0;
        std::uint32_t indexCount = 0;
        bool lines = false;
        bool faceNormals = false;
        bool used = false;
    };

    void chooseSampleCount();
    void createSwapchain();  // 기존 스왑체인이 있으면 교체한다
    void destroySwapchainViews();
    void createRenderTargets();  // 깊이 버퍼와 다중 표본 색 버퍼 (스왑체인과 같은 크기)
    void destroyRenderTargets();
    void createFrameObjects();
    void createTextTexture();
    void createPipelines();
    VkPipeline createMeshPipeline(VkShaderModule vert, VkShaderModule frag, VkPrimitiveTopology topology,
                                  VkPipelineLayout layout);
    VkPipeline createUiPipeline(VkShaderModule vert, VkShaderModule frag);
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool gpuOnly = false);
    // 내용이 바뀌지 않는 버퍼(형상의 정점, 인덱스)를 GPU 전용 메모리에 만든다. data는 중간 버퍼(staging)에 담기고,
    // copyStaged를 불러야 GPU 쪽으로 복사된다.
    struct Staged {
        Buffer staging; // 비어 있으면 복사할 것이 없다 (GPU 메모리가 모자라 target에 바로 담았다)
        Buffer target;
    };
    Staged createStaticBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
    void copyStaged(Staged* items, std::size_t count); // 한 번의 제출로 모두 복사하고 끝나기를 기다린다
    void destroyBuffer(Buffer& buffer);
    Image createImage(VkFormat format, VkExtent2D extent, VkSampleCountFlagBits samples,
                      VkImageUsageFlags usage, VkImageAspectFlags aspect, std::uint32_t mipLevels = 1);
    void destroyImage(Image& image);
    std::uint32_t findMemoryType(std::uint32_t typeBits, VkMemoryPropertyFlags flags) const;
    void destroy(); // 여러 번 불러도 안전하다
    void recordCommands(std::uint32_t imageIndex, const FrameScene& scene,
                        std::uint32_t overlayCount, bool uploadAtlas);

    VulkanDevice& dev_;
    int width_ = 0;
    int height_ = 0;
    bool vsync_ = true;
    bool swapchainDirty_ = false; // true이면 다음 프레임 전에 스왑체인을 다시 만든다

    VkSurfaceFormatKHR surfaceFormat_{};
    const VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;

    // 스왑체인과 이미지별 자원
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    std::vector<VkSemaphore> renderFinished_; // 이미지마다 하나: 그리기 완료 → 화면 표시

    Image depth_;     // 깊이 버퍼
    Image msaaColor_; // 다중 표본 색 버퍼. 다 그린 뒤 스왑체인 이미지로 합쳐진다 (samples_ > 1일 때만)

    // 파이프라인 (셰이더와 그리기 상태의 묶음)
    VkPipelineLayout meshLayout_ = VK_NULL_HANDLE;
    VkPipeline trianglePipeline_ = VK_NULL_HANDLE;
    VkPipeline linePipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout mapLayout_ = VK_NULL_HANDLE; // 색 지도를 입혀 그리는 면
    VkPipeline mapPipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout uiLayout_ = VK_NULL_HANDLE;
    VkPipeline uiPipeline_ = VK_NULL_HANDLE;

    // 글자 텍스처와 셰이더 연결 정보
    Image textImage_;
    VkImageLayout textLayout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    VkSampler textSampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout textSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet textSet_ = VK_NULL_HANDLE;
    Buffer atlasStaging_; // 텍스처로 복사하기 전에 거치는 버퍼

    // 색 지도 텍스처 (setColorMap)
    Image colorMapImage_;
    VkSampler colorMapSampler_ = VK_NULL_HANDLE;
    VkDescriptorSet colorMapSet_ = VK_NULL_HANDLE;
    float colorMapRect_[4] = {}; // 셰이더에 넘기는 범위: minX, minY, 1 / sizeX, 1 / sizeY

    // 형상 버퍼
    std::vector<Mesh> meshes_;
    Buffer overlayBuffer_; // 매 프레임 다시 채우는 2차원 요소

    // 프레임 자원 (동시에 한 프레임만 진행)
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkSemaphore imageAvailable_ = VK_NULL_HANDLE; // 이미지 확보 → 그리기 시작
    VkFence frameDone_ = VK_NULL_HANDLE;          // 이전 프레임의 그리기 완료
};

} // namespace dure::viewer
