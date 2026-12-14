// Геометрия, GPU-буферы, шейдеры и команды рисования сцены.
#include "renderer.hpp"
#include "imgui_impl_vulkan.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_GIF
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include <stb_image.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
// Проверяем, что Vulkan-вызов завершился успешно.
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + ": VkResult=" + std::to_string(result));
}
}

// Выбираем подходящую память с нужными свойствами.
uint32_t SceneRenderer::memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(physical_, &properties);
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    throw std::runtime_error("No suitable Vulkan memory type");
}

// Буфер отображается только при запросе памяти, доступной процессору.
SceneRenderer::Buffer SceneRenderer::makeBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                               VkMemoryPropertyFlags flags) {
    Buffer result;
    result.size = size;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    check(vkCreateBuffer(device_, &info, nullptr, &result.buffer), "Create buffer");
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device_, result.buffer, &requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    try {
        allocation.memoryTypeIndex = memoryType(requirements.memoryTypeBits, flags);
        check(vkAllocateMemory(device_, &allocation, nullptr, &result.memory), "Allocate buffer");
        check(vkBindBufferMemory(device_, result.buffer, result.memory, 0), "Bind buffer");
        if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
            check(vkMapMemory(device_, result.memory, 0, size, 0, &result.mapped), "Map buffer");
    } catch (...) {
        destroy(result);
        throw;
    }
    return result;
}

// Текстуры и вложения рендер-прохода используют оптимальное расположение в памяти GPU.
SceneRenderer::Image SceneRenderer::makeImage(uint32_t width, uint32_t height, VkFormat format,
                                              VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    Image result;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    check(vkCreateImage(device_, &info, nullptr, &result.image), "Create image");
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device_, result.image, &requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    try {
        allocation.memoryTypeIndex = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device_, &allocation, nullptr, &result.memory), "Allocate image");
        check(vkBindImageMemory(device_, result.image, result.memory, 0), "Bind image");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = result.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {aspect, 0, 1, 0, 1};
        check(vkCreateImageView(device_, &view, nullptr, &result.view), "Create image view");
    } catch (...) {
        destroy(result);
        throw;
    }
    return result;
}

void SceneRenderer::beginUpload() {
    check(vkResetCommandPool(device_, uploadPool_, 0), "Reset upload command pool");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(uploadCommand_, &begin), "Begin upload");
}

// Загрузка завершается при запуске, до освобождения staging-буфера.
void SceneRenderer::finishUpload() {
    check(vkEndCommandBuffer(uploadCommand_), "End upload");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &uploadCommand_;
    check(vkQueueSubmit(graphicsQueue_, 1, &submit, VK_NULL_HANDLE), "Submit upload");
    check(vkQueueWaitIdle(graphicsQueue_), "Wait for upload");
}

void SceneRenderer::uploadMeshBuffer(Buffer& destination, const void* data, VkDeviceSize size,
                                     VkBufferUsageFlags usage, VkAccessFlags access) {
    destination = makeBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    Buffer staging = makeBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    try {
        std::memcpy(staging.mapped, data, size);
        beginUpload();
        VkBufferCopy copy{0, 0, size};
        vkCmdCopyBuffer(uploadCommand_, staging.buffer, destination.buffer, 1, &copy);
        VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = access;
        ready.srcQueueFamilyIndex = ready.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ready.buffer = destination.buffer;
        ready.size = size;
        vkCmdPipelineBarrier(uploadCommand_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1, &ready, 0, nullptr);
        finishUpload();
    } catch (...) {
        destroy(staging);
        throw;
    }
    destroy(staging);
}

void SceneRenderer::uploadTexture(Image& destination, const unsigned char* pixels, uint32_t width,
                                  uint32_t height, VkFormat format) {
    destination = makeImage(width, height, format,
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT);
    const VkDeviceSize size = VkDeviceSize{width} * height * 4;
    Buffer staging = makeBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    try {
        std::memcpy(staging.mapped, pixels, size);
        beginUpload();
        VkImageMemoryBarrier transition{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        transition.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        transition.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transition.srcQueueFamilyIndex = transition.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        transition.image = destination.image;
        transition.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(uploadCommand_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &transition);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {width, height, 1};
        vkCmdCopyBufferToImage(uploadCommand_, staging.buffer, destination.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transition.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        transition.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transition.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(uploadCommand_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &transition);
        finishUpload();
    } catch (...) {
        destroy(staging);
        throw;
    }
    destroy(staging);
}

void SceneRenderer::loadTexture(Image& destination, const char* filename, VkFormat format) {
    const std::string path = std::string(CG_TEXTURE_DIR) + '/' + filename;
    int width = 0, height = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load(path.c_str(), &width, &height, nullptr, STBI_rgb_alpha), stbi_image_free);
    if (!pixels) throw std::runtime_error("Cannot load texture " + path + ": " + stbi_failure_reason());
    uploadTexture(destination, pixels.get(), static_cast<uint32_t>(width), static_cast<uint32_t>(height), format);
}

// Декодируем GIF один раз и загружаем его кадры в один атлас GPU.
void SceneRenderer::loadGifTexture(const char* filename, VkFormat format, uint32_t maxImageDimension) {
    const std::string path = std::string(CG_TEXTURE_DIR) + '/' + filename;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot open GIF " + path);
    const auto fileSize = file.tellg();
    constexpr int maxGifFileSize = 8 * 1024 * 1024;
    if (fileSize <= 0 || fileSize > maxGifFileSize)
        throw std::runtime_error("Invalid GIF file size: " + path);
    std::vector<stbi_uc> bytes(static_cast<size_t>(fileSize));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Cannot read GIF " + path);

    int width = 0, height = 0, frameCount = 0;
    const auto size = static_cast<int>(bytes.size());
    constexpr int maxFrameDimension = 1024;
    if (!stbi_info_from_memory(bytes.data(), size, &width, &height, nullptr) ||
        width <= 0 || height <= 0 || width > maxFrameDimension || height > maxFrameDimension)
        throw std::runtime_error("Invalid GIF frame dimensions: " + path);

    int* frameDelays = nullptr;
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> frames(
        stbi_load_gif_from_memory(bytes.data(), size, &frameDelays, &width, &height, &frameCount,
                                  nullptr, STBI_rgb_alpha), stbi_image_free);
    if (!frames) throw std::runtime_error("Cannot decode GIF " + path);
    const std::unique_ptr<int, decltype(&stbi_image_free)> delays(frameDelays, stbi_image_free);
    if (!delays || frameCount <= 0) throw std::runtime_error("GIF contains no frames: " + path);

    const auto frameWidth = static_cast<uint32_t>(width);
    const auto frameHeight = static_cast<uint32_t>(height);
    const auto count = static_cast<uint32_t>(frameCount);
    const auto maxColumns = maxImageDimension / frameWidth;
    const auto maxRows = maxImageDimension / frameHeight;
    if (maxRows == 0 || uint64_t{maxColumns} * maxRows < count)
        throw std::runtime_error("GIF frames exceed the GPU texture dimensions: " + path);

    const double squareColumns = std::sqrt(static_cast<double>(count) * frameHeight / frameWidth);
    const auto preferredColumns = static_cast<uint32_t>(std::ceil(squareColumns));
    const auto minColumns = (count + maxRows - 1) / maxRows;
    const auto columns = std::clamp(preferredColumns, minColumns, std::min(maxColumns, count));
    const auto atlasWidth = columns * frameWidth;
    const auto atlasHeight = ((count + columns - 1) / columns) * frameHeight;
    const auto atlasBytes = uint64_t{atlasWidth} * atlasHeight * 4;
    constexpr uint64_t maxAtlasBytes = 64 * 1024 * 1024;
    if (atlasBytes > maxAtlasBytes) throw std::runtime_error("GIF atlas exceeds 64 MiB: " + path);
    std::vector<stbi_uc> atlas(static_cast<size_t>(atlasBytes));

    gifFrames_.clear();
    gifFrames_.reserve(count);
    double endSeconds = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const auto x = (i % columns) * frameWidth;
        const auto y = (i / columns) * frameHeight;
        for (uint32_t row = 0; row < frameHeight; ++row) {
            const auto* source = frames.get() + (static_cast<size_t>(i) * frameHeight + row) * frameWidth * 4;
            auto* destination = atlas.data() + (static_cast<size_t>(y + row) * atlasWidth + x) * 4;
            std::memcpy(destination, source, static_cast<size_t>(frameWidth) * 4);
        }
        const auto delayMs = delays.get()[i];
        endSeconds += delayMs > 0 ? delayMs / 1000.0 : 0.1;
        // Билинейный фильтр не должен затрагивать соседний кадр.
        gifFrames_.push_back({endSeconds, {(x + 0.5f) / atlasWidth, (y + 0.5f) / atlasHeight,
                                          static_cast<float>(frameWidth - 1) / atlasWidth,
                                          static_cast<float>(frameHeight - 1) / atlasHeight}});
    }
    uploadTexture(gifAtlas_, atlas.data(), atlasWidth, atlasHeight, format);
}

cg::Vec4 SceneRenderer::gifFrameRegion(float timeSeconds) const {
    const double phase = std::isfinite(timeSeconds) && timeSeconds > 0
        ? std::fmod(static_cast<double>(timeSeconds), gifFrames_.back().endSeconds) : 0.0;
    const auto frame = std::upper_bound(gifFrames_.begin(), gifFrames_.end(), phase,
        [](double time, const GifFrame& item) { return time < item.endSeconds; });
    return frame->region;
}

// Если места мало, увеличиваем буфер, не превышая лимит GPU.
bool SceneRenderer::ensureBuffer(Buffer& buffer, VkDeviceSize required, VkBufferUsageFlags usage,
                                 VkDeviceSize maximum) {
    required = std::max<VkDeviceSize>(required, 16);
    if (required > maximum) throw std::runtime_error("Light data exceeds the GPU storage buffer limit");
    if (buffer.size >= required) return false;
    const VkDeviceSize capacity = std::min(maximum, std::max(required, buffer.size * 2));
    Buffer replacement = makeBuffer(capacity, usage);
    destroy(buffer);
    buffer = replacement;
    return true;
}

// Привязываем буфер к нужному binding; после расширения обновляем ссылку.
void SceneRenderer::writeSceneBuffer(uint32_t binding, const Buffer& buffer, VkDescriptorType type) {
    VkDescriptorBufferInfo info{buffer.buffer, 0, buffer.size};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = sceneSet_;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = type;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

// Создаём сетку, общие буферы и наборы дескрипторов сцены и материалов.
void SceneRenderer::initialize(VkPhysicalDevice physical, VkDevice device, VkQueue queue,
                               uint32_t queueFamily) {
    physical_ = physical;
    device_ = device;
    graphicsQueue_ = queue;
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical_, &properties);
    maxStorageRange_ = properties.limits.maxStorageBufferRange;
    const VkDeviceSize alignment = properties.limits.minUniformBufferOffsetAlignment;
    modelStride_ = (sizeof(ModelUniform) + alignment - 1) / alignment * alignment;
    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, materialCount},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * materialCount + 2},
    };
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1 + materialCount;
    pool.poolSizeCount = std::size(sizes);
    pool.pPoolSizes = sizes;
    check(vkCreateDescriptorPool(device_, &pool, nullptr, &pool_), "Create scene/model descriptor pool");

    VkCommandPoolCreateInfo uploadPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    uploadPool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    uploadPool.queueFamilyIndex = queueFamily;
    check(vkCreateCommandPool(device_, &uploadPool, nullptr, &uploadPool_), "Create upload command pool");
    VkCommandBufferAllocateInfo upload{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    upload.commandPool = uploadPool_;
    upload.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    upload.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(device_, &upload, &uploadCommand_), "Allocate upload command buffer");

    // Параметры цилиндра: 50 сегментов, радиус 1, высота 2 по умолчанию.
    auto mesh = cg::makeCylinder(50);
    indexCount_ = static_cast<uint32_t>(mesh.indices.size());
    // Пол в плоскости XZ. Индексы идут сразу за индексами цилиндра.
    constexpr float edge = 16.0f, level = -1.001f, repeats = 16.0f;
    const auto floorStart = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.insert(mesh.vertices.end(), {
        {{-edge, level, -edge}, {0, 1, 0}, {0, 0}},
        {{-edge, level,  edge}, {0, 1, 0}, {0, repeats}},
        {{ edge, level,  edge}, {0, 1, 0}, {repeats, repeats}},
        {{ edge, level, -edge}, {0, 1, 0}, {repeats, 0}},
    });
    mesh.indices.insert(mesh.indices.end(), {floorStart, floorStart + 1, floorStart + 2,
                                             floorStart, floorStart + 2, floorStart + 3});
    uploadMeshBuffer(vertices_, mesh.vertices.data(), mesh.vertices.size() * sizeof(cg::Vertex),
                     VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
    uploadMeshBuffer(indices_, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t),
                     VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VK_ACCESS_INDEX_READ_BIT);

    // set=0: общие параметры сцены, источники света, матрицы и карты теней.
    VkDescriptorSetLayoutBinding sceneBindings[] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = std::size(sceneBindings);
    layout.pBindings = sceneBindings;
    check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &sceneLayout_), "Create scene descriptor layout");
    // set=1: динамический UBO и сэмплеры карт albedo, specular, emissive.
    VkDescriptorSetLayoutBinding modelBindings[] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    layout.bindingCount = std::size(modelBindings);
    layout.pBindings = modelBindings;
    check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &modelLayout_), "Create model descriptor layout");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &sceneLayout_;
    check(vkAllocateDescriptorSets(device_, &allocate, &sceneSet_), "Allocate scene descriptor");
    // Создаём буферы; реальные длины списков света передаются отдельно.
    sceneUniform_ = makeBuffer(sizeof(SceneUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    pointBuffer_ = makeBuffer(sizeof(PointData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    spotBuffer_ = makeBuffer(sizeof(SpotData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    shadowUniform_ = makeBuffer(sizeof(ShadowUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    writeSceneBuffer(0, sceneUniform_, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    writeSceneBuffer(1, pointBuffer_, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    writeSceneBuffer(2, spotBuffer_, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    writeSceneBuffer(3, shadowUniform_, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);

    modelUniform_ = makeBuffer(modelStride_ * modelCount, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    createMaterials(properties.limits.maxImageDimension2D);
    createShadowMaps();
    vkDestroyCommandPool(device_, uploadPool_, nullptr);
    uploadPool_ = VK_NULL_HANDLE;
    uploadCommand_ = VK_NULL_HANDLE;

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 1;
    check(vkCreateSampler(device_, &sampler, nullptr, &sampler_), "Create sampler");
    createRenderPass();
    createPipelines();
    createShadowPipeline();
    resize(1000, 800);
}

void SceneRenderer::createMaterials(uint32_t maxImageDimension) {
    constexpr auto srgb = VK_FORMAT_R8G8B8A8_SRGB;
    constexpr auto linear = VK_FORMAT_R8G8B8A8_UNORM;
    const unsigned char black[] = {0, 0, 0, 255};
    uploadTexture(blackMap_, black, 1, 1, linear);
    loadTexture(photo_, "photo.jpg", srgb);
    loadTexture(photoSpecular_, "photo-specular.png", linear);
    loadTexture(photoEmissive_, "photo-emissive.png", srgb);
    loadTexture(tiles_, "tiles.png", srgb);
    loadTexture(tilesSpecular_, "tiles-specular.png", linear);
    loadTexture(tilesEmissive_, "tiles-emissive.png", srgb);
    loadGifTexture("ronaldo.gif", srgb, maxImageDimension);
    // Неброский шов и два оттенка матовой плитки помогают различить перспективу пола.
    constexpr size_t floorTextureSize = 64, tileSize = floorTextureSize / 2;
    std::array<unsigned char, floorTextureSize * floorTextureSize * 4> floorPixels{};
    for (size_t y = 0; y < floorTextureSize; ++y) {
        for (size_t x = 0; x < floorTextureSize; ++x) {
            const bool grout = x % tileSize == 0 || y % tileSize == 0;
            const unsigned char tone = grout ? 87 : ((x / tileSize + y / tileSize) % 2 ? 110 : 115);
            const auto pixel = 4 * (y * floorTextureSize + x);
            floorPixels[pixel] = tone;
            floorPixels[pixel + 1] = tone + 7;
            floorPixels[pixel + 2] = tone + 12;
            floorPixels[pixel + 3] = 255;
        }
    }
    uploadTexture(floorAlbedo_, floorPixels.data(), floorTextureSize, floorTextureSize, srgb);

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    check(vkCreateSampler(device_, &sampler, nullptr, &materialSampler_), "Create material sampler");

    std::array<VkDescriptorSetLayout, materialCount> layouts;
    layouts.fill(modelLayout_);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = layouts.size();
    allocate.pSetLayouts = layouts.data();
    check(vkAllocateDescriptorSets(device_, &allocate, materialSets_.data()), "Allocate material descriptors");
    writeMaterial(0, photo_, blackMap_, blackMap_);
    writeMaterial(1, photo_, photoSpecular_, photoEmissive_);
    writeMaterial(2, tiles_, tilesSpecular_, tilesEmissive_);
    writeMaterial(gifMaterial, gifAtlas_, blackMap_, blackMap_);
    writeMaterial(floorMaterial, floorAlbedo_, blackMap_, blackMap_);
}

void SceneRenderer::writeMaterial(size_t index, const Image& albedo, const Image& specular, const Image& emissive) {
    const VkDescriptorBufferInfo uniform{modelUniform_.buffer, 0, sizeof(ModelUniform)};
    const VkDescriptorImageInfo textures[] = {
        {materialSampler_, albedo.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {materialSampler_, specular.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {materialSampler_, emissive.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
    };
    VkWriteDescriptorSet writes[4]{};
    for (uint32_t binding = 0; binding < std::size(writes); ++binding) {
        auto& write = writes[binding];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = materialSets_[index];
        write.dstBinding = binding;
        write.descriptorCount = 1;
    }
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    writes[0].pBufferInfo = &uniform;
    for (size_t i = 0; i < std::size(textures); ++i) {
        writes[i + 1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i + 1].pImageInfo = &textures[i];
    }
    vkUpdateDescriptorSets(device_, std::size(writes), writes, 0, nullptr);
}

void SceneRenderer::createShadowMaps() {
    constexpr VkFormatFeatureFlags2 required = VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
    for (const auto candidate : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties3 extended{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 properties{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &extended};
        vkGetPhysicalDeviceFormatProperties2(physical_, candidate, &properties);
        if ((extended.optimalTilingFeatures & required) == required) {
            shadowFormat_ = candidate;
            break;
        }
    }
    if (shadowFormat_ == VK_FORMAT_UNDEFINED)
        throw std::runtime_error("No depth format supports attachments and shadow comparisons");

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    sampler.compareEnable = VK_TRUE;
    sampler.compareOp = VK_COMPARE_OP_LESS;
    check(vkCreateSampler(device_, &sampler, nullptr, &shadowSampler_), "Create shadow comparison sampler");

    std::array<VkImageMemoryBarrier, 2> initialLayouts{};
    for (uint32_t i = 0; i < shadowMaps_.size(); ++i) {
        auto& map = shadowMaps_[i];
        map = makeImage(shadowSize, shadowSize, shadowFormat_,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);
        const VkDescriptorImageInfo image{shadowSampler_, map.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = sceneSet_;
        write.dstBinding = 4 + i;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);

        auto& barrier = initialLayouts[i];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = map.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    }
    beginUpload();
    vkCmdPipelineBarrier(uploadCommand_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, initialLayouts.size(), initialLayouts.data());
    finishUpload();
}

// Проход глубины использует Dynamic Rendering и только вершинный шейдер.
void SceneRenderer::createShadowPipeline() {
    const VkPushConstantRange transform{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(cg::Mat4)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &transform;
    check(vkCreatePipelineLayout(device_, &layout, nullptr, &shadowLayout_), "Create shadow pipeline layout");

    VkPipelineShaderStageCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    vertex.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertex.module = loadShader(std::string(CG_SHADER_DIR) + "/shadow.vert.spv");
    vertex.pName = "main";
    const VkVertexInputBindingDescription binding{0, sizeof(cg::Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription position{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(cg::Vertex, position)};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = 1;
    input.pVertexBindingDescriptions = &binding;
    input.vertexAttributeDescriptionCount = 1;
    input.pVertexAttributeDescriptions = &position;
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const VkViewport viewport{0, 0, shadowSize, shadowSize, 0, 1};
    const VkRect2D scissor{{0, 0}, {shadowSize, shadowSize}};
    VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewportState.viewportCount = viewportState.scissorCount = 1;
    viewportState.pViewports = &viewport;
    viewportState.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS;
    const VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.depthAttachmentFormat = shadowFormat_;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
    pipeline.stageCount = 1;
    pipeline.pStages = &vertex;
    pipeline.pVertexInputState = &input;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &viewportState;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &samples;
    pipeline.pDepthStencilState = &depth;
    pipeline.pColorBlendState = &blend;
    pipeline.layout = shadowLayout_;
    const auto result = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipeline, nullptr, &shadowPipeline_);
    vkDestroyShaderModule(device_, vertex.module, nullptr);
    check(result, "Create dynamic depth-only pipeline");
}

// Настраиваем рисование в цвет и глубину; цвет потом покажет ImGui.
void SceneRenderer::createRenderPass() {
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(physical_, depthFormat_, &properties);
    if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        depthFormat_ = VK_FORMAT_D16_UNORM;
    VkAttachmentDescription attachments[2]{};
    attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    attachments[1] = attachments[0];
    attachments[1].format = depthFormat_;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color;
    subpass.pDepthStencilAttachment = &depth;
    VkSubpassDependency dependencies[2]{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass.attachmentCount = 2;
    pass.pAttachments = attachments;
    pass.subpassCount = 1;
    pass.pSubpasses = &subpass;
    pass.dependencyCount = 2;
    pass.pDependencies = dependencies;
    check(vkCreateRenderPass(device_, &pass, nullptr, &renderPass_), "Create scene render pass");
}

// Загружаем готовый SPIR-V, полученный при сборке GLSL-шейдера.
VkShaderModule SceneRenderer::loadShader(const std::string& filename) {
    std::ifstream file(filename, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot open shader " + filename);
    const auto size = static_cast<size_t>(file.tellg());
    if (size == 0 || size % 4 != 0) throw std::runtime_error("Invalid SPIR-V file " + filename);
    std::vector<uint32_t> code(size / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = size;
    info.pCode = code.data();
    VkShaderModule module;
    check(vkCreateShaderModule(device_, &info, nullptr, &module), "Create shader module");
    return module;
}

// Три pipeline: освещённый цилиндр, цветные кубы и белые линии.
void SceneRenderer::createPipelines() {
    VkDescriptorSetLayout layouts[] = {sceneLayout_, modelLayout_};
    VkPushConstantRange sampling{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SamplingPush)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 2;
    layout.pSetLayouts = layouts;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &sampling;
    check(vkCreatePipelineLayout(device_, &layout, nullptr, &pipelineLayout_), "Create pipeline layout");
    pipeline_ = createPipeline(false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    markerPipeline_ = createPipeline(true, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    linePipeline_ = createPipeline(true, VK_PRIMITIVE_TOPOLOGY_LINE_LIST);
}

// Выбираем шейдеры и тип примитивов: треугольники или линии.
VkPipeline SceneRenderer::createPipeline(bool unlit, VkPrimitiveTopology topology) {
    const std::string prefix = std::string(CG_SHADER_DIR) + (unlit ? "/marker" : "/cylinder");
    VkShaderModule vertex = loadShader(prefix + ".vert.spv");
    VkShaderModule fragment = loadShader(prefix + ".frag.spv");
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (auto& stage : stages) {
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.pName = "main";
    }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    // Цилиндр использует XYZ, нормаль и UV; маркерам нужны только XYZ и RGB.
    VkVertexInputBindingDescription binding{0,
        static_cast<uint32_t>(unlit ? sizeof(MarkerVertex) : sizeof(cg::Vertex)), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(
            unlit ? offsetof(MarkerVertex, color) : offsetof(cg::Vertex, normal))},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(cg::Vertex, uv)},
    };
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = 1;
    input.pVertexBindingDescriptions = &binding;
    input.vertexAttributeDescriptionCount = unlit ? 2 : std::size(attributes);
    input.pVertexAttributeDescriptions = attributes;
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = topology;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = unlit ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS;
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;
    VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline.stageCount = 2;
    pipeline.pStages = stages;
    pipeline.pVertexInputState = &input;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &viewport;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &multisample;
    pipeline.pDepthStencilState = &depth;
    pipeline.pColorBlendState = &blend;
    pipeline.pDynamicState = &dynamic;
    pipeline.layout = pipelineLayout_;
    pipeline.renderPass = renderPass_;
    VkPipeline output = VK_NULL_HANDLE;
    VkResult result = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipeline, nullptr, &output);
    vkDestroyShaderModule(device_, fragment, nullptr);
    vkDestroyShaderModule(device_, vertex, nullptr);
    check(result, "Create scene pipeline");
    return output;
}

// При новом размере заменяем изображения сцены, дождавшись GPU.
void SceneRenderer::resize(uint32_t width, uint32_t height) {
    width = std::max(1u, width);
    height = std::max(1u, height);
    if (width_ == width && height_ == height) return;
    check(vkDeviceWaitIdle(device_), "Wait before resize");
    destroyTarget();
    width_ = width;
    height_ = height;
    color_ = makeImage(width_, height_, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT);
    depth_ = makeImage(width_, height_, depthFormat_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT);
    VkImageView attachments[] = {color_.view, depth_.view};
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = renderPass_;
    info.attachmentCount = 2;
    info.pAttachments = attachments;
    info.width = width_;
    info.height = height_;
    info.layers = 1;
    check(vkCreateFramebuffer(device_, &info, nullptr, &framebuffer_), "Create scene framebuffer");
    // Регистрируем цветовую текстуру сцены для показа в ImGui.
    textureSet_ = ImGui_ImplVulkan_AddTexture(sampler_, color_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

namespace {
// Упаковываем три компоненты и дополнительное число в vec4.
cg::Vec4 pack(cg::Vec3 v, float w = 0) { return {v.x, v.y, v.z, w}; }
// Нулевое направление заменяем направлением вниз.
cg::Vec3 safeDirection(cg::Vec3 v) {
    const float magnitude = cg::length(v);
    return magnitude > 1e-6f && std::isfinite(magnitude) ? v / magnitude : cg::Vec3{0, -1, 0};
}
// Для почти вертикального луча выбираем другую опорную ось.
cg::Vec3 lightUp(cg::Vec3 direction) {
    return std::abs(direction.y) > 0.95f ? cg::Vec3{1, 0, 0} : cg::Vec3{0, 1, 0};
}
}

void SceneRenderer::updateShadows(const cg::Scene& scene) {
    shadowData_.options = {};
    shadowData_.parameters.x = std::clamp(scene.shadows.depthBias, 0.0f, 0.01f);
    const float width = std::max(1.0f, scene.shadows.orthoWidth);
    const cg::Vec3 center{0, -1, 0};
    const auto sun = safeDirection(scene.directional.direction);
    shadowData_.lightViewProjection[0] = cg::orthographicRH_ZO(width, width, 1.0f, 48.0f)
        * cg::lookAt(center - sun * 24.0f, center, lightUp(sun));
    shadowData_.options[0] = scene.shadows.directionalEnabled ? 1u : 0u;

    const int selected = scene.shadows.spotlightIndex;
    if (selected >= 0 && static_cast<size_t>(selected) < scene.spotLights.size()) {
        const auto& light = scene.spotLights[selected];
        const auto direction = safeDirection(light.direction);
        const float halfAngle = cg::radians(std::clamp(light.outerAngleDegrees, 0.5f, 89.0f));
        shadowData_.lightViewProjection[1] = cg::perspectiveRH_ZO(2.0f * halfAngle, 1.0f, 0.3f, 60.0f)
            * cg::lookAt(light.position, light.position + direction, lightUp(direction));
        shadowData_.options[1] = static_cast<uint32_t>(selected) + 1u;
    }
    std::memcpy(shadowUniform_.mapped, &shadowData_, sizeof(shadowData_));
}

// После ожидания GPU обновляем данные камеры, материала и всех источников.
void SceneRenderer::update(const cg::Scene& scene, const cg::Mat4& view, const cg::Mat4& projection) {
    if (scene.pointLights.size() > maxStorageRange_ / sizeof(PointData) ||
        scene.spotLights.size() > maxStorageRange_ / sizeof(SpotData))
        throw std::runtime_error("Light count exceeds the GPU storage buffer limit");
    if (ensureBuffer(pointBuffer_, std::max<size_t>(1, scene.pointLights.size()) * sizeof(PointData),
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, maxStorageRange_))
        writeSceneBuffer(1, pointBuffer_, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    if (ensureBuffer(spotBuffer_, std::max<size_t>(1, scene.spotLights.size()) * sizeof(SpotData),
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, maxStorageRange_))
        writeSceneBuffer(2, spotBuffer_, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    // Копируем позиции, RGB и интенсивности точечных источников в SSBO.
    auto* points = static_cast<PointData*>(pointBuffer_.mapped);
    for (size_t i = 0; i < scene.pointLights.size(); ++i) {
        const auto& light = scene.pointLights[i];
        points[i] = {pack(light.position), pack(light.color, std::max(0.f, light.intensity))};
    }
    // Для прожекторов также сохраняем направление и косинусы полууглов.
    auto* spots = static_cast<SpotData*>(spotBuffer_.mapped);
    for (size_t i = 0; i < scene.spotLights.size(); ++i) {
        const auto& light = scene.spotLights[i];
        const float outer = std::clamp(light.outerAngleDegrees, 0.f, 89.f);
        const float inner = std::clamp(light.innerAngleDegrees, 0.f, outer);
        spots[i] = {pack(light.position), pack(safeDirection(light.direction), std::cos(cg::radians(inner))),
                    pack(light.color, std::max(0.f, light.intensity)),
                    {std::cos(cg::radians(outer)), 0, 0, 0}};
    }
    // Передаём общие параметры и количество точек и прожекторов.
    SceneUniform globals{};
    globals.viewProjection = projection * view;
    globals.cameraPosition = pack(scene.camera.position, 1);
    globals.ambient = pack(scene.ambientColor, scene.lightingEnabled ? scene.ambientIntensity : 0.0f);
    globals.directionalDirection = pack(safeDirection(scene.directional.direction));
    globals.directionalColorIntensity = pack(scene.directional.color,
                                            scene.lightingEnabled ? scene.directional.intensity : 0.0f);
    if (scene.lightingEnabled) {
        globals.lightCounts = {static_cast<uint32_t>(scene.pointLights.size()),
                               static_cast<uint32_t>(scene.spotLights.size()), 0, 0};
    }
    std::memcpy(sceneUniform_.mapped, &globals, sizeof(globals));

    // Каждая модель занимает слот с выровненным началом в общем буфере.
    auto* modelData = static_cast<std::byte*>(modelUniform_.mapped);
    for (size_t i = 0; i < scene.models.size(); ++i) {
        const auto& model = scene.models[i];
        const auto& material = model.material;
        const ModelUniform uniform{model.transform, pack(material.specular, material.shininess)};
        std::memcpy(modelData + i * modelStride_, &uniform, sizeof(uniform));
        modelTransforms_[i] = model.transform;
        modelMaterials_[i] = model.textureIndex;
        const bool usesAtlas = model.textureIndex == gifMaterial;
        modelSampling_[i] = {usesAtlas ? gifFrameRegion(scene.timeSeconds) : cg::Vec4{}, scene.timeSeconds,
                             model.animatedSampling ? 1u : 0u, usesAtlas ? 1u : 0u};
    }
    const ModelUniform floor{cg::Mat4::identity(), {0, 0, 0, 1}};
    std::memcpy(modelData + cylinderCount * modelStride_, &floor, sizeof(floor));
    modelTransforms_[cylinderCount] = floor.model;
    modelMaterials_[cylinderCount] = floorMaterial;
    updateShadows(scene);
    updateMarkers(scene);
}

// Создаём рисунки источников; выключенный показ не отключает сам свет.
void SceneRenderer::updateMarkers(const cg::Scene& scene) {
    std::vector<MarkerVertex> triangles, lines;
    const auto markerVertex = [](cg::Vec3 p, cg::Vec3 color) {
        return MarkerVertex{{p.x, p.y, p.z}, {color.x, color.y, color.z}};
    };
    // Маленький куб показывает положение и цвет источника.
    const auto cube = [&triangles, &markerVertex](cg::Vec3 center, cg::Vec3 color) {
        constexpr float size = .09f;
        constexpr int indices[] = {0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,
                                   3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5};
        const cg::Vec3 corners[] = {{-size,-size,-size},{size,-size,-size},{size,size,-size},{-size,size,-size},
                                    {-size,-size,size},{size,-size,size},{size,size,size},{-size,size,size}};
        for (int index : indices) triangles.push_back(markerVertex(center + corners[index], color));
    };
    if (scene.showLightMarkers) {
        for (const auto& light : scene.pointLights) cube(light.position, light.color);
        for (const auto& light : scene.spotLights) cube(light.position, light.color);
    }
    if (scene.showLightMarkers) {
        // Пары белых вершин задают линии конуса прожектора.
        const auto line = [&lines, &markerVertex](cg::Vec3 a, cg::Vec3 b) {
            lines.push_back(markerVertex(a, {1, 1, 1}));
            lines.push_back(markerVertex(b, {1, 1, 1}));
        };
        for (const auto& light : scene.spotLights) {
            const auto direction = safeDirection(light.direction);
            // Строим две оси поперёк направления прожектора.
            const auto right = cg::normalize(cg::cross(direction, lightUp(direction)));
            const auto up = cg::cross(right, direction);
            // Это длина только рисунка конуса; радиус зависит от внешнего угла.
            constexpr float coneLength = 1.8f;
            const auto center = light.position + direction * coneLength;
            const float radius = coneLength * std::tan(cg::radians(std::clamp(light.outerAngleDegrees, 0.f, 89.f)));
            constexpr int segments = 32;
            for (int i = 0; i < segments; ++i) {
                const float a = 2 * cg::pi * i / segments, b = 2 * cg::pi * (i + 1) / segments;
                const auto p = center + (right * std::cos(a) + up * std::sin(a)) * radius;
                const auto q = center + (right * std::cos(b) + up * std::sin(b)) * radius;
                line(p, q);
                if (i % 8 == 0) line(light.position, p);
            }
            line(light.position, center);
        }
    }
    // Копируем построенные кубы и линии в отдельные vertex buffers.
    markerVertexCount_ = static_cast<uint32_t>(triangles.size());
    lineVertexCount_ = static_cast<uint32_t>(lines.size());
    if (!triangles.empty()) {
        ensureBuffer(markerVertices_, triangles.size() * sizeof(MarkerVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                     std::numeric_limits<VkDeviceSize>::max() / 2);
        std::memcpy(markerVertices_.mapped, triangles.data(), triangles.size() * sizeof(MarkerVertex));
    }
    if (!lines.empty()) {
        ensureBuffer(lineVertices_, lines.size() * sizeof(MarkerVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                     std::numeric_limits<VkDeviceSize>::max() / 2);
        std::memcpy(lineVertices_.mapped, lines.data(), lines.size() * sizeof(MarkerVertex));
    }
}

void SceneRenderer::drawMesh(VkCommandBuffer command, size_t modelIndex) const {
    const bool floor = modelIndex == cylinderCount;
    vkCmdDrawIndexed(command, floor ? floorIndexCount : indexCount_, 1, floor ? indexCount_ : 0, 0, 0);
}

void SceneRenderer::recordShadowMaps(VkCommandBuffer command) {
    constexpr VkPipelineStageFlags depthTests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    std::array<VkImageMemoryBarrier, 2> barriers{};
    for (size_t i = 0; i < shadowMaps_.size(); ++i) {
        auto& barrier = barriers[i];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = shadowMaps_[i].image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    }
    // После чтения предыдущего кадра изображения снова становятся вложениями глубины.
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, depthTests, 0,
                         0, nullptr, 0, nullptr, barriers.size(), barriers.data());
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline_);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &vertices_.buffer, &offset);
    vkCmdBindIndexBuffer(command, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);
    for (size_t i = 0; i < shadowMaps_.size(); ++i) {
        VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depth.imageView = shadowMaps_[i].view;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.clearValue.depthStencil = {1.0f, 0};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent = {shadowSize, shadowSize};
        rendering.layerCount = 1;
        rendering.pDepthAttachment = &depth;
        vkCmdBeginRendering(command, &rendering);
        if (shadowData_.options[i] != 0) {
            for (size_t model = 0; model < modelCount; ++model) {
                const auto lightMvp = shadowData_.lightViewProjection[i] * modelTransforms_[model];
                vkCmdPushConstants(command, shadowLayout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(lightMvp), &lightMvp);
                drawMesh(command, model);
            }
        }
        vkCmdEndRendering(command);
    }
    // Открываем запись depth для чтения из sampler2DShadow в основном проходе.
    for (auto& barrier : barriers) {
        std::swap(barrier.oldLayout, barrier.newLayout);
        barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    vkCmdPipelineBarrier(command, depthTests, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, nullptr, 0, nullptr, barriers.size(), barriers.data());
}

// Записываем команды GPU; здесь также задаётся цвет фона сцены.
void SceneRenderer::record(VkCommandBuffer command) {
    recordShadowMaps(command);
    VkClearValue clear[2]{};
    clear[0].color = {{0.055f, 0.075f, 0.105f, 1.f}};
    clear[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = renderPass_;
    begin.framebuffer = framebuffer_;
    begin.renderArea.extent = {width_, height_};
    begin.clearValueCount = 2;
    begin.pClearValues = clear;
    vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
    // Задаём размер рисования и прямоугольник, за который нельзя выходить.
    VkViewport viewport{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
    VkRect2D scissor{{0, 0}, {width_, height_}};
    vkCmdSetViewport(command, 0, 1, &viewport);
    vkCmdSetScissor(command, 0, 1, &scissor);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &vertices_.buffer, &offset);
    vkCmdBindIndexBuffer(command, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);
    // set=0 общий, set=1 выбирает текстуры и смещение данных для каждого объекта.
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0,
                            1, &sceneSet_, 0, nullptr);
    for (size_t i = 0; i < modelCount; ++i) {
        const auto material = materialSets_.at(modelMaterials_[i]);
        const auto dynamicOffset = static_cast<uint32_t>(i * modelStride_);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 1,
                                1, &material, 1, &dynamicOffset);
        vkCmdPushConstants(command, pipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(SamplingPush), &modelSampling_[i]);
        drawMesh(command, i);
    }
    // После цилиндра рисуем неосвещаемые кубы и линии с проверкой глубины.
    if (markerVertexCount_) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, markerPipeline_);
        vkCmdBindVertexBuffers(command, 0, 1, &markerVertices_.buffer, &offset);
        vkCmdDraw(command, markerVertexCount_, 1, 0, 0);
    }
    if (lineVertexCount_) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, linePipeline_);
        vkCmdBindVertexBuffers(command, 0, 1, &lineVertices_.buffer, &offset);
        vkCmdDraw(command, lineVertexCount_, 1, 0, 0);
    }
    vkCmdEndRenderPass(command);
}

// Снимаем отображение памяти и удаляем буфер.
void SceneRenderer::destroy(Buffer& buffer) {
    if (buffer.mapped) vkUnmapMemory(device_, buffer.memory);
    if (buffer.buffer) vkDestroyBuffer(device_, buffer.buffer, nullptr);
    if (buffer.memory) vkFreeMemory(device_, buffer.memory, nullptr);
    buffer = {};
}
// Удаляем view, затем изображение и память.
void SceneRenderer::destroy(Image& image) {
    if (image.view) vkDestroyImageView(device_, image.view, nullptr);
    if (image.image) vkDestroyImage(device_, image.image, nullptr);
    if (image.memory) vkFreeMemory(device_, image.memory, nullptr);
    image = {};
}
// Убираем текстуру из ImGui и удаляем framebuffer сцены.
void SceneRenderer::destroyTarget() {
    if (textureSet_) ImGui_ImplVulkan_RemoveTexture(textureSet_);
    textureSet_ = VK_NULL_HANDLE;
    if (framebuffer_) vkDestroyFramebuffer(device_, framebuffer_, nullptr);
    framebuffer_ = VK_NULL_HANDLE;
    destroy(depth_);
    destroy(color_);
}
// Ждём завершения GPU и освобождаем все ресурсы renderer.
void SceneRenderer::shutdown() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    destroyTarget();
    vkDestroyPipeline(device_, shadowPipeline_, nullptr);
    vkDestroyPipelineLayout(device_, shadowLayout_, nullptr);
    vkDestroyPipeline(device_, linePipeline_, nullptr);
    vkDestroyPipeline(device_, markerPipeline_, nullptr);
    vkDestroyPipeline(device_, pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
    vkDestroyRenderPass(device_, renderPass_, nullptr);
    vkDestroyDescriptorPool(device_, pool_, nullptr);
    vkDestroyDescriptorSetLayout(device_, modelLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, sceneLayout_, nullptr);
    vkDestroyCommandPool(device_, uploadPool_, nullptr);
    vkDestroySampler(device_, sampler_, nullptr);
    vkDestroySampler(device_, materialSampler_, nullptr);
    vkDestroySampler(device_, shadowSampler_, nullptr);
    for (auto& map : shadowMaps_) destroy(map);
    destroy(shadowUniform_);
    destroy(floorAlbedo_);
    destroy(gifAtlas_);
    destroy(tilesEmissive_);
    destroy(tilesSpecular_);
    destroy(tiles_);
    destroy(photoEmissive_);
    destroy(photoSpecular_);
    destroy(photo_);
    destroy(blackMap_);
    destroy(sceneUniform_);
    destroy(pointBuffer_);
    destroy(spotBuffer_);
    destroy(markerVertices_);
    destroy(lineVertices_);
    destroy(modelUniform_);
    destroy(indices_);
    destroy(vertices_);
    device_ = VK_NULL_HANDLE;
}

