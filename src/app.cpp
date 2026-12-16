// Этап 0→1: реализация App. Этап 1 заменил отладочный треугольник на
// сценический рендер: куб «герой» симулируется Box3D, позиция тела читается
// b3Body_GetPosition → модельная матрица glm → рендер. Камера следует за
// героем, зум — колесом. Специфика среды: песочница без дисплея, прогон под
// Xvfb; если окно не создаётся, печатаем понятную ошибку (не молчим).

#include "app.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "gl_loader.h"

namespace unav {

namespace {

// Динамический куб-«герой»: полуразмер 0.5 м (1×1×1), спавн над землёй.
constexpr float kHeroHalf = 0.5f;
constexpr float kHeroSpawnY = 4.0f;
// Статический пол физики: тонкая плита 120×120 м (полуразмеры!), y=-0.5.
constexpr float kFloorHalfXZ = 60.0f;
constexpr float kFloorHalfY = 0.5f;

}  // namespace

App::App() = default;

App::~App() {
    shutdown();
}

bool App::init() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "unavoidable: SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    // OpenGL 3.3 core, double buffer, 24/8 — по плану этапа 1 этого хватит.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    window_ = SDL_CreateWindow(
        "unavoidable — stage 1", kWindowWidth, kWindowHeight,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (window_ == nullptr) {
        std::fprintf(stderr, "unavoidable: SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }

    gl_ = SDL_GL_CreateContext(window_);
    if (gl_ == nullptr) {
        std::fprintf(stderr, "unavoidable: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return false;
    }
    if (!SDL_GL_SetSwapInterval(1)) {
        // VSync — желателен, не обязателен (в Xvfb его может не быть).
        std::fprintf(stderr, "unavoidable: warning: VSync unavailable: %s\n", SDL_GetError());
    }

    if (!gl::load_all()) {
        std::fprintf(stderr, "unavoidable: OpenGL 3.3 function loading failed\n");
        return false;
    }
    const char* version = reinterpret_cast<const char*>(gl::GetString(GL_VERSION));
    std::printf("unavoidable: GL context: %s\n", version ? version : "?");

    int w = kWindowWidth, h = kWindowHeight;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (!scene_.init(static_cast<float>(w) / static_cast<float>(h))) {
        std::fprintf(stderr, "unavoidable: scene renderer init failed\n");
        return false;
    }

    // Физика: пол + герой. Рендер и физика разделены (план, раздел 4.2):
    // Box3D ничего не знает о графике, рендер — о хуллах.
    physics_.create_static_box(0.0f, -kFloorHalfY, 0.0f,
                               kFloorHalfXZ, kFloorHalfY, kFloorHalfXZ);
    hero_ = physics_.create_dynamic_cube(0.0f, kHeroSpawnY, 0.0f, kHeroHalf);

    return true;
}

void App::shutdown() {
    scene_.shutdown();
    if (gl_ != nullptr) {
        SDL_GL_DestroyContext(gl_);
        gl_ = nullptr;
    }
    if (window_ != nullptr) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    SDL_Quit();
}

void App::poll_events() {
    SDL_Event ev{};
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_EVENT_QUIT) {
            quit_ = true;
            continue;
        }
        if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
            scene_.resize(static_cast<std::size_t>(ev.window.data1),
                          static_cast<std::size_t>(ev.window.data2));
            continue;
        }
        // Esc — действие приложения (выход), не игры; обрабатываем до карты.
        if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) {
            quit_ = true;
            continue;
        }
        input_.handle_event(ev);
    }
}

void App::update(const InputState& in) {
    // Зум камеры: щелчки колеса, накопленные с прошлого update.
    if (in.wheel != 0) {
        scene_.camera().zoom(in.wheel);
    }

    // Герой: WASD двигает куб в плоскости XZ (мир изометрии). Скорость как
    // ходьба по GDD ~4.5 м/с; стамины ещё нет (этап 4). Управление —
    // direct velocity, до character mover'а Box3D.
    const float speed = 4.5f;
    glm::vec3 move(0.0f);
    if (in.held[static_cast<std::size_t>(Action::MoveForward)]) move.z -= 1.0f;
    if (in.held[static_cast<std::size_t>(Action::MoveBack)])    move.z += 1.0f;
    if (in.held[static_cast<std::size_t>(Action::MoveLeft)])    move.x -= 1.0f;
    if (in.held[static_cast<std::size_t>(Action::MoveRight)])   move.x += 1.0f;
    if (glm::length(move) > 0.0f) {
        move = glm::normalize(move) * speed;
    }

    b3Vec3 vel = b3Body_GetLinearVelocity(hero_);
    vel.x = move.x;
    vel.z = move.z;
    // Y не трогаем: гравитация и прыжки — этап 4.
    b3Body_SetLinearVelocity(hero_, vel);

    physics_.step(static_cast<float>(kFixedDt), kSubSteps);
    sim_time_ += kFixedDt;
    input_.end_frame();
}

void App::render(double alpha) {
    // Позиция героя из физики → модельная матрица. Box3D хранит позицию в
    // b3Pos (double); кватернион вращения для MVP-куба пока игнорируем —
    // куб симметричный, а после character mover'а вращать станет некому.
    const b3Pos pos = physics_.position(hero_);
    glm::mat4 model = glm::translate(glm::mat4(1.0f),
                                     glm::vec3(static_cast<float>(pos.x),
                                               static_cast<float>(pos.y),
                                               static_cast<float>(pos.z)));

    // Камера следует за героем (сглаживание — в update_follow).
    scene_.camera().update_follow(static_cast<float>(kFixedDt) * static_cast<float>(alpha),
                                  model[3]);

    scene_.draw(model);
    SDL_GL_SwapWindow(window_);
}

void App::loop() {
    // Fix Your Timestep: аккумулятор + капитуляция (max 5 шагов за кадр,
    // чтобы не попасть в spiral of death после долгого фриза).
    double accumulator = 0.0;
    std::uint64_t prev = SDL_GetPerformanceCounter();
    const double freq = static_cast<double>(SDL_GetPerformanceFrequency());

    while (!quit_) {
        poll_events();

        std::uint64_t now = SDL_GetPerformanceCounter();
        double frame_time = static_cast<double>(now - prev) / freq;
        prev = now;
        if (frame_time > 0.25) {
            frame_time = 0.25;
        }
        accumulator += frame_time;

        int steps = 0;
        while (accumulator >= kFixedDt && steps < 5) {
            update(input_.state());
            accumulator -= kFixedDt;
            ++steps;
        }

        // Сглаженный FPS в заголовке окна — отладочный инструмент этапа.
        stats_.frame++;
        const double inst_fps = frame_time > 0.0 ? 1.0 / frame_time : 0.0;
        stats_.fps = stats_.fps == 0.0 ? inst_fps : 0.95 * stats_.fps + 0.05 * inst_fps;
        if (stats_.frame % 60 == 0) {
            char title[96];
            std::snprintf(title, sizeof(title), "unavoidable — stage 1 | %.1f fps | zoom %.2f",
                          stats_.fps, scene_.camera().zoom_level());
            SDL_SetWindowTitle(window_, title);
        }

        render(accumulator / kFixedDt);
        SDL_Delay(1);  // не зажимаем CPU, когда VSync нет
    }
}

int App::run(int argc, char** argv) {
    // Разбор аргументов: --screenshot=<путь> — CI-режим верификации рендера.
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--screenshot=", 13) == 0) {
            screenshot_mode_ = true;
            screenshot_path_ = argv[i] + 13;
        }
    }

    if (!init()) {
        shutdown();
        return 1;
    }
    std::printf("unavoidable: stage 1 running (fixed dt=%.4f, substeps=%d)\n",
                kFixedDt, kSubSteps);

    if (screenshot_mode_) {
        // Прогрев: 60 фиксированных шагов — куб успевает упасть и улечься,
        // туман и изометрия выходят на устоявшийся кадр; снимаем бэкбуфер.
        for (int i = 0; i < 60; ++i) {
            poll_events();
            update(input_.state());
            render(0.0);
        }
        if (!save_screenshot(screenshot_path_.c_str())) {
            shutdown();
            return 1;
        }
        std::printf("unavoidable: screenshot saved: %s\n", screenshot_path_.c_str());
        shutdown();
        return 0;
    }

    loop();
    std::printf("unavoidable: exit, frames=%llu\n",
                static_cast<unsigned long long>(stats_.frame));
    return 0;
}

bool App::save_screenshot(const char* path) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (w <= 0 || h <= 0) {
        std::fprintf(stderr, "unavoidable: screenshot: bad window size %dx%d\n", w, h);
        return false;
    }

    // Читаем бэкбуфер: glReadPixels даёт RGBA снизу-вверх.
    std::vector<unsigned char> pixels(static_cast<std::size_t>(w) * h * 4);
    gl::PixelStorei(GL_PACK_ALIGNMENT, 1);
    gl::ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    // glReadPixels(GL_RGBA) кладёт байты в память как R,G,B,A. В SDL-нотации
    // это SDL_PIXELFORMAT_ABGR8888 (R в младшем байте), а НЕ RGBA8888
    // (там R в старшем байте, т.е. в памяти A,B,G,R — каналы перепутаются).
    SDL_Surface* surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
    if (surf == nullptr) {
        std::fprintf(stderr, "unavoidable: screenshot: SDL_CreateSurface: %s\n", SDL_GetError());
        return false;
    }

    // Перевернуть строки: OpenGL origin — левый НИЖНИЙ угол, SDL — верхний.
    // SDL3: пиксели поверхности — поле pixels (у CreateSurface оно writeable).
    const std::size_t row = static_cast<std::size_t>(w) * 4;
    unsigned char* dst = static_cast<unsigned char*>(surf->pixels);
    for (int y = 0; y < h; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * row,
                    pixels.data() + static_cast<std::size_t>(h - 1 - y) * row,
                    row);
    }

    // SDL3 core умеет только BMP; PNG живёт в SDL3_image (не тянем на этапе 0).
    std::string bmp_path = path;
    if (bmp_path.size() >= 4 && bmp_path.compare(bmp_path.size() - 4, 4, ".png") == 0) {
        bmp_path.replace(bmp_path.size() - 4, 4, ".bmp");
    }
    const bool ok = SDL_SaveBMP(surf, bmp_path.c_str());
    SDL_DestroySurface(surf);
    if (!ok) {
        std::fprintf(stderr, "unavoidable: screenshot: SDL_SaveBMP: %s\n", SDL_GetError());
    } else {
        std::printf("unavoidable: screenshot (bmp): %s\n", bmp_path.c_str());
    }
    return ok;
}

}  // namespace unav
