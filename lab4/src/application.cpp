// Интерфейс ЛР4: тени, текстуры цилиндров, камера и свет.
#include "application.hpp"
#include "renderer.hpp"
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace application {
namespace {
SceneRenderer renderer;
cg::Scene scene;
int selectedPoint = 0, selectedSpot = 0;
int selectedModel = 1;
bool pauseAnimation = false;
cg::Mat4 view, projection;

// Меняем положение камеры, три угла поворота и угол обзора.
void cameraControls() {
    auto& camera = scene.camera;
    ImGui::TextUnformatted("Position X / Y / Z");
    ImGui::DragFloat3("##cameraPosition", &camera.position.x, .03f);
    ImGui::SliderFloat("Yaw", &camera.yawDegrees, -180, 180, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Pitch", &camera.pitchDegrees, -89, 89, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Roll", &camera.rollDegrees, -180, 180, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Field of view", &camera.fovDegrees, 15, 100, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
}

// Меняем набор текстур и параметры блика для выбранного цилиндра.
void materialControls() {
    const char* models[] = {"Left cylinder", "Right cylinder"};
    ImGui::Combo("Model", &selectedModel, models, IM_ARRAYSIZE(models));
    auto& model = scene.models[selectedModel];
    const char* textures[] = {"Photo", "Photo with maps", "Ceramic tiles", "Ronaldo (GIF)"};
    int textureIndex = static_cast<int>(model.textureIndex);
    if (ImGui::Combo("Texture", &textureIndex, textures, IM_ARRAYSIZE(textures)))
        model.textureIndex = static_cast<std::uint32_t>(textureIndex);
    ImGui::Checkbox("Animated sampling", &model.animatedSampling);
    ImGui::Checkbox("Pause animation", &pauseAnimation);

    ImGui::Separator();
    auto& material = model.material;
    ImGui::BeginDisabled(model.textureIndex == 0 || model.textureIndex == 3);
    ImGui::ColorEdit3("Specular color", &material.specular.x);
    ImGui::SliderFloat("Shininess", &material.shininess, 1, 256, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndDisabled();
    if (ImGui::Button("Plain photo on both")) {
        for (auto& item : scene.models) {
            item.textureIndex = 0;
            item.animatedSampling = false;
        }
    }
}

// Управляем списком и возвращаем индекс удалённого источника или -1.
template<class Light>
int chooseLight(const char* label, std::vector<Light>& lights, int& selected) {
    selected = std::clamp(selected, 0, std::max(0, static_cast<int>(lights.size()) - 1));
    char preview[64];
    if (lights.empty()) std::snprintf(preview, sizeof(preview), "No lights");
    else std::snprintf(preview, sizeof(preview), "%s %d / %zu", label, selected + 1, lights.size());
    if (ImGui::BeginCombo("Selected", preview)) {
        for (int i = 0; i < static_cast<int>(lights.size()); ++i) {
            char item[48];
            std::snprintf(item, sizeof(item), "%s %d", label, i + 1);
            if (ImGui::Selectable(item, selected == i)) selected = i;
        }
        ImGui::EndCombo();
    }
    // Новый источник получает начальные значения из scene.hpp.
    if (ImGui::Button("Add")) {
        lights.emplace_back();
        selected = static_cast<int>(lights.size()) - 1;
    }
    ImGui::SameLine();
    // Если список пуст, удаление недоступно.
    int removed = -1;
    ImGui::BeginDisabled(lights.empty());
    if (ImGui::Button("Remove")) {
        removed = selected;
        lights.erase(lights.begin() + selected);
        selected = std::min(selected, std::max(0, static_cast<int>(lights.size()) - 1));
    }
    ImGui::EndDisabled();
    return removed;
}

// Настройки ambient, направленного, точечного света и прожекторов.
void lightControls() {
    if (ImGui::CollapsingHeader("Ambient", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::ColorEdit3("Ambient color", &scene.ambientColor.x);
        ImGui::SliderFloat("Ambient intensity", &scene.ambientIntensity, 0, 1, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    }
    if (ImGui::CollapsingHeader("Directional", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& light = scene.directional;
        ImGui::TextUnformatted("Ray direction X / Y / Z");
        ImGui::DragFloat3("##directionalDirection", &light.direction.x, .01f, -1, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::ColorEdit3("Sun color", &light.color.x);
        ImGui::SliderFloat("Sun intensity", &light.intensity, 0, 5, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }
    if (ImGui::CollapsingHeader("Point lights", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Разделяем одинаково названные виджеты разных групп света.
        ImGui::PushID("point");
        chooseLight("Point", scene.pointLights, selectedPoint);
        if (!scene.pointLights.empty()) {
            auto& light = scene.pointLights[selectedPoint];
            ImGui::TextUnformatted("Position X / Y / Z");
            ImGui::DragFloat3("##position", &light.position.x, .02f);
            ImGui::ColorEdit3("Color", &light.color.x);
            ImGui::SliderFloat("Intensity", &light.intensity, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::PopID();
    }
    if (ImGui::CollapsingHeader("Spot lights", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("spot");
        const int removed = chooseLight("Spot", scene.spotLights, selectedSpot);
        if (removed >= 0) {
            int& shadowSpot = scene.shadows.spotlightIndex;
            if (shadowSpot == removed) shadowSpot = -1;
            else if (shadowSpot > removed) --shadowSpot;
        }
        if (!scene.spotLights.empty()) {
            auto& light = scene.spotLights[selectedSpot];
            ImGui::TextUnformatted("Position X / Y / Z");
            ImGui::DragFloat3("##position", &light.position.x, .02f);
            ImGui::TextUnformatted("Ray direction X / Y / Z");
            ImGui::DragFloat3("##direction", &light.direction.x, .01f);
            ImGui::ColorEdit3("Color", &light.color.x);
            ImGui::SliderFloat("Intensity", &light.intensity, 0, 150, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            // Внутренний полуугол не должен превышать внешний.
            if (ImGui::SliderFloat("Inner half-angle", &light.innerAngleDegrees, 0, 89, "%.1f deg", ImGuiSliderFlags_AlwaysClamp))
                light.outerAngleDegrees = std::max(light.outerAngleDegrees, light.innerAngleDegrees);
            ImGui::SliderFloat("Outer half-angle", &light.outerAngleDegrees,
                               light.innerAngleDegrees, 89, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::PopID();
    }
}

void shadowControls() {
    auto& shadows = scene.shadows;
    ImGui::Checkbox("Sun shadows", &shadows.directionalEnabled);
    ImGui::SliderFloat("Ortho width", &shadows.orthoWidth, 4.f, 24.f, "%.1f units", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("Width and height of the sun's orthographic projection.");
    ImGui::TextDisabled("Covered area %.1f sq. units", shadows.orthoWidth * shadows.orthoWidth);
    ImGui::SliderFloat("Depth bias", &shadows.depthBias, 0.f, .008f, "%.5f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("Offset used for depth comparisons in both shadow maps.");

    const int spotCount = static_cast<int>(scene.spotLights.size());
    if (shadows.spotlightIndex < -1 || shadows.spotlightIndex >= spotCount) shadows.spotlightIndex = -1;
    char preview[32] = "Off";
    if (shadows.spotlightIndex >= 0)
        std::snprintf(preview, sizeof(preview), "Spot %d", shadows.spotlightIndex + 1);
    if (ImGui::BeginCombo("Spot shadows", preview)) {
        if (ImGui::Selectable("Off", shadows.spotlightIndex == -1)) shadows.spotlightIndex = -1;
        for (int i = 0; i < spotCount; ++i) {
            char label[32];
            std::snprintf(label, sizeof(label), "Spot %d", i + 1);
            if (ImGui::Selectable(label, shadows.spotlightIndex == i)) shadows.spotlightIndex = i;
        }
        ImGui::EndCombo();
    }
}

// Собираем вкладки и переключатель показа световых маркеров.
void controls() {
    ImGui::TextUnformatted("LAB 4 / SHADOW MAPPING");
    ImGui::TextDisabled("Variant 8 - Cylinder, 50 segments");
    ImGui::Separator();
    ImGui::PushItemWidth(-145.f);
    if (ImGui::BeginTabBar("Settings")) {
        if (ImGui::BeginTabItem("Shadows")) { shadowControls(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Textures")) { materialControls(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Camera")) { cameraControls(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Lights")) { lightControls(); ImGui::EndTabItem(); }
        ImGui::EndTabBar();
    }
    ImGui::PopItemWidth();
    ImGui::Separator();
    ImGui::Checkbox("Enable lighting", &scene.lightingEnabled);
    ImGui::Checkbox("Show light sources", &scene.showLightMarkers);
}
}

// Настраиваем тему, шрифт и ресурсы отрисовки.
bool initialize() {
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowPadding = {12, 12};
    style.FramePadding = {8, 5};
    style.FrameRounding = 4;
    style.Colors[ImGuiCol_CheckMark] = {0.75f, 0.66f, 1.0f, 1.0f};
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.Fonts->AddFontFromFileTTF(CG_FONT_PATH, 17.f);
    auto& ctx = graphics::internal::context;
    renderer.initialize(ctx.physical_device, ctx.device, ctx.graphics_queue, ctx.graphics_queue_index);
    return true;
}

// Читаем настройки, определяем размер сцены и пересчитываем камеру.
void update() {
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("Lab 4 - Variant 8", nullptr, ImGuiWindowFlags_NoDecoration |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    const auto available = ImGui::GetContentRegionAvail();
    const float panelWidth = std::min(390.f, available.x * .43f);
    const float sceneWidth = std::max(1.f, available.x - panelWidth - ImGui::GetStyle().ItemSpacing.x);
    const float sceneHeight = std::max(1.f, available.y);
    const ImVec2 sceneCursor = ImGui::GetCursorPos();

    ImGui::SetCursorPos({sceneCursor.x + sceneWidth + ImGui::GetStyle().ItemSpacing.x, sceneCursor.y});
    ImGui::BeginChild("Controls", {panelWidth, sceneHeight});
    controls();
    ImGui::EndChild();
    if (!pauseAnimation) scene.timeSeconds += ImGui::GetIO().DeltaTime;

    ImGui::SetCursorPos(sceneCursor);
    // Учитываем физические пиксели Retina.
    const auto framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
    renderer.resize(static_cast<uint32_t>(sceneWidth * framebufferScale.x),
                    static_cast<uint32_t>(sceneHeight * framebufferScale.y));
    ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(renderer.texture())),
                 {sceneWidth, sceneHeight});
    // Матрицы зависят от камеры; FOV редактируется, near=0.1, far=100.
    view = scene.camera.view();
    const float aspect = static_cast<float>(renderer.width()) / renderer.height();
    projection = cg::perspectiveRH_ZO(cg::radians(scene.camera.fovDegrees), aspect, .1f, 100.f, true);
    ImGui::End();
}

// Передаём свет и материал на GPU, затем записываем рисование сцены.
void render(const graphics::internal::FrameData& fd) {
    if (!fd.command_buffer) return;
    auto& ctx = graphics::internal::context;
    renderer.update(scene, view, projection);
    if (vkResetCommandBuffer(fd.command_buffer, 0) != VK_SUCCESS) throw std::runtime_error("Reset commands failed");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(fd.command_buffer, &begin) != VK_SUCCESS) throw std::runtime_error("Begin commands failed");
    renderer.record(fd.command_buffer);
    VkClearValue clear[2]{};
    clear[0].color = {{.055f, .075f, .105f, 1.f}};
    clear[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = ctx.render_pass;
    pass.framebuffer = fd.framebuffer;
    pass.renderArea.extent = ctx.swapchain_extent;
    pass.clearValueCount = 2;
    pass.pClearValues = clear;
    vkCmdBeginRenderPass(fd.command_buffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(fd.command_buffer);
    if (vkEndCommandBuffer(fd.command_buffer) != VK_SUCCESS) throw std::runtime_error("End commands failed");
}

// Удаляем ресурсы сцены перед выключением Vulkan.
void shutdown() { renderer.shutdown(); }
}
