#pragma once
// Этап 0: отладочный рендер — зелёный треугольник в фоновом цвете.
// Цель: доказать, что контекст GL 3.3 core живой и шейдерный конвейер
// проходит (компиляция шейдеров, VAO/VBO, draw call).

#include <cstddef>

#include "gl_loader.h"

namespace unav {

class DebugRender {
public:
    bool init(std::size_t width, std::size_t height);
    void draw();
    void resize(std::size_t width, std::size_t height);

private:
    // Компилирует шейдер, печатает лог и возвращает 0 при ошибке.
    unsigned compile_shader(unsigned type, const char* src);

    unsigned program_ = 0;
    unsigned vao_ = 0;
    unsigned vbo_ = 0;
};

}  // namespace unav
