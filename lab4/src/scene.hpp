// Начальные параметры камеры, материала и источников света.
#pragma once

#include "math.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace cg {

// Альбедо берётся из текстуры. Цвет и резкость блика задаются отдельно.
struct Material {
    Vec3 specular{1.0f, 1.0f, 1.0f};
    float shininess = 38.0f;
};

// Положение, повороты yaw/pitch/roll и угол обзора; углы здесь в градусах.
struct Camera {
    Vec3 position{0.0f, 1.8f, 7.8f};
    float yawDegrees = -90.0f;
    float pitchDegrees = -12.995f;
    float rollDegrees = 0.0f;
    float fovDegrees = 39.0f;

    // По yaw и pitch вычисляем направление взгляда.
    Vec3 forward() const {
        const float yaw = radians(yawDegrees), pitch = radians(pitchDegrees);
        return safeNormalize({std::cos(yaw) * std::cos(pitch), std::sin(pitch),
                              std::sin(yaw) * std::cos(pitch)}, {0, 0, -1});
    }

    // Находим направление вправо и учитываем поворот камеры roll.
    Vec3 right() const {
        const float yaw = radians(yawDegrees), roll = radians(rollDegrees);
        const Vec3 horizontalRight{-std::sin(yaw), 0, std::cos(yaw)};
        const Vec3 baseUp = cross(horizontalRight, forward());
        return safeNormalize(horizontalRight * std::cos(roll) + baseUp * std::sin(roll), {1, 0, 0});
    }

    // Получаем направление вверх и матрицу вида камеры.
    Vec3 up() const { return safeNormalize(cross(right(), forward()), {0, 1, 0}); }
    Mat4 view() const { return lookAt(position, position + forward(), up()); }
};

// Направленный свет: направление лучей, RGB и интенсивность.
struct DirectionalLight {
    Vec3 direction{-0.75f, -0.70f, 0.42f};
    Vec3 color{1.0f, 0.97f, 0.92f};
    float intensity = 0.9f;
};

// Точечный свет: позиция, RGB и интенсивность.
struct PointLight {
    Vec3 position{-2.0f, 2.0f, 2.0f};
    Vec3 color{0.3f, 0.65f, 1.0f};
    float intensity = 12.0f;
};

// Прожектор: позиция, направление, RGB, сила и два полуугла конуса.
struct SpotLight {
    Vec3 position{2.0f, 3.0f, 1.0f};
    Vec3 direction{-2.0f, -3.0f, -1.0f};
    Vec3 color{1.0f, 0.65f, 0.3f};
    float intensity = 24.0f;
    float innerAngleDegrees = 18.0f;
    float outerAngleDegrees = 28.0f;
};

// Матрица модели и материал одного цилиндра.
struct Model {
    Mat4 transform = Mat4::identity();
    Material material;
    std::uint32_t textureIndex = 0;
    bool animatedSampling = false;
};

struct ShadowSettings {
    bool directionalEnabled = true;
    int spotlightIndex = 0; // -1 отключает тень прожектора.
    float orthoWidth = 14.0f;
    float depthBias = 0.001f;
};

// Общие параметры сцены и изменяемые списки точек и прожекторов.
struct Scene {
    std::array<Model, 2> models;
    Camera camera;
    Vec3 ambientColor{1.0f, 1.0f, 1.0f};
    float ambientIntensity = 0.32f;
    DirectionalLight directional;
    std::vector<PointLight> pointLights;
    std::vector<SpotLight> spotLights;
    ShadowSettings shadows;
    float timeSeconds = 0.0f;
    bool lightingEnabled = true;
    bool showLightMarkers = false;

    Scene() {
        models[0].transform(0, 3) = -1.22f;
        models[1].transform(0, 3) = 1.22f;
        models[1].textureIndex = 3;
        spotLights.push_back({{3.1f, 4.0f, 3.2f}, {-3.1f, -4.5f, -3.2f},
                              {1.0f, 0.83f, 0.68f}, 34.0f, 24.0f, 38.0f});
    }
};

} // namespace cg
