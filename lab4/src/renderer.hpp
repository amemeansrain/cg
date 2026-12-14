// Ресурсы отрисовки сцены и функции управления ими.
#pragma once

#include "cylinder.hpp"
#include "scene.hpp"
#include <vulkan/vulkan.h>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

class SceneRenderer {
public:
    // Создаём ресурсы, обновляем данные, записываем рисование и освобождаем память.
    void initialize(VkPhysicalDevice physical, VkDevice device, VkQueue queue, uint32_t queueFamily);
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
    struct alignas(16) ShadowUniform {
        std::array<cg::Mat4, 2> lightViewProjection;
        cg::Vec4 parameters; // x: сдвиг опорной глубины.
        std::array<uint32_t, 4> options{}; // x: солнце, y: номер прожектора плюс один.
    };
    // Один динамический UBO хранит матрицы и параметры блика всех моделей.
    struct alignas(16) ModelUniform {
        cg::Mat4 model;
        cg::Vec4 specularShininess;
    };
    struct SamplingPush {
        cg::Vec4 frameRegion; // Смещение и масштаб кадра GIF в атласе.
        float timeSeconds;
        uint32_t enabled;
        uint32_t usesAtlas;
    };
    struct GifFrame {
        double endSeconds;
        cg::Vec4 region;
    };
    static constexpr size_t gifMaterial = 3;
    static constexpr size_t floorMaterial = 4;
    static constexpr size_t materialCount = 5;
    static constexpr size_t cylinderCount = std::tuple_size_v<decltype(cg::Scene::models)>;
    static constexpr size_t modelCount = cylinderCount + 1;
    static constexpr uint32_t floorIndexCount = 6;
    static constexpr uint32_t shadowSize = 2048;
    static_assert(offsetof(SamplingPush, timeSeconds) == 16 && sizeof(SamplingPush) == 28);
    // Формат одного источника в SSBO; данные упакованы в vec4.
    struct alignas(16) PointData { cg::Vec4 position, colorIntensity; };
    struct alignas(16) SpotData { cg::Vec4 position, directionInner, colorIntensity, outer; };
    // Проверяем совпадение размеров CPU-структур с разметкой шейдера.
    static_assert(sizeof(SceneUniform) == 144 && sizeof(ModelUniform) == 80);
    static_assert(sizeof(ShadowUniform) == 160 && offsetof(ShadowUniform, options) == 144);
    static_assert(sizeof(PointData) == 32 && sizeof(SpotData) == 64);

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags properties) const;
    Buffer makeBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                      VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    bool ensureBuffer(Buffer& buffer, VkDeviceSize required, VkBufferUsageFlags usage,
                      VkDeviceSize maximum);
    void writeSceneBuffer(uint32_t binding, const Buffer& buffer, VkDescriptorType type);
    Image makeImage(uint32_t width, uint32_t height, VkFormat format,
                    VkImageUsageFlags usage, VkImageAspectFlags aspect);
    void uploadMeshBuffer(Buffer& destination, const void* data, VkDeviceSize size,
                          VkBufferUsageFlags usage, VkAccessFlags access);
    void uploadTexture(Image& destination, const unsigned char* pixels, uint32_t width,
                       uint32_t height, VkFormat format);
    void loadTexture(Image& destination, const char* filename, VkFormat format);
    void loadGifTexture(const char* filename, VkFormat format, uint32_t maxImageDimension);
    cg::Vec4 gifFrameRegion(float timeSeconds) const;
    void createMaterials(uint32_t maxImageDimension);
    void writeMaterial(size_t index, const Image& albedo, const Image& specular, const Image& emissive);
    void beginUpload();
    void finishUpload();
    void destroy(Buffer& buffer);
    void destroy(Image& image);
    void destroyTarget();
    void createRenderPass();
    void createPipelines();
    VkPipeline createPipeline(bool unlit, VkPrimitiveTopology topology);
    void createShadowMaps();
    void createShadowPipeline();
    void updateShadows(const cg::Scene& scene);
    void recordShadowMaps(VkCommandBuffer command);
    void drawMesh(VkCommandBuffer command, size_t modelIndex) const;
    VkShaderModule loadShader(const std::string& filename);
    void updateMarkers(const cg::Scene& scene);

    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    VkCommandBuffer uploadCommand_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout sceneLayout_ = VK_NULL_HANDLE, modelLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout shadowLayout_ = VK_NULL_HANDLE;
    VkPipeline shadowPipeline_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE, markerPipeline_ = VK_NULL_HANDLE,
               linePipeline_ = VK_NULL_HANDLE;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE, materialSampler_ = VK_NULL_HANDLE;
    VkSampler shadowSampler_ = VK_NULL_HANDLE;
    VkDescriptorSet textureSet_ = VK_NULL_HANDLE, sceneSet_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, materialCount> materialSets_{};
    std::array<uint32_t, modelCount> modelMaterials_{};
    std::array<SamplingPush, modelCount> modelSampling_{};
    std::array<cg::Mat4, modelCount> modelTransforms_{};
    ShadowUniform shadowData_{};
    std::array<Image, 2> shadowMaps_{};
    VkFormat shadowFormat_ = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    // Отдельные буферы для сетки, света и его визуализации.
    Buffer vertices_, indices_, sceneUniform_, pointBuffer_, spotBuffer_, markerVertices_, lineVertices_;
    Buffer modelUniform_, shadowUniform_;
    Image color_, depth_;
    Image blackMap_, photo_, photoSpecular_, photoEmissive_, tiles_, tilesSpecular_, tilesEmissive_;
    Image gifAtlas_, floorAlbedo_;
    std::vector<GifFrame> gifFrames_;
    uint32_t width_ = 0, height_ = 0, indexCount_ = 0;
    uint32_t markerVertexCount_ = 0, lineVertexCount_ = 0;
    VkDeviceSize maxStorageRange_ = 0, modelStride_ = 0;
};
