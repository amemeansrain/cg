// Объявления функций приложения; их код находится в application.cpp.
// Lab implementation of the application interface from vulkan-starter-app.
#pragma once
#include "graphics_internal.hpp"

namespace application {
// Запуск, завершение, обновление настроек и запись кадра.
bool initialize();
void shutdown();
void update(double time);
void render(const graphics::internal::FrameData& fd);
}
