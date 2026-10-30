#version 450
// Вершинный шейдер: преобразуем координаты и вычисляем цвет.

// Из vertex buffer приходят XYZ и RGB.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inColor;

// Every cylinder binds its own VkDescriptorSet at set=0 before drawing.
// Из UBO текущего цилиндра читаем матрицу MVP и цветовой множитель.
layout(set = 0, binding = 0) uniform ObjectData {
    mat4 mvp;
    vec4 tint;
} object;

layout(location = 0) out vec3 color;

void main() {
    // Получаем координаты отсечения; деление на w позже выполнит GPU.
    gl_Position = object.mvp * vec4(inPosition, 1.0);
    // Доп. 5: перемножаем RGB вершины и выбранный RGB объекта.
    color = inColor * object.tint.rgb;
}
