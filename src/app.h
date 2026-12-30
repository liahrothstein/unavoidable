#pragma once
// Этап 0→3: окно SDL3 + контекст OpenGL 3.3 core + игровой цикл с фиксированным
// шагом (Fix Your Timestep) + владение физическим миром Box3D.
// Этап 1 добавил сценический рендер (изометрическая камера, lit-шейдер,
// туман); этап 2.2 — управляемого персонажа (капсула, camera-relative
// WASD/спринт/присед, без прыжков); этап 3 — мир-сцену из зоны JSON
// (дома с Diablo-скрытием стен, пропы, периметр по краю поляны).

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <glm/glm.hpp>

#include "combat.h"
#include "enemy.h"
#include "input.h"
#include "physics_world.h"
#include "player.h"
#include "scene_render.h"
#include "zone.h"
#include "zone_build.h"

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
    // argv: --screenshot=<путь> — сохранить кадр и выйти (CI-проверка
    // рендера без дисплея человека; работает под Xvfb);
    // --spawn=<имя> — старт у точки спавна с этим именем из зоны
    // (для скриншотов «внутри дома» и отладки; default "player").
    int run(int argc, char** argv);

private:
    bool init();
    void shutdown();
    void poll_events();
    void update(const InputState& input, float dt);   // фиксированный шаг, 60 Гц
    void render();                                   // каждый кадр
    void loop();
    bool save_screenshot(const char* path);     // SDL_Surface → BMP
    // assets/ от корня репозитория: сине́м из build/<preset>/, поднимаемся
    // до каталога с CMakeLists.txt (два уровня в наших пресетах).
    static std::filesystem::path find_assets_root(const char* argv0);

    // Коллбэк для build_zone_blockers: габариты префаба через MeshPool
    // (GL-контекст уже создан). ctx — this App.
    static const PropCollider* prop_bounds_of(void* ctx, const std::string& prefab);

    // Этап 5: прицел — экран (мышь) → мировая точка на полу (у=0).
    // Ортокамера: NDC-луч мыши пересекает плоскость пола, мировая
    // точка = origin + t*dir. Возвращает false, если луч в небо
    // (практически невозможен при орто-ракурсе, но честность превыше).
    // НЕ const: camera() отдаёт неконстную ссылку (юниформ-кэш рендера).
    bool mouse_world_point(const InputState& in, glm::vec3* out);

    // Этап 5: применить событие удара к манекеням (урон + отброс).
    void apply_strike_to_dummies(const StrikeEvent& strike);
    // Этап 6: то же для врагов (урон/смерть → дроп кости).
    void apply_strike_to_enemies(const StrikeEvent& strike);
    // Этап 6: подбор кости (E рядом с дропом) — в update().
    void try_pickup_bones(const InputState& in);
    // Скорость игрока (слух бега врагов, GDD §2.4).
    glm::vec3 player_velocity() const;

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ = nullptr;
    bool quit_ = false;
    bool screenshot_mode_ = false;   // --screenshot: один кадр и выход
    std::string screenshot_path_;
    std::string spawn_name_ = "player";   // --spawn=<имя> из zone.spawns
    bool no_hide_ = false;                // --no-hide: A/B-верификация скрытия
    // --kill-dummies (CI 5.2): до снимка добить обоих манекенов
    // синтетическими ударами — кадр должен быть БЕЗ скелетов/полосок.
    bool kill_dummies_ = false;
    // --kill-enemies (CI 6): убить ближайшего к спавну врага — кадр
    // с черепом-дропом на полу (проверка масштаба кости ~30 см).
    bool kill_enemies_ = false;
    std::filesystem::path assets_root_;   // запоминаем для init() сцены

    Input input_;
    PhysicsWorld physics_;
    SceneRender scene_;
    Player player_;
    FrameStats stats_;
    std::unique_ptr<Zone> zone_;   // мир-сцена этапа 3 (null, если зоны нет)

    // Этап 5: тренировочные манекены (два, по бокам от центра поляны —
    // бей лёгким/тяжёлым и смотри урон/отброс; хилка для повторных
    // забегов — R, в update). 5.1: рендер — GLB-скелеты (не боксы).
    static constexpr int kDummyCount = 2;
    CombatDummy dummies_[kDummyCount];
    const GlbModel* skel_model_ = nullptr;   // enemy_skel_melee (MeshPool)

    // Этап 6 (GDD §5.3/§12): патрули врагов — 3 мечника + 1 тяжёлый +
    // 1 лучник в угодьях, ФСМ патруль→агр→атака→возврат; смерть =
    // деспаун + кость-дроп (валюта бартера). Модели — GLB из MeshPool.
    static constexpr int kEnemyCount = 5;
    Enemy enemies_[kEnemyCount];
    const GlbModel* enemy_models_[3] = {};   // [melee, heavy, ranged]
    const GlbModel* bone_model_ = nullptr;   // skull01 — дроп-кость
    int bones_collected_ = 0;   // счётчик подбора (бартер — этап 8)
    // HP игрока (GDD §5: урон врагов; смерть героя = труп с лутом —
    // этап 9 «смерть, дебаффы», пока — урон в лог + HUD-полоска).
    static constexpr float kPlayerMaxHp = 100.0f;
    float player_hp_ = kPlayerMaxHp;
};

}  // namespace unav
