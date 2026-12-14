// Цилиндр с нормалями и текстурными координатами.
#pragma once

#include "math.hpp"
#include <cstdint>
#include <vector>

namespace cg {

// Вершина хранит позицию, нормаль и координаты в текстуре.
struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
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
    mesh.vertices.reserve(4 * segments + 4);
    mesh.indices.reserve(12 * segments);
    const float halfHeight = height * 0.5f;
    const auto vertex = [](Vec3 p, Vec3 normal, float u, float v) {
        return Vertex{{p.x, p.y, p.z}, {normal.x, normal.y, normal.z}, {u, v}};
    };

    // Разворачиваем боковую поверхность от заднего шва. Спереди U растёт вправо.
    for (std::uint32_t i = 0; i < segments; ++i) {
        const float fraction = static_cast<float>(i) / static_cast<float>(segments);
        const float angle = 2.0f * pi * fraction;
        const Vec3 normal{std::sin(angle), 0.0f, -std::cos(angle)};
        const float x = radius * normal.x, z = radius * normal.z;
        mesh.vertices.push_back(vertex({x, -halfHeight, z}, normal, 1.0f - fraction, 1.0f));
        mesh.vertices.push_back(vertex({x, +halfHeight, z}, normal, 1.0f - fraction, 0.0f));
    }
    // По обе стороны шва позиции и нормали совпадают, а U принимает 0 и 1.
    for (std::uint32_t cap = 0; cap < 2; ++cap) {
        Vertex seam = mesh.vertices[cap];
        seam.uv[0] = 0.0f;
        mesh.vertices.push_back(seam);
    }

    // Каждый участок боковой поверхности делим на два треугольника.
    for (std::uint32_t i = 0; i < segments; ++i) {
        const std::uint32_t next = i + 1;
        mesh.indices.insert(mesh.indices.end(), {
            2 * i, 2 * i + 1, 2 * next + 1,
            2 * i, 2 * next + 1, 2 * next,
        });
    }

    // Плоская развёртка крышек в плоскости XZ, с ориентацией по внешней стороне.
    for (std::uint32_t cap = 0; cap < 2; ++cap) {
        const float y = cap == 0 ? -halfHeight : halfHeight;
        const Vec3 normal{0.0f, cap == 0 ? -1.0f : 1.0f, 0.0f};
        const auto rim = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::uint32_t i = 0; i < segments; ++i) {
            const auto& side = mesh.vertices[2 * i + cap];
            const float u = 0.5f * (1.0f + side.normal[0]);
            const float v = 0.5f * (1.0f + normal.y * side.normal[2]);
            mesh.vertices.push_back(vertex({side.position[0], y, side.position[2]}, normal, u, v));
        }
        // Каждое основание закрываем веером треугольников.
        const auto center = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(vertex({0.0f, y, 0.0f}, normal, 0.5f, 0.5f));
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
