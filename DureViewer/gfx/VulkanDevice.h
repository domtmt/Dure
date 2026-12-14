#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

#include <vulkan/vulkan.h>

namespace dure::viewer {

// VkResult가 성공이 아니면 what을 담은 std::runtime_error를 던진다.
void vkCheck(VkResult result, const char* what);

// Vulkan 인스턴스, 창 표면, 물리 장치 선택, 논리 장치와 큐를 묶어 관리한다.
// 프로그램이 실행되는 동안 한 번 만들어 끝까지 쓴다.
class VulkanDevice {
public:
    VulkanDevice(HINSTANCE hinstance, HWND hwnd);
    ~VulkanDevice();

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    VkInstance instance() const { return instance_; }
    VkSurfaceKHR surface() const { return surface_; }
    VkPhysicalDevice physicalDevice() const { return physicalDevice_; }
    VkDevice device() const { return device_; }
    VkQueue queue() const { return queue_; }             // 그리기와 화면 표시를 함께 하는 큐
    std::uint32_t queueFamily() const { return queueFamily_; }

    const std::string& gpuName() const { return gpuName_; }
    bool validationEnabled() const { return debugMessenger_ != VK_NULL_HANDLE; }

    // 검증 레이어가 보고한 경고와 오류의 누적 횟수
    static int validationIssueCount();

private:
    void createInstance();
    void createSurface(HINSTANCE hinstance, HWND hwnd);
    void pickPhysicalDevice();
    void createDevice();
    void destroy(); // 만든 순서의 반대로 없앤다. 여러 번 불러도 안전하다

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::uint32_t queueFamily_ = 0;
    std::string gpuName_;
};

} // namespace dure::viewer
