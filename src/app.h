#pragma once
// Этап 0→1: окно SDL3 + контекст OpenGL 3.3 core + игровой цикл с фиксированным
// шагом (Fix Your Timestep) + владение физическим миром Box3D.
// Этап 1 добавил: сценический рендер (изометрическая камера, lit-шейдер,
// туман) и связку «физика → модельная матрица → рендер» на живом кубе.

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>

#include <glm/glm.hpp>

#include "input.h"
#include "physics_world.h"
#include "scene_render.h"

namespace unav {

struct FrameStats {
    std::uint64_t frame = 0;
    double fps = 0.0;  // сглаженный FPS для отладочного заголовка окна
};

class App {
public:
    static constexpr int kWindowWidth = 1600;
    static constexpr int kWindowHeight = 900;
    static constexpr double kFixedDt = 1.0 / 60.0;   // фиксированный шаг физики (Box3D docs)
    static constexpr int kSubSteps = 4;             // рекомендованное число подшагов

    App();
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Полный жизненный цикл: init → run → shutdown. Возвращает код выхода.
    // argv: --screenshot=<путь> — сохранить кадр в PNG и выйти (CI-проверка
    // рендера без дисплея человека; работает под Xvfb).
    int run(int argc, char** argv);

private:
    bool init();
    void shutdown();
    void poll_events();
    void update(const InputState& input);       // фиксированный шаг, 60 Гц
    void render(double alpha);                  // каждый кадр
    void loop();
    bool save_screenshot(const char* path);     // SDL_Surface → BMP

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ = nullptr;
    bool quit_ = false;
    bool screenshot_mode_ = false;   // --screenshot: один кадр и выход
    std::string screenshot_path_;

    Input input_;
    PhysicsWorld physics_;
    SceneRender scene_;
    FrameStats stats_;

    // Контрольная сценка этапа 1: динамический куб (герой) + статический пол.
    b3BodyId hero_ = {};
    double sim_time_ = 0.0;   // время симуляции для интерполяции рендера
};

}  // namespace unav
