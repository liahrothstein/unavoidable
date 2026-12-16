// unavoidable — точка входа. Этап 0: окно + цикл + Box3D-мир.
// Выход: 0 — нормальный выход (Esc/закрытие окна), 1 — ошибка инициализации.
//
// SDL_main.h обязателен на Windows (SDL переопределяет main → SDL_main и
// даёт WinMain, который зовёт нашу main с разобранным argv); на Linux
// включение безвредно (main остаётся main).

#include <SDL3/SDL_main.h>

#include "app.h"

int main(int argc, char** argv) {
    unav::App app;
    return app.run(argc, argv);
}
