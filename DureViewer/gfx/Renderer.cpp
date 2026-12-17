#include "gfx/Renderer.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace dure::viewer {

namespace {

// 빌드할 때 glslc가 shaders 폴더의 GLSL을 SPIR-V 숫자 배열(.inc)로 바꿔 둔다.
const std::uint32_t kMeshVertSpv[] =
#include "mesh.vert.inc"
;
const std::uint32_t kMeshFragSpv[] =
#include "mesh.frag.inc"
;
const std::uint32_t kMeshMapFragSpv[] =
#include "mesh_map.frag.inc"
;
const std::uint32_t kUiVertSpv[] =
#include "ui.vert.inc"
;
const std::uint32_t kUiFragSpv[] =
#include "ui.frag.inc"
;

// 3차원 셰이더로 넘기는 상수. 셰이더의 PushConstants와 배치가 같아야 한다.
struct PushConstants {
    float mvp[16];
    float light[4];  // w: 1이면 면 법선을 셰이더에서 구한다 (Mesh::faceNormals)
    float center[4]; // 화면 가운데에 오는 점
    float map[4];    // 색 지도의 범위 (colorMapRect_)
};

// 표면이 지원하는 형식 중 BGRA 8비트(sRGB 변환 없음)를 우선 고른다.
VkSurfaceFormatKHR chooseSurfaceFormat(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
    std::uint32_t count = 0;
    vkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr),
            "vkGetPhysicalDeviceSurfaceFormatsKHR");
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data()),
            "vkGetPhysicalDeviceSurfaceFormatsKHR");
    if (formats.empty()) {
        throw std::runtime_error("vulkan: surface has no formats");
    }
    for (const VkSurfaceFormatKHR& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM
            && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return f;
        }
    }
    return formats.front();
}

// 이미지의 레이아웃(용도별 상태)을 바꾸는 명령을 기록한다.
void transitionImage(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                     VkImageLayout oldLayout, VkImageLayout newLayout,
                     VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                     VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    barrier.subresourceRange.layerCount = 1;

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

VkShaderModule createShader(VkDevice device, const std::uint32_t* code, std::size_t bytes) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    vkCheck(vkCreateShaderModule(device, &info, nullptr, &module), "vkCreateShaderModule");
    return module;
}

} // namespace

Renderer::Renderer(VulkanDevice& device, int width, int height, bool vsync)
    : dev_(device), width_(width), height_(height), vsync_(vsync) {
    try {
        surfaceFormat_ = chooseSurfaceFormat(dev_.physicalDevice(), dev_.surface());
        chooseSampleCount();
        createFrameObjects();
        createTextTexture();
        createPipelines();
        createSwapchain();
    } catch (...) {
        destroy();
        throw;
    }
}

Renderer::~Renderer() {
    destroy();
}

void Renderer::destroy() {
    const VkDevice d = dev_.device();
    if (!d) return;
    vkDeviceWaitIdle(d); // 진행 중인 그리기가 끝난 뒤에 자원을 없앤다

    for (Mesh& m : meshes_) {
        destroyBuffer(m.vertices);
        destroyBuffer(m.indices);
    }
    meshes_.clear();
    destroyBuffer(overlayBuffer_);
    destroyBuffer(atlasStaging_);

    if (uiPipeline_) { vkDestroyPipeline(d, uiPipeline_, nullptr); uiPipeline_ = VK_NULL_HANDLE; }
    if (mapPipeline_) { vkDestroyPipeline(d, mapPipeline_, nullptr); mapPipeline_ = VK_NULL_HANDLE; }
    if (mapLayout_) { vkDestroyPipelineLayout(d, mapLayout_, nullptr); mapLayout_ = VK_NULL_HANDLE; }
    if (trianglePipeline_) { vkDestroyPipeline(d, trianglePipeline_, nullptr); trianglePipeline_ = VK_NULL_HANDLE; }
    if (linePipeline_) { vkDestroyPipeline(d, linePipeline_, nullptr); linePipeline_ = VK_NULL_HANDLE; }
    if (uiLayout_) { vkDestroyPipelineLayout(d, uiLayout_, nullptr); uiLayout_ = VK_NULL_HANDLE; }
    if (meshLayout_) { vkDestroyPipelineLayout(d, meshLayout_, nullptr); meshLayout_ = VK_NULL_HANDLE; }

    if (descriptorPool_) { vkDestroyDescriptorPool(d, descriptorPool_, nullptr); descriptorPool_ = VK_NULL_HANDLE; }
    if (textSetLayout_) { vkDestroyDescriptorSetLayout(d, textSetLayout_, nullptr); textSetLayout_ = VK_NULL_HANDLE; }
    if (textSampler_) { vkDestroySampler(d, textSampler_, nullptr); textSampler_ = VK_NULL_HANDLE; }
    if (colorMapSampler_) { vkDestroySampler(d, colorMapSampler_, nullptr); colorMapSampler_ = VK_NULL_HANDLE; }
    destroyImage(colorMapImage_);
    destroyImage(textImage_);

    destroyRenderTargets();
    destroySwapchainViews();
    if (swapchain_) { vkDestroySwapchainKHR(d, swapchain_, nullptr); swapchain_ = VK_NULL_HANDLE; }
    if (frameDone_) { vkDestroyFence(d, frameDone_, nullptr); frameDone_ = VK_NULL_HANDLE; }
    if (imageAvailable_) { vkDestroySemaphore(d, imageAvailable_, nullptr); imageAvailable_ = VK_NULL_HANDLE; }
    if (commandPool_) { vkDestroyCommandPool(d, commandPool_, nullptr); commandPool_ = VK_NULL_HANDLE; }
}

void Renderer::resize(int width, int height) {
    width_ = width;
    height_ = height;
    swapchainDirty_ = true;
}

// 안티에일리어싱: 색과 깊이 버퍼가 모두 4배 표본을 지원하면 쓴다. 아니면 끈다.
void Renderer::chooseSampleCount() {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(dev_.physicalDevice(), &props);
    const VkSampleCountFlags supported = props.limits.framebufferColorSampleCounts
                                       & props.limits.framebufferDepthSampleCounts;
    samples_ = (supported & VK_SAMPLE_COUNT_4_BIT) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
}

// ---------------------------------------------------------------------------
// 버퍼와 이미지
// ---------------------------------------------------------------------------

std::uint32_t Renderer::findMemoryType(std::uint32_t typeBits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(dev_.physicalDevice(), &props);
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) {
            return i;
        }
    }
    throw std::runtime_error("vulkan: no suitable memory type");
}

// 버퍼를 만든다.
//   gpuOnly = false: CPU에서 바로 쓸 수 있는(매핑된) 버퍼. 매 프레임 다시 채우는 것(2차원 요소)과 복사용 중간 버퍼에 쓴다.
//                    외장 GPU에서는 이 메모리가 본체 메모리에 있어, GPU가 그릴 때마다 가져다 읽느라 느리다.
//   gpuOnly = true : GPU 전용 메모리의 버퍼. CPU에서는 쓸 수 없고 다른 버퍼에서 복사해 넣는다 (createStaticBuffer).
Renderer::Buffer Renderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool gpuOnly) {
    const VkDevice d = dev_.device();
    Buffer b;
    b.size = size;
    try {
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vkCheck(vkCreateBuffer(d, &info, nullptr, &b.buffer), "vkCreateBuffer");

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(d, b.buffer, &req);
        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = findMemoryType(
            req.memoryTypeBits,
            gpuOnly ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                    : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkCheck(vkAllocateMemory(d, &alloc, nullptr, &b.memory), "vkAllocateMemory");
        vkCheck(vkBindBufferMemory(d, b.buffer, b.memory, 0), "vkBindBufferMemory");
        if (!gpuOnly) vkCheck(vkMapMemory(d, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped), "vkMapMemory");
    } catch (...) {
        destroyBuffer(b);
        throw;
    }
    return b;
}

// 형상 버퍼는 한 번 올리면 바뀌지 않으므로 GPU 전용 메모리에 둔다.
// CPU에서 쓸 수 있는 중간 버퍼에 먼저 담아 두고, copyStaged에서 GPU에게 복사를 시킨다.
Renderer::Staged Renderer::createStaticBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
    Staged s;
    try {
        s.target = createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    } catch (const std::exception&) {
        // GPU 메모리가 모자라면 느리더라도 CPU 쪽 메모리의 버퍼를 형상 버퍼로 쓴다.
        s.target = createBuffer(size, usage);
        std::memcpy(s.target.mapped, data, static_cast<std::size_t>(size));
        return s;
    }
    try {
        s.staging = createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    } catch (...) {
        destroyBuffer(s.target);
        throw;
    }
    std::memcpy(s.staging.mapped, data, static_cast<std::size_t>(size));
    return s;
}

// 중간 버퍼의 내용을 GPU 전용 버퍼로 복사하고, 끝나기를 기다렸다가 중간 버퍼를 없앤다.
// 실패하면 중간 버퍼만 없애고 예외를 던진다 (target은 부른 쪽이 없앤다).
void Renderer::copyStaged(Staged* items, std::size_t count) {
    const VkDevice d = dev_.device();
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    const auto cleanup = [&] {
        if (cmd) vkFreeCommandBuffers(d, commandPool_, 1, &cmd);
        for (std::size_t i = 0; i < count; ++i) destroyBuffer(items[i].staging);
    };
    try {
        bool any = false;
        for (std::size_t i = 0; i < count; ++i) any = any || items[i].staging.buffer != VK_NULL_HANDLE;
        if (any) {
            // 매 프레임 쓰는 명령 버퍼와 따로, 이 복사에만 쓰는 명령 버퍼를 만든다.
            VkCommandBufferAllocateInfo allocInfo{};
            allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocInfo.commandPool = commandPool_;
            allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;
            vkCheck(vkAllocateCommandBuffers(d, &allocInfo, &cmd), "vkAllocateCommandBuffers");

            VkCommandBufferBeginInfo begin{};
            begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkCheck(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");
            for (std::size_t i = 0; i < count; ++i) {
                if (!items[i].staging.buffer) continue;
                VkBufferCopy region{};
                region.size = items[i].staging.size;
                vkCmdCopyBuffer(cmd, items[i].staging.buffer, items[i].target.buffer, 1, &region);
            }
            vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

            VkCommandBufferSubmitInfo cmdInfo{};
            cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
            cmdInfo.commandBuffer = cmd;
            VkSubmitInfo2 submit{};
            submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
            submit.commandBufferInfoCount = 1;
            submit.pCommandBufferInfos = &cmdInfo;
            vkCheck(vkQueueSubmit2(dev_.queue(), 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit2");
            vkCheck(vkQueueWaitIdle(dev_.queue()), "vkQueueWaitIdle"); // 복사가 끝나야 중간 버퍼를 없앨 수 있다
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

void Renderer::destroyBuffer(Buffer& b) {
    const VkDevice d = dev_.device();
    if (b.buffer) vkDestroyBuffer(d, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(d, b.memory, nullptr); // 매핑도 함께 풀린다
    b = Buffer{};
}

Renderer::Image Renderer::createImage(VkFormat format, VkExtent2D extent,
                                      VkSampleCountFlagBits samples, VkImageUsageFlags usage,
                                      VkImageAspectFlags aspect, std::uint32_t mipLevels) {
    const VkDevice d = dev_.device();
    Image img;
    try {
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = { extent.width, extent.height, 1 };
        info.mipLevels = mipLevels;
        info.arrayLayers = 1;
        info.samples = samples;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        vkCheck(vkCreateImage(d, &info, nullptr, &img.image), "vkCreateImage");

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(d, img.image, &req);
        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkCheck(vkAllocateMemory(d, &alloc, nullptr, &img.memory), "vkAllocateMemory");
        vkCheck(vkBindImageMemory(d, img.image, img.memory, 0), "vkBindImageMemory");

        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = img.image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = aspect;
        viewInfo.subresourceRange.levelCount = mipLevels;
        viewInfo.subresourceRange.layerCount = 1;
        vkCheck(vkCreateImageView(d, &viewInfo, nullptr, &img.view), "vkCreateImageView");
    } catch (...) {
        destroyImage(img);
        throw;
    }
    return img;
}

void Renderer::destroyImage(Image& img) {
    const VkDevice d = dev_.device();
    if (img.view) vkDestroyImageView(d, img.view, nullptr);
    if (img.image) vkDestroyImage(d, img.image, nullptr);
    if (img.memory) vkFreeMemory(d, img.memory, nullptr);
    img = Image{};
}

int Renderer::createMesh(const std::vector<Vertex>& vertices,
                         const std::vector<std::uint32_t>& indices, bool lines, bool faceNormals) {
    if (vertices.empty()) throw std::runtime_error("renderer: mesh has no vertices");

    Mesh mesh;
    mesh.lines = lines;
    mesh.faceNormals = faceNormals && !lines;
    mesh.used = true;
    mesh.vertexCount = static_cast<std::uint32_t>(vertices.size());
    mesh.indexCount = static_cast<std::uint32_t>(indices.size());
    try {
        Staged staged[2];
        staged[0] = createStaticBuffer(vertices.data(), vertices.size() * sizeof(Vertex),
                                       VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        mesh.vertices = staged[0].target;
        if (!indices.empty()) {
            try {
                staged[1] = createStaticBuffer(indices.data(), indices.size() * sizeof(std::uint32_t),
                                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            } catch (...) {
                destroyBuffer(staged[0].staging);
                throw;
            }
            mesh.indices = staged[1].target;
        }
        copyStaged(staged, 2); // 정점과 인덱스를 한 번에 복사한다
    } catch (...) {
        destroyBuffer(mesh.vertices);
        destroyBuffer(mesh.indices);
        throw;
    }

    // 빈 자리가 있으면 다시 쓴다.
    for (std::size_t i = 0; i < meshes_.size(); ++i) {
        if (!meshes_[i].used) {
            meshes_[i] = mesh;
            return static_cast<int>(i);
        }
    }
    meshes_.push_back(mesh);
    return static_cast<int>(meshes_.size() - 1);
}

void Renderer::destroyMesh(int id) {
    if (id < 0 || id >= static_cast<int>(meshes_.size()) || !meshes_[id].used) return;
    vkDeviceWaitIdle(dev_.device()); // 그리는 중인 버퍼를 없애지 않도록 기다린다
    destroyBuffer(meshes_[id].vertices);
    destroyBuffer(meshes_[id].indices);
    meshes_[id] = Mesh{};
}

int Renderer::maxTextureSize() const {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(dev_.physicalDevice(), &props);
    return static_cast<int>((std::min)(props.limits.maxImageDimension2D, 1u << 30));
}

void Renderer::clearColorMap() {
    if (!hasColorMap()) return;
    vkDeviceWaitIdle(dev_.device()); // 그리는 중인 텍스처를 없애지 않도록 기다린다
    destroyImage(colorMapImage_);
}

void Renderer::setColorMap(const ColorMap& map) {
    if (map.nx <= 0 || map.ny <= 0 || map.levels.empty()) throw std::runtime_error("renderer: empty color map");
    const VkDevice d = dev_.device();
    clearColorMap();

    // 단계마다 크기를 확인하고 전체 바이트 수를 센다.
    const std::uint32_t levelCount = static_cast<std::uint32_t>(map.levels.size());
    VkDeviceSize total = 0;
    for (std::uint32_t k = 0; k < levelCount; ++k) {
        const std::size_t w = static_cast<std::size_t>((std::max)(1, map.nx >> k));
        const std::size_t h = static_cast<std::size_t>((std::max)(1, map.ny >> k));
        if (map.levels[k].size() != w * h * 4) throw std::runtime_error("renderer: color map level size mismatch");
        total += map.levels[k].size();
    }

    Buffer staging;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    try {
        const VkExtent2D size{ static_cast<std::uint32_t>(map.nx), static_cast<std::uint32_t>(map.ny) };
        colorMapImage_ = createImage(VK_FORMAT_R8G8B8A8_UNORM, size, VK_SAMPLE_COUNT_1_BIT,
                                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     VK_IMAGE_ASPECT_COLOR_BIT, levelCount);

        // 모든 단계를 중간 버퍼 하나에 이어 담고, 단계마다 자기 자리에서 텍스처로 복사한다.
        staging = createBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        std::vector<VkBufferImageCopy> regions(levelCount);
        VkDeviceSize offset = 0;
        for (std::uint32_t k = 0; k < levelCount; ++k) {
            std::memcpy(static_cast<char*>(staging.mapped) + offset, map.levels[k].data(), map.levels[k].size());
            regions[k].bufferOffset = offset;
            regions[k].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            regions[k].imageSubresource.mipLevel = k;
            regions[k].imageSubresource.layerCount = 1;
            regions[k].imageExtent = { static_cast<std::uint32_t>((std::max)(1, map.nx >> k)),
                                       static_cast<std::uint32_t>((std::max)(1, map.ny >> k)), 1 };
            offset += map.levels[k].size();
        }

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = commandPool_;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        vkCheck(vkAllocateCommandBuffers(d, &allocInfo, &cmd), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkCheck(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");
        transitionImage(cmd, colorMapImage_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_NONE, 0,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdCopyBufferToImage(cmd, staging.buffer, colorMapImage_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               levelCount, regions.data());
        transitionImage(cmd, colorMapImage_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

        VkCommandBufferSubmitInfo cmdInfo{};
        cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmdInfo.commandBuffer = cmd;
        VkSubmitInfo2 submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &cmdInfo;
        vkCheck(vkQueueSubmit2(dev_.queue(), 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit2");
        vkCheck(vkQueueWaitIdle(dev_.queue()), "vkQueueWaitIdle");
    } catch (...) {
        if (cmd) vkFreeCommandBuffers(d, commandPool_, 1, &cmd);
        destroyBuffer(staging);
        destroyImage(colorMapImage_);
        throw;
    }
    vkFreeCommandBuffers(d, commandPool_, 1, &cmd);
    destroyBuffer(staging);

    // 셰이더의 텍스처 자리에 연결한다.
    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler = colorMapSampler_;
    imageInfo.imageView = colorMapImage_.view;
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = colorMapSet_;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);

    colorMapRect_[0] = static_cast<float>(map.minX);
    colorMapRect_[1] = static_cast<float>(map.minY);
    colorMapRect_[2] = static_cast<float>(1.0 / map.sizeX);
    colorMapRect_[3] = static_cast<float>(1.0 / map.sizeY);
}

// ---------------------------------------------------------------------------
// 프레임 자원, 글자 텍스처, 파이프라인
// ---------------------------------------------------------------------------

// 명령 버퍼와 동기화 객체. 스왑체인과 무관하게 한 번만 만든다.
void Renderer::createFrameObjects() {
    const VkDevice d = dev_.device();

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; // 매 프레임 다시 기록
    poolInfo.queueFamilyIndex = dev_.queueFamily();
    vkCheck(vkCreateCommandPool(d, &poolInfo, nullptr, &commandPool_), "vkCreateCommandPool");

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = commandPool_;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    vkCheck(vkAllocateCommandBuffers(d, &allocInfo, &commandBuffer_), "vkAllocateCommandBuffers");

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    vkCheck(vkCreateSemaphore(d, &semInfo, nullptr, &imageAvailable_), "vkCreateSemaphore");

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; // 첫 프레임이 기다리지 않도록 신호 상태로 시작
    vkCheck(vkCreateFence(d, &fenceInfo, nullptr, &frameDone_), "vkCreateFence");
}

// 글자 텍스처(1바이트/픽셀)와 그것을 셰이더에 연결하는 정보를 만든다.
// 내용은 drawFrame에 atlasPixels가 들어올 때 채운다.
void Renderer::createTextTexture() {
    const VkDevice d = dev_.device();
    const VkExtent2D size{ static_cast<std::uint32_t>(kTextAtlasSize),
                           static_cast<std::uint32_t>(kTextAtlasSize) };
    textImage_ = createImage(VK_FORMAT_R8_UNORM, size, VK_SAMPLE_COUNT_1_BIT,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                             VK_IMAGE_ASPECT_COLOR_BIT);
    atlasStaging_ = createBuffer(static_cast<VkDeviceSize>(kTextAtlasSize) * kTextAtlasSize,
                                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT);

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCheck(vkCreateSampler(d, &samplerInfo, nullptr, &textSampler_), "vkCreateSampler");

    // 디스크립터: 셰이더의 "set 0, binding 0"에 텍스처와 샘플러를 연결한다.
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    vkCheck(vkCreateDescriptorSetLayout(d, &layoutInfo, nullptr, &textSetLayout_),
            "vkCreateDescriptorSetLayout");

    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 2; // 글자 텍스처와 색 지도
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 2;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    vkCheck(vkCreateDescriptorPool(d, &poolInfo, nullptr, &descriptorPool_), "vkCreateDescriptorPool");

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool_;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &textSetLayout_;
    vkCheck(vkAllocateDescriptorSets(d, &allocInfo, &textSet_), "vkAllocateDescriptorSets");
    // 색 지도도 같은 모양(텍스처 하나)의 연결 정보를 쓴다. 텍스처는 setColorMap에서 연결한다.
    vkCheck(vkAllocateDescriptorSets(d, &allocInfo, &colorMapSet_), "vkAllocateDescriptorSets");

    // 색 지도용 샘플러: 축소해 볼 때는 작은 단계를 읽는다.
    VkSamplerCreateInfo mapSamplerInfo = samplerInfo;
    mapSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    mapSamplerInfo.maxLod = VK_LOD_CLAMP_NONE;
    vkCheck(vkCreateSampler(d, &mapSamplerInfo, nullptr, &colorMapSampler_), "vkCreateSampler");

    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler = textSampler_;
    imageInfo.imageView = textImage_.view;
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = textSet_;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);
}

void Renderer::createPipelines() {
    const VkDevice d = dev_.device();

    // 3차원: 셰이더에 넘길 상수(변환 행렬과 빛 방향)의 자리
    VkPushConstantRange range{};
    range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    range.size = sizeof(PushConstants);
    VkPipelineLayoutCreateInfo meshLayoutInfo{};
    meshLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    meshLayoutInfo.pushConstantRangeCount = 1;
    meshLayoutInfo.pPushConstantRanges = &range;
    vkCheck(vkCreatePipelineLayout(d, &meshLayoutInfo, nullptr, &meshLayout_),
            "vkCreatePipelineLayout");

    // 3차원 + 색 지도: 같은 상수에 텍스처 하나가 더 붙는다.
    VkPipelineLayoutCreateInfo mapLayoutInfo = meshLayoutInfo;
    mapLayoutInfo.setLayoutCount = 1;
    mapLayoutInfo.pSetLayouts = &textSetLayout_;
    vkCheck(vkCreatePipelineLayout(d, &mapLayoutInfo, nullptr, &mapLayout_), "vkCreatePipelineLayout");

    // 2차원: 글자 텍스처 하나
    VkPipelineLayoutCreateInfo uiLayoutInfo{};
    uiLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    uiLayoutInfo.setLayoutCount = 1;
    uiLayoutInfo.pSetLayouts = &textSetLayout_;
    vkCheck(vkCreatePipelineLayout(d, &uiLayoutInfo, nullptr, &uiLayout_), "vkCreatePipelineLayout");

    VkShaderModule modules[5] = {};
    try {
        modules[0] = createShader(d, kMeshVertSpv, sizeof(kMeshVertSpv));
        modules[1] = createShader(d, kMeshFragSpv, sizeof(kMeshFragSpv));
        modules[2] = createShader(d, kUiVertSpv, sizeof(kUiVertSpv));
        modules[3] = createShader(d, kUiFragSpv, sizeof(kUiFragSpv));
        // 같은 셰이더로 삼각형용과 선용 파이프라인을 따로 만든다.
        modules[4] = createShader(d, kMeshMapFragSpv, sizeof(kMeshMapFragSpv));
        trianglePipeline_ = createMeshPipeline(modules[0], modules[1], VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, meshLayout_);
        linePipeline_ = createMeshPipeline(modules[0], modules[1], VK_PRIMITIVE_TOPOLOGY_LINE_LIST, meshLayout_);
        // 색 지도를 입히는 면: 정점 셰이더는 같고 색을 정하는 셰이더만 다르다.
        mapPipeline_ = createMeshPipeline(modules[0], modules[4], VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, mapLayout_);
        uiPipeline_ = createUiPipeline(modules[2], modules[3]);
    } catch (...) {
        for (VkShaderModule m : modules) if (m) vkDestroyShaderModule(d, m, nullptr);
        throw;
    }
    // 파이프라인이 만들어진 뒤에는 셰이더 모듈이 필요 없다.
    for (VkShaderModule m : modules) vkDestroyShaderModule(d, m, nullptr);
}

namespace {

// 두 파이프라인이 공통으로 쓰는 설정을 채운다.
struct PipelineCommon {
    VkPipelineShaderStageCreateInfo stages[2]{};
    VkPipelineViewportStateCreateInfo viewport{};
    VkPipelineRasterizationStateCreateInfo raster{};
    VkPipelineMultisampleStateCreateInfo multisample{};
    VkPipelineDynamicStateCreateInfo dynamic{};
    VkDynamicState dynamicStates[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };

    PipelineCommon(VkShaderModule vert, VkShaderModule frag, VkSampleCountFlagBits samples) {
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vert;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frag;
        stages[1].pName = "main";

        // 뷰포트와 가위 영역은 그릴 때 정한다 (창 크기가 바뀌어도 파이프라인을 다시 만들지 않도록).
        viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;

        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE; // 면의 앞뒤를 모두 그린다
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;

        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = samples;

        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamicStates;
    }
};

} // namespace

// 3차원 형상용: 깊이 검사를 하고 색을 그대로 덮어쓴다.
VkPipeline Renderer::createMeshPipeline(VkShaderModule vert, VkShaderModule frag,
                                        VkPrimitiveTopology topology, VkPipelineLayout layout) {
    PipelineCommon common(vert, frag, samples_);

    // 정점 형식: Vertex 구조체의 각 필드가 셰이더의 어느 입력으로 가는지
    VkVertexInputBindingDescription binding{};
    binding.stride = sizeof(Vertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription attrs[3]{};
    attrs[0].location = 0;
    attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
    attrs[0].offset = offsetof(Vertex, pos);
    attrs[1].location = 1;
    attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attrs[1].offset = offsetof(Vertex, normal);
    attrs[2].location = 2;
    attrs[2].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attrs[2].offset = offsetof(Vertex, color);
    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = 3;
    vertexInput.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = topology;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                                   | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    // 동적 렌더링에서는 렌더 패스 대신 그릴 대상의 형식만 알려 준다.
    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &surfaceFormat_.format;
    rendering.depthAttachmentFormat = depthFormat_;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = common.stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &common.viewport;
    info.pRasterizationState = &common.raster;
    info.pMultisampleState = &common.multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &common.dynamic;
    info.layout = layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    vkCheck(vkCreateGraphicsPipelines(dev_.device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
            "vkCreateGraphicsPipelines");
    return pipeline;
}

// 2차원 요소용: 깊이 검사 없이 불투명도에 따라 섞어 그린다.
VkPipeline Renderer::createUiPipeline(VkShaderModule vert, VkShaderModule frag) {
    PipelineCommon common(vert, frag, samples_);

    VkVertexInputBindingDescription binding{};
    binding.stride = sizeof(Vertex2D);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription attrs[3]{};
    attrs[0].location = 0;
    attrs[0].format = VK_FORMAT_R32G32_SFLOAT;
    attrs[0].offset = offsetof(Vertex2D, pos);
    attrs[1].location = 1;
    attrs[1].format = VK_FORMAT_R32G32_SFLOAT;
    attrs[1].offset = offsetof(Vertex2D, uv);
    attrs[2].location = 2;
    attrs[2].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attrs[2].offset = offsetof(Vertex2D, color);
    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = 3;
    vertexInput.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO; // 검사도 기록도 하지 않음

    // 알파 블렌딩: 결과 = 새 색 * 불투명도 + 기존 색 * (1 - 불투명도)
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.blendEnable = VK_TRUE;
    blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                                   | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &surfaceFormat_.format;
    rendering.depthAttachmentFormat = depthFormat_;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = common.stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &common.viewport;
    info.pRasterizationState = &common.raster;
    info.pMultisampleState = &common.multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &common.dynamic;
    info.layout = uiLayout_;

    VkPipeline pipeline = VK_NULL_HANDLE;
    vkCheck(vkCreateGraphicsPipelines(dev_.device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
            "vkCreateGraphicsPipelines");
    return pipeline;
}

// ---------------------------------------------------------------------------
// 스왑체인, 그리기 대상
// ---------------------------------------------------------------------------

void Renderer::destroySwapchainViews() {
    const VkDevice d = dev_.device();
    for (VkSemaphore s : renderFinished_) vkDestroySemaphore(d, s, nullptr);
    for (VkImageView v : views_) vkDestroyImageView(d, v, nullptr);
    renderFinished_.clear();
    views_.clear();
    images_.clear();
}

void Renderer::destroyRenderTargets() {
    destroyImage(depth_);
    destroyImage(msaaColor_);
}

void Renderer::createRenderTargets() {
    depth_ = createImage(depthFormat_, extent_, samples_,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    if (samples_ != VK_SAMPLE_COUNT_1_BIT) {
        // 여기에 먼저 그리고, 끝날 때 표본들을 평균하여 스왑체인 이미지로 옮긴다.
        msaaColor_ = createImage(surfaceFormat_.format, extent_, samples_,
                                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                     | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT);
    }
}

void Renderer::createSwapchain() {
    const VkDevice d = dev_.device();
    vkDeviceWaitIdle(d); // 기존 이미지가 쓰이는 중일 수 있으므로 기다린다

    VkSurfaceCapabilitiesKHR caps{};
    vkCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev_.physicalDevice(), dev_.surface(), &caps),
            "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

    // 표면이 크기를 정해 주면 그대로, 아니면 창 크기를 허용 범위 안으로 맞춘다.
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == 0xFFFFFFFFu) {
        extent.width = std::clamp(static_cast<std::uint32_t>((std::max)(width_, 0)),
                                  caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(static_cast<std::uint32_t>((std::max)(height_, 0)),
                                   caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        // 최소화 상태. 창이 다시 커질 때까지 스왑체인을 만들지 않는다.
        swapchainDirty_ = true;
        return;
    }

    std::uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;

    const VkSwapchainKHR old = swapchain_;

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = dev_.surface();
    info.minImageCount = imageCount;
    info.imageFormat = surfaceFormat_.format;
    info.imageColorSpace = surfaceFormat_.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR; // 수직 동기. 모든 장치가 지원한다
    if (!vsync_) {
        // 성능 측정용: 기다리지 않는 방식이 있으면 그것을 쓴다.
        std::uint32_t modeCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(dev_.physicalDevice(), dev_.surface(), &modeCount, nullptr);
        std::vector<VkPresentModeKHR> modes(modeCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(dev_.physicalDevice(), dev_.surface(), &modeCount, modes.data());
        for (VkPresentModeKHR mode : modes) {
            if (mode == VK_PRESENT_MODE_IMMEDIATE_KHR) info.presentMode = mode;
        }
    }
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;
    VkSwapchainKHR created = VK_NULL_HANDLE;
    vkCheck(vkCreateSwapchainKHR(d, &info, nullptr, &created), "vkCreateSwapchainKHR");

    // 새 스왑체인이 만들어졌으므로 이전 것과 거기에 딸린 자원을 없앤다.
    destroySwapchainViews();
    destroyRenderTargets();
    if (old) vkDestroySwapchainKHR(d, old, nullptr);
    swapchain_ = created;
    extent_ = extent;

    std::uint32_t count = 0;
    vkCheck(vkGetSwapchainImagesKHR(d, swapchain_, &count, nullptr), "vkGetSwapchainImagesKHR");
    images_.resize(count);
    vkCheck(vkGetSwapchainImagesKHR(d, swapchain_, &count, images_.data()), "vkGetSwapchainImagesKHR");

    // 이미지마다 뷰와 그리기 완료 세마포어를 만든다.
    for (VkImage image : images_) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = surfaceFormat_.format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        VkImageView view = VK_NULL_HANDLE;
        vkCheck(vkCreateImageView(d, &viewInfo, nullptr, &view), "vkCreateImageView");
        views_.push_back(view);

        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore sem = VK_NULL_HANDLE;
        vkCheck(vkCreateSemaphore(d, &semInfo, nullptr, &sem), "vkCreateSemaphore");
        renderFinished_.push_back(sem);
    }

    createRenderTargets();
    swapchainDirty_ = false;
}

// ---------------------------------------------------------------------------
// 프레임 그리기
// ---------------------------------------------------------------------------

void Renderer::recordCommands(std::uint32_t imageIndex, const FrameScene& scene,
                              std::uint32_t overlayCount, bool uploadAtlas) {
    const VkCommandBuffer cmd = commandBuffer_;
    vkCheck(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");

    // 0. 글자 텍스처가 바뀌었으면 중간 버퍼에서 텍스처로 복사한다.
    if (uploadAtlas) {
        const bool first = textLayout_ == VK_IMAGE_LAYOUT_UNDEFINED;
        transitionImage(cmd, textImage_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        textLayout_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        first ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        first ? 0 : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = { static_cast<std::uint32_t>(kTextAtlasSize),
                               static_cast<std::uint32_t>(kTextAtlasSize), 1 };
        vkCmdCopyBufferToImage(cmd, atlasStaging_.buffer, textImage_.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        transitionImage(cmd, textImage_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        textLayout_ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    // 그릴 대상들을 그릴 수 있는 상태로 바꾼다. 이전 내용은 버린다(UNDEFINED).
    const bool msaa = samples_ != VK_SAMPLE_COUNT_1_BIT;
    transitionImage(cmd, images_[imageIndex], VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    if (msaa) {
        transitionImage(cmd, msaaColor_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
    const VkPipelineStageFlags2 depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
                                            | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    transitionImage(cmd, depth_.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                    depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    // 동적 렌더링: 렌더 패스와 프레임버퍼 없이 그릴 대상을 직접 지정한다.
    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // 배경은 2차원 요소로 다시 칠하므로 검정으로 지운다
    color.clearValue.color.float32[3] = 1.0f;
    if (msaa) {
        // 다중 표본 버퍼에 그리고, 끝날 때 평균하여 스왑체인 이미지에 담는다.
        color.imageView = msaaColor_.view;
        color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView = views_[imageIndex];
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    } else {
        color.imageView = views_[imageIndex];
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }

    VkRenderingAttachmentInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth.imageView = depth_.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil.depth = 1.0f; // 가장 먼 값

    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea.extent = extent_;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &rendering);

    VkViewport viewport{};
    viewport.width = static_cast<float>(extent_.width);
    viewport.height = static_cast<float>(extent_.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    VkRect2D scissor{};
    scissor.extent = extent_;
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    const VkDeviceSize zero = 0;
    const std::uint32_t background = (std::min)(scene.backgroundCount, overlayCount);
    const auto drawUi = [&](std::uint32_t first, std::uint32_t count) {
        if (count == 0) return;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, uiPipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, uiLayout_, 0, 1, &textSet_,
                                0, nullptr);
        vkCmdBindVertexBuffers(cmd, 0, 1, &overlayBuffer_.buffer, &zero);
        vkCmdDraw(cmd, count, 1, first, 0);
    };

    // 1. 배경 (2차원)
    drawUi(0, background);

    // 2. 3차원 형상
    PushConstants pc{};
    pc.light[0] = scene.light[0];
    pc.light[1] = scene.light[1];
    pc.light[2] = scene.light[2];
    pc.center[0] = scene.center[0];
    pc.center[1] = scene.center[1];
    pc.center[2] = scene.center[2];
    const VkShaderStageFlags pcStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    for (int id : scene.meshes) {
        if (id < 0 || id >= static_cast<int>(meshes_.size()) || !meshes_[id].used) continue;
        const Mesh& m = meshes_[id];
        std::memcpy(pc.mvp, m.lines ? scene.lineMvp : scene.mvp, sizeof(pc.mvp));
        pc.light[3] = m.faceNormals ? 1.0f : 0.0f;
        if (id == scene.colorMapMesh && !m.lines && hasColorMap()) {
            // 색 지도를 입혀 그린다.
            std::memcpy(pc.map, colorMapRect_, sizeof(pc.map));
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mapPipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mapLayout_, 0, 1, &colorMapSet_,
                                    0, nullptr);
            vkCmdPushConstants(cmd, mapLayout_, pcStages, 0, sizeof(pc), &pc);
        } else {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              m.lines ? linePipeline_ : trianglePipeline_);
            vkCmdPushConstants(cmd, meshLayout_, pcStages, 0, sizeof(pc), &pc);
        }
        vkCmdBindVertexBuffers(cmd, 0, 1, &m.vertices.buffer, &zero);
        if (m.indexCount > 0) {
            vkCmdBindIndexBuffer(cmd, m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, m.indexCount, 1, 0, 0, 0);
        } else {
            vkCmdDraw(cmd, m.vertexCount, 1, 0, 0);
        }
    }

    // 3. 전경 (2차원): 범례, 레이블, 축 표시
    drawUi(background, overlayCount - background);

    vkCmdEndRendering(cmd);

    // 화면에 표시할 수 있는 상태로 바꾼다.
    transitionImage(cmd, images_[imageIndex], VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_NONE, 0);

    vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
}

bool Renderer::drawFrame(const FrameScene& scene) {
    const VkDevice d = dev_.device();

    if (swapchainDirty_ || swapchain_ == VK_NULL_HANDLE) {
        if (width_ <= 0 || height_ <= 0) return false; // 최소화 상태
        createSwapchain();
        if (swapchainDirty_ || swapchain_ == VK_NULL_HANDLE) return false;
    }

    // 1. 이전 프레임의 그리기가 끝날 때까지 기다린다.
    vkCheck(vkWaitForFences(d, 1, &frameDone_, VK_TRUE, UINT64_MAX), "vkWaitForFences");

    // 2. 그릴 이미지를 스왑체인에서 얻는다.
    std::uint32_t imageIndex = 0;
    const VkResult acquired = vkAcquireNextImageKHR(d, swapchain_, UINT64_MAX, imageAvailable_,
                                                    VK_NULL_HANDLE, &imageIndex);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        swapchainDirty_ = true; // 창 크기가 바뀌어 더는 쓸 수 없음. 다음 프레임에 다시 만든다
        return false;
    }
    if (acquired != VK_SUBOPTIMAL_KHR) vkCheck(acquired, "vkAcquireNextImageKHR");

    // 이전 프레임이 끝났으므로 매 프레임 바뀌는 버퍼를 안전하게 다시 채울 수 있다.
    const bool uploadAtlas = scene.atlasPixels != nullptr;
    if (uploadAtlas) {
        std::memcpy(atlasStaging_.mapped, scene.atlasPixels,
                    static_cast<std::size_t>(kTextAtlasSize) * kTextAtlasSize);
    }
    std::uint32_t overlayCount = 0;
    const bool textReady = uploadAtlas || textLayout_ == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (textReady && scene.overlay && !scene.overlay->empty()) {
        const std::vector<Vertex2D>& verts = *scene.overlay;
        const VkDeviceSize bytes = verts.size() * sizeof(Vertex2D);
        if (bytes > overlayBuffer_.size) {
            destroyBuffer(overlayBuffer_);
            overlayBuffer_ = createBuffer(bytes * 2, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        }
        std::memcpy(overlayBuffer_.mapped, verts.data(), bytes);
        overlayCount = static_cast<std::uint32_t>(verts.size());
    }

    vkCheck(vkResetFences(d, 1, &frameDone_), "vkResetFences");

    // 3. 명령을 기록하고 제출한다.
    recordCommands(imageIndex, scene, overlayCount, uploadAtlas);

    VkSemaphoreSubmitInfo waitInfo{};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfo.semaphore = imageAvailable_;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT; // 색 출력 전까지만 기다림

    VkCommandBufferSubmitInfo cmdInfo{};
    cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmdInfo.commandBuffer = commandBuffer_;

    VkSemaphoreSubmitInfo signalInfo{};
    signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfo.semaphore = renderFinished_[imageIndex];
    signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &waitInfo;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmdInfo;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signalInfo;
    vkCheck(vkQueueSubmit2(dev_.queue(), 1, &submit, frameDone_), "vkQueueSubmit2");

    // 4. 그리기가 끝나면 화면에 표시한다.
    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &renderFinished_[imageIndex];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &imageIndex;
    const VkResult presented = vkQueuePresentKHR(dev_.queue(), &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR
        || acquired == VK_SUBOPTIMAL_KHR) {
        swapchainDirty_ = true;
    } else {
        vkCheck(presented, "vkQueuePresentKHR");
    }
    return true;
}

} // namespace dure::viewer
