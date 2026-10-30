// Цилиндр с нормалями: 202 вершины, но 102 разные геометрические позиции.
#pragma once

#include "math.hpp"
#include <cstdint>
#include <vector>

namespace cg {

// Вершина хранит XYZ и нормаль для расчёта освещения.
struct Vertex {
    float position[3];
    float normal[3];
};

// Вершины и индексы треугольников.
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

// Параметры сетки: сегменты, радиус и высота; ось цилиндра — Y.
inline Mesh makeCylinder(std::uint32_t segments = 50, float radius = 1.0f,
                         float height = 2.0f) {
    if (segments < 3 || segments > 1000000 || !(radius > 0.0f) ||
        !(height > 0.0f) || !std::isfinite(radius) || !std::isfinite(height))
        throw std::invalid_argument("Invalid cylinder dimensions or segment count");

    Mesh mesh;
    mesh.vertices.reserve(4 * segments + 2);
    mesh.indices.reserve(12 * segments);
    const float halfHeight = height * 0.5f;
    const auto vertex = [](Vec3 p, Vec3 normal) {
        return Vertex{{p.x, p.y, p.z}, {normal.x, normal.y, normal.z}};
    };

    // Создаём боковые вершины; их нормали направлены от оси наружу.
    for (std::uint32_t i = 0; i < segments; ++i) {
        const float angle = 2.0f * pi * static_cast<float>(i) / static_cast<float>(segments);
        const float x = radius * std::cos(angle), z = radius * std::sin(angle);
        const Vec3 normal{x / radius, 0.0f, z / radius};
        mesh.vertices.push_back(vertex({x, -halfHeight, z}, normal));
        mesh.vertices.push_back(vertex({x, +halfHeight, z}, normal));
    }
    // Каждый участок боковой поверхности делим на два треугольника.
    for (std::uint32_t i = 0; i < segments; ++i) {
        const std::uint32_t next = (i + 1) % segments;
        mesh.indices.insert(mesh.indices.end(), {
            2 * i, 2 * i + 1, 2 * next + 1,
            2 * i, 2 * next + 1, 2 * next,
        });
    }

    // У крышек нормали вверх/вниз: дублируем обод, чтобы сохранить острый край.
    for (std::uint32_t cap = 0; cap < 2; ++cap) {
        const float y = cap == 0 ? -halfHeight : halfHeight;
        const Vec3 normal{0.0f, cap == 0 ? -1.0f : 1.0f, 0.0f};
        const auto rim = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::uint32_t i = 0; i < segments; ++i) {
            const auto& side = mesh.vertices[2 * i + cap];
            mesh.vertices.push_back(vertex({side.position[0], y, side.position[2]}, normal));
        }
        // Каждое основание закрываем веером треугольников.
        const auto center = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(vertex({0.0f, y, 0.0f}, normal));
        for (std::uint32_t i = 0; i < segments; ++i) {
            const std::uint32_t current = rim + i;
            const std::uint32_t next = rim + ((i + 1) % segments);
            if (cap == 0) mesh.indices.insert(mesh.indices.end(), {center, current, next});
            else mesh.indices.insert(mesh.indices.end(), {center, next, current});
        }
    }
    return mesh;
}

} // namespace cg
