#version 450
// Вершинный шейдер: готовим мировые координаты и нормаль для освещения.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;

// Общие параметры сцены находятся в set=0.
layout(set = 0, binding = 0, std140) uniform SceneData {
    mat4 viewProjection;
    vec4 cameraPosition;
    vec4 ambient;
    vec4 directionalDirection;
    vec4 directionalColorIntensity;
    uvec4 lightCounts;
} scene;
// Матрица модели и материал находятся в set=1.
layout(set = 1, binding = 0, std140) uniform ModelData {
    mat4 model;
    vec4 specularShininess;
} object;

layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
layout(location = 2) out vec2 uv;

void main() {
    // Переводим точку в мир, затем применяем матрицы камеры и проекции.
    vec4 world = object.model * vec4(inPosition, 1.0);
    gl_Position = scene.viewProjection * world;
    worldPosition = world.xyz;
    // Обратная транспонированная матрица правильно преобразует нормаль при растяжении.
    worldNormal = transpose(inverse(mat3(object.model))) * inNormal;
    uv = inUv;
}
