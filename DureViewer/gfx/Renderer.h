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

// 한 프레임에 그릴 내용. 그리는 순서: 배경(2차원) → 3차원 형상 → 전경(2차원)
struct FrameScene {
    float mvp[16] = {};                         // 3차원 형상에 적용할 변환 (열 우선)
    float light[3] = { 0.0f, 0.0f, 1.0f };      // 빛이 오는 방향
    std::vector<int> meshes;                    // createMesh가 돌려준 번호들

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

    Renderer(VulkanDevice& device, int width, int height);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // 창 크기가 바뀌었음을 알린다. 다음 프레임에서 스왑체인을 다시 만든다.
    void resize(int width, int height);

    // 형상을 GPU 버퍼에 올리고 번호를 돌려준다.
    // lines가 true이면 선(정점 2개씩), 아니면 삼각형(정점 3개씩)이다.
    // indices가 비어 있으면 정점 순서대로 그린다.
    int createMesh(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices,
                   bool lines);
    void destroyMesh(int id);

    // 한 프레임을 그려 화면에 표시한다.
    // 창이 최소화되어 그릴 수 없으면 아무것도 하지 않고 false를 돌려준다.
    bool drawFrame(const FrameScene& scene);

    VkExtent2D extent() const { return extent_; }
    std::uint32_t imageCount() const { return static_cast<std::uint32_t>(images_.size()); }
    int sampleCount() const { return static_cast<int>(samples_); } // 안티에일리어싱 표본 수

private:
    // GPU 버퍼 하나와 그 메모리. mapped는 CPU에서 쓸 수 있는 주소.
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
    VkPipeline createMeshPipeline(VkShaderModule vert, VkShaderModule frag, VkPrimitiveTopology topology);
    VkPipeline createUiPipeline(VkShaderModule vert, VkShaderModule frag);
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage);
    void destroyBuffer(Buffer& buffer);
    Image createImage(VkFormat format, VkExtent2D extent, VkSampleCountFlagBits samples,
                      VkImageUsageFlags usage, VkImageAspectFlags aspect);
    void destroyImage(Image& image);
    std::uint32_t findMemoryType(std::uint32_t typeBits, VkMemoryPropertyFlags flags) const;
    void destroy(); // 여러 번 불러도 안전하다
    void recordCommands(std::uint32_t imageIndex, const FrameScene& scene,
                        std::uint32_t overlayCount, bool uploadAtlas);

    VulkanDevice& dev_;
    int width_ = 0;
    int height_ = 0;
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
