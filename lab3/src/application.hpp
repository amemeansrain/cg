// Объявления функций приложения; их код находится в application.cpp.
#pragma once
#include "graphics_internal.hpp"

namespace application {
// Запуск, завершение, обновление настроек и запись кадра.
bool initialize();
void shutdown();
void update();
void render(const graphics::internal::FrameData& fd);
}
