#include "gfx/VulkanDevice.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace dure::viewer {

namespace {

const char* const kValidationLayer = "VK_LAYER_KHRONOS_validation";

std::atomic<int> g_validationIssues{ 0 };

// 검증 레이어의 경고와 오류를 stderr로 출력한다.
VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT /*types*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void* /*userData*/) {
    ++g_validationIssues;
    const char* level = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ? "error" : "warning";
    std::fprintf(stderr, "vulkan %s: %s\n", level, data->pMessage);
    return VK_FALSE;
}

bool hasLayer(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const VkLayerProperties& l : layers) {
        if (std::strcmp(l.layerName, name) == 0) return true;
    }
    return false;
}

bool hasDeviceExtension(VkPhysicalDevice gpu, const char* name) {
    std::uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, exts.data());
    for (const VkExtensionProperties& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

// 그리기와 이 표면으로의 화면 표시를 모두 지원하는 큐 패밀리를 찾는다. 없으면 false.
bool findQueueFamily(VkPhysicalDevice gpu, VkSurfaceKHR surface, std::uint32_t& family) {
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &present);
        if (present) {
            family = i;
            return true;
        }
    }
    return false;
}

} // namespace

void vkCheck(VkResult result, const char* what) {
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string("vulkan: ") + what + " failed (VkResult "
                                 + std::to_string(static_cast<int>(result)) + ")");
    }
}

int VulkanDevice::validationIssueCount() {
    return g_validationIssues.load();
}

VulkanDevice::VulkanDevice(HINSTANCE hinstance, HWND hwnd) {
    try {
        createInstance();
        createSurface(hinstance, hwnd);
        pickPhysicalDevice();
        createDevice();
    } catch (...) {
        // 생성자에서 예외가 나가면 소멸자가 불리지 않으므로 여기서 정리한다.
        destroy();
        throw;
    }
}

VulkanDevice::~VulkanDevice() {
    destroy();
}

void VulkanDevice::destroy() {
    if (device_) {
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (debugMessenger_) {
        const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy) destroy(instance_, debugMessenger_, nullptr);
        debugMessenger_ = VK_NULL_HANDLE;
    }
    if (instance_) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

void VulkanDevice::createInstance() {
    // 설치된 Vulkan 런타임이 1.3을 지원하는지 먼저 확인한다.
    std::uint32_t loaderVersion = VK_API_VERSION_1_0;
    vkEnumerateInstanceVersion(&loaderVersion);
    if (loaderVersion < VK_API_VERSION_1_3) {
        throw std::runtime_error("vulkan: Vulkan 1.3 is required; update the graphics driver");
    }
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "DureViewer";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "Dure";
    app.apiVersion = VK_API_VERSION_1_3; // 동적 렌더링과 synchronization2를 쓴다

    std::vector<const char*> extensions = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
    };
    std::vector<const char*> layers;

    // 디버그 빌드에서는 검증 레이어가 설치되어 있으면 켠다.
    bool useValidation = false;
#ifndef NDEBUG
    useValidation = hasLayer(kValidationLayer);
#endif
    if (useValidation) {
        layers.push_back(kValidationLayer);
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    vkCheck(vkCreateInstance(&info, nullptr, &instance_), "vkCreateInstance");

    if (useValidation) {
        VkDebugUtilsMessengerCreateInfoEXT dbg{};
        dbg.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT
                            | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
                        | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                        | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dbg.pfnUserCallback = &debugCallback;
        // 확장 함수는 로더에서 직접 주소를 얻어야 한다.
        const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        if (create) {
            vkCheck(create(instance_, &dbg, nullptr, &debugMessenger_),
                    "vkCreateDebugUtilsMessengerEXT");
        }
    }
}

void VulkanDevice::createSurface(HINSTANCE hinstance, HWND hwnd) {
    VkWin32SurfaceCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    info.hinstance = hinstance;
    info.hwnd = hwnd;
    vkCheck(vkCreateWin32SurfaceKHR(instance_, &info, nullptr, &surface_),
            "vkCreateWin32SurfaceKHR");
}

void VulkanDevice::pickPhysicalDevice() {
    std::uint32_t count = 0;
    vkCheck(vkEnumeratePhysicalDevices(instance_, &count, nullptr), "vkEnumeratePhysicalDevices");
    std::vector<VkPhysicalDevice> gpus(count);
    if (count > 0) {
        vkCheck(vkEnumeratePhysicalDevices(instance_, &count, gpus.data()),
                "vkEnumeratePhysicalDevices");
    }

    // 조건을 만족하는 장치 중 외장 그래픽 카드를 우선한다.
    int bestScore = -1;
    for (VkPhysicalDevice gpu : gpus) {
        std::uint32_t family = 0;
        if (!hasDeviceExtension(gpu, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        if (!findQueueFamily(gpu, surface_, family)) continue;

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        if (props.apiVersion < VK_API_VERSION_1_3) continue;

        // 이 뷰어가 쓰는 1.3 기능을 장치가 지원하는지 확인한다.
        VkPhysicalDeviceVulkan13Features features13{};
        features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceFeatures2 features{};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &features13;
        vkGetPhysicalDeviceFeatures2(gpu, &features);
        if (!features13.dynamicRendering || !features13.synchronization2) continue;        int score = 0;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 2;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 1;

        if (score > bestScore) {
            bestScore = score;
            physicalDevice_ = gpu;
            queueFamily_ = family;
            gpuName_ = props.deviceName;
        }
    }
    if (physicalDevice_ == VK_NULL_HANDLE) {
        throw std::runtime_error("vulkan: no graphics device with Vulkan 1.3 support found");
    }
}

void VulkanDevice::createDevice() {
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = queueFamily_;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    const char* const extensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

    // 사용할 1.3 기능을 켠다.
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE; // 렌더 패스 없이 그리기
    features13.synchronization2 = VK_TRUE; // 단순해진 동기화 API

    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext = &features13;    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extensions;
    vkCheck(vkCreateDevice(physicalDevice_, &info, nullptr, &device_), "vkCreateDevice");

    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
}

} // namespace dure::viewer
