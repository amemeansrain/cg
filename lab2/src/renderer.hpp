// Ресурсы отрисовки сцены и функции управления ими.
#pragma once

#include "cylinder.hpp"
#include "scene.hpp"
#include <vulkan/vulkan.h>
#include <array>
#include <string>
#include <vector>

class SceneRenderer {
public:
    // Создаём ресурсы, обновляем данные, записываем рисование и освобождаем память.
    void initialize(VkPhysicalDevice physical, VkDevice device);
    void resize(uint32_t width, uint32_t height);
    void update(const cg::Scene& scene, const cg::Mat4& view, const cg::Mat4& projection);
    void record(VkCommandBuffer commandBuffer);
    void shutdown();
    VkDescriptorSet texture() const { return textureSet_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint32_t indexCount() const { return indexCount_; }

private:
    // GPU-буфер, его память и указатель для записи с CPU.
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };
    // Изображение, его память и view для доступа из Vulkan.
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    // Маркеры света используют XYZ и RGB, без нормалей.
    struct MarkerVertex { float position[3], color[3]; };
    // Общий UBO сцены: камера, свет и числа источников; set=0, binding=0.
    struct alignas(16) SceneUniform {
        cg::Mat4 viewProjection;
        cg::Vec4 cameraPosition, ambient, directionalDirection, directionalColorIntensity;
        std::array<uint32_t, 4> lightCounts{};
    };
    // UBO модели: матрица и материал; set=1, binding=0.
    struct alignas(16) ModelUniform {
        cg::Mat4 model;
        cg::Vec4 albedo, specularShininess;
    };
    // Формат одного источника в SSBO; данные упакованы в vec4.
    struct alignas(16) PointData { cg::Vec4 position, colorIntensity; };
    struct alignas(16) SpotData { cg::Vec4 position, directionInner, colorIntensity, outer; };
    // Проверяем совпадение размеров CPU-структур с разметкой шейдера.
    static_assert(sizeof(SceneUniform) == 144 && sizeof(ModelUniform) == 96);
    static_assert(sizeof(PointData) == 32 && sizeof(SpotData) == 64);

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags properties) const;
    Buffer makeBuffer(VkDeviceSize size, VkBufferUsageFlags usage);
    bool ensureBuffer(Buffer& buffer, VkDeviceSize required, VkBufferUsageFlags usage,
                      VkDeviceSize maximum);
    void writeSceneBuffer(uint32_t binding, const Buffer& buffer, VkDescriptorType type);
    Image makeImage(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect);
    void destroy(Buffer& buffer);
    void destroy(Image& image);
    void destroyTarget();
    void createRenderPass();
    void createPipelines();
    VkPipeline createPipeline(bool unlit, VkPrimitiveTopology topology);
    VkShaderModule loadShader(const std::string& filename);
    void updateMarkers(const cg::Scene& scene);

    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout sceneLayout_ = VK_NULL_HANDLE, modelLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE, markerPipeline_ = VK_NULL_HANDLE,
               linePipeline_ = VK_NULL_HANDLE;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSet textureSet_ = VK_NULL_HANDLE, sceneSet_ = VK_NULL_HANDLE,
                    modelSet_ = VK_NULL_HANDLE;
    VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    // Отдельные буферы для сетки, света и его визуализации.
    Buffer vertices_, indices_, sceneUniform_, pointBuffer_, spotBuffer_, markerVertices_, lineVertices_;
    Buffer modelUniform_;
    Image color_, depth_;
    uint32_t width_ = 0, height_ = 0, indexCount_ = 0;
    uint32_t markerVertexCount_ = 0, lineVertexCount_ = 0;
    VkDeviceSize maxStorageRange_ = 0;
};
