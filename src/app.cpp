// Этап 0→3: реализация App. Этап 3 — мир-сцена из зоны JSON: дома
// (процедурные стены + крыши, коллизия бокс-хуллами), пропы/лут из GLB,
// периметр по краю поляны, Diablo-скрытие ближних стен, когда игрок
// внутри дома. Мувмент — этап 2.2: WASD camera-relative, спринт Shift,
// присед LCtrl, прыжков нет. Специфика среды: песочница без дисплея,
// прогон под Xvfb; если окно не создаётся, печатаем понятную ошибку.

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

// Фолбэк спавна: зона не далась или точки «player» нет — центр поляны,
// y=4: падение «оживляет» физику и не пересекается с домами.
constexpr glm::vec3 kDefaultSpawn{0.0f, 4.0f, 0.0f};

}  // namespace

// assets/ от корня репозитория. Запускаемся из build/<preset>/unavoidable —
// корень на два уровня выше бинарника. Фолбэк: текущий каталог (запуск из
// корня, ./build/... не в PATH-манере) — исчерпаны оба, пропов не будет,
// сцена честно останется «куб на сетке» (сообщение напечатает MeshPool).
std::filesystem::path App::find_assets_root(const char* argv0) {
    namespace fs = std::filesystem;
    fs::path dir = fs::absolute(fs::path(argv0)).parent_path();
    while (dir.has_parent_path() && dir != dir.root_directory()) {
        if (fs::exists(dir / "assets" / "manifest.json")) {
            return dir / "assets";
        }
        dir = dir.parent_path();
    }
    return fs::current_path() / "assets";
}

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
        "unavoidable", kWindowWidth, kWindowHeight,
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

    // Зона этапа 3: мир-сцена из JSON. Грузим ДО сцены: рендеру нужны
    // габарит земли и список пропов. Нет файла/битый — выходим с ошибкой:
    // сцена без зоны больше не имеет смысла (пол и периметр строит зона).
    zone_ = Zone::load(assets_root_ / "zone_village.json");
    if (zone_ == nullptr) {
        std::fprintf(stderr, "unavoidable: zone load failed\n");
        return false;
    }

    int w = kWindowWidth, h = kWindowHeight;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (!scene_.init(static_cast<float>(w) / static_cast<float>(h), assets_root_,
                     zone_.get())) {
        std::fprintf(stderr, "unavoidable: scene renderer init failed\n");
        return false;
    }

    // Физика из зоны (общий путь с zone_test): пол + периметр + стены
    // домов. Рендер и физика разделены (план, раздел 4.2).
    build_zone_physics(*zone_, physics_);
    build_zone_blockers(*zone_, physics_, &App::prop_bounds_of, this);

    // Спавн игрока: точка из зоны (по имени, --spawn=), фолбэк — центр.
    glm::vec3 spawn = kDefaultSpawn;
    if (const ZoneSpawn* s = zone_->spawn(spawn_name_)) {
        spawn = s->pos;
    } else {
        std::fprintf(stderr, "unavoidable: warning: spawn '%s' not found, "
                             "using default\n", spawn_name_.c_str());
    }
    if (!player_.init(physics_, spawn)) {
        std::fprintf(stderr, "unavoidable: player body creation failed\n");
        return false;
    }

    return true;
}

const PropCollider* App::prop_bounds_of(void* ctx, const std::string& prefab) {
    // Габариты префаба через уже загруженную модель (MeshPool кэширует;
    // здесь GL-контекст жив, поэтому грузим «в полную силу»).
    App* app = static_cast<App*>(ctx);
    const GlbModel* model =
        app->scene_.mesh_pool().load_prefab(app->assets_root_, prefab);
    if (model == nullptr) {
        return nullptr;
    }
    static PropCollider col;   // один вызов за префаб за запуск — ок для
    // возврата const-указателя; данные копируются в build_zone_blockers
    // сразу, до следующего вызова.
    col.bounds_min = model->bounds_min;
    col.bounds_max = model->bounds_max;
    return &col;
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

void App::update(const InputState& in, float dt) {
    // Зум камеры: щелчки колеса, накопленные с прошлого update.
    if (in.wheel != 0) {
        scene_.camera().zoom(in.wheel);
    }

    // Игрок: ввод → скорость (direct velocity). Базис камеры передаём
    // явно — WASD интерпретируется относительно взгляда (этап 2.2).
    player_.fixed_update(in, physics_,
                         scene_.camera().forward_xz(),
                         scene_.camera().right_xz(), dt);

    physics_.step(dt, kSubSteps);

    // Камера следует за героем В FIXED-ШАГЕ, не в render: сглаживание —
    // часть симуляции (Fix Your Timestep), иначе скорость камеры плывёт
    // с fps (render-альфа в цикле) и в скриншот-прогреве с alpha=0 камера
    // не сходилась вовсе (поймано пиксель-чеком этапа 3: герой внутри
    // хижины рисовался у верхней кромки — камера осталась в (0,0,0)).
    scene_.camera().update_follow(dt, player_.render_position());

    // Diablo-скрытие по ПЕРЕКРЫТИЮ (ревью 3.1): стена между камерой и
    // героем перекрывает героя → рендер рисует стаб (0.5 м) вместо
    // стены, крыша скрыта. Луч герой→глаз текущего шага (камера только
    // что обновлена). Физика скрытия не видит: стены на месте.
    // --no-hide: сброс (A/B-верификация скриншотами).
    if (!no_hide_) {
        zone_->update_occlusion(player_.render_position(),
                                scene_.camera().eye());
    } else {
        zone_->clear_occlusion();
    }

    input_.end_frame();
}

void App::render() {
    // Позиция игрока из физики → модельная матрица (масштаб — габариты
    // капсулы, а не единичный куб: силуэт 0.7×1.7×0.7 м). Вращения нет —
    // motion-локи держат капсулу вертикально.
    const glm::vec3 pos = player_.render_position();
    const glm::vec3 half = player_.render_half_extents();
    glm::mat4 model = glm::translate(glm::mat4(1.0f), pos);
    model = glm::scale(model, half * 2.0f);

    scene_.draw(model, zone_.get());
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
            update(input_.state(), static_cast<float>(kFixedDt));
            accumulator -= kFixedDt;
            ++steps;
        }

        // Сглаженный FPS в заголовке окна — отладочный инструмент этапа.
        stats_.frame++;
        const double inst_fps = frame_time > 0.0 ? 1.0 / frame_time : 0.0;
        stats_.fps = stats_.fps == 0.0 ? inst_fps : 0.95 * stats_.fps + 0.05 * inst_fps;
        if (stats_.frame % 60 == 0) {
            char title[96];
            std::snprintf(title, sizeof(title),
                          "unavoidable — stage 3 | %.1f fps | zoom %.2f%s%s",
                          stats_.fps, scene_.camera().zoom_level(),
                          player_.crouching() ? " | crouch" : "",
                          player_.grounded() ? " | ground" : "");
            SDL_SetWindowTitle(window_, title);
        }

        render();
        SDL_Delay(1);  // не зажимаем CPU, когда VSync нет
    }
}

int App::run(int argc, char** argv) {
    // Разбор аргументов: --screenshot=<путь> — CI-режим верификации рендера;
    // --spawn=<имя> — точка спавна из зоны (для скриншотов «внутри дома»);
    // --no-hide — отключить Diablo-скрытие стен (A/B-верификация: разница
    // кадров «внутри» с/без флага = вклад скрытия, ничего больше).
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--screenshot=", 13) == 0) {
            screenshot_mode_ = true;
            screenshot_path_ = argv[i] + 13;
        } else if (std::strncmp(argv[i], "--spawn=", 8) == 0) {
            spawn_name_ = argv[i] + 8;
        } else if (std::strncmp(argv[i], "--no-hide", 9) == 0) {
            no_hide_ = true;
        }
    }
    assets_root_ = find_assets_root(argc > 0 ? argv[0] : "");

    if (!init()) {
        shutdown();
        return 1;
    }
    std::printf("unavoidable: stage 3 running (fixed dt=%.4f, substeps=%d)\n",
                kFixedDt, kSubSteps);

    if (screenshot_mode_) {
        // Прогрев: 60 фиксированных шагов — куб успевает упасть и улечься,
        // туман и изометрия выходят на устоявшийся кадр; снимаем бэкбуфер.
        for (int i = 0; i < 60; ++i) {
            poll_events();
            update(input_.state(), static_cast<float>(kFixedDt));
            render();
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
