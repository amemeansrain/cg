#version 450
// Фрагментный шейдер: цвет уже интерполирован между вершинами.

layout(location = 0) in vec3 color;
layout(location = 0) out vec4 outColor;

void main() {
    // Записываем цвет и непрозрачность 1; здесь можно задать постоянный RGB.
    outColor = vec4(color, 1.0);
}
