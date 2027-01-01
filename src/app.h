#pragma once
// Этап 0→7.2: окно SDL3 + контекст OpenGL 3.3 core + игровой цикл с фиксированным
// шагом (Fix Your Timestep) + владение физическим миром Box3D.
// Этап 1 — сценический рендер (изометрия, lit-шейдер, туман); этап 2.2 —
// персонаж (капсула, camera-relative WASD/спринт/присед); этап 3 — мир-сцена
// из JSON (дома с Diablo-скрытием, пропы, периметр); этап 4 — стамина;
// этап 5 — боёвка (прицел курсором, манекены); этап 6 — враги (ФСМ,
// урон игроку, кости-дроп); этап 7 — лут (E, сид) и grid-инвентарь (I);
// этап 7.2 — инвентарь 2D-иконками лута + ХП над врагом при наведении;
// этап 7.3 — правки по фидбеку: клик в инвентаре НЕ бьёт и не тратит
// стамину, ХП-бар врага в стиле HUD героя, череп-дроп ~30 см на полу.
// этап 7.4 — тосты подбора: обыск точки/подбор кости толкает предмет в
// ленту уведомлений (правый верхний угол, затухание; --toast-demo — CI).
// этап 7.5 — модель героя (hero_body): поворот к прицелу (видно, куда
// смотрит), bob походки, присед-сплющивание; без ассета — бокс-силуэт;
// этап 7.7 — модель юзера hero_body.glb (модель-агностичный лоадер посчитал
// нормали), скелеты стоят НА ПОЛУ, ховер и прицел — по ВСЕМУ ТЕЛУ врага:
// наведение на торс/голову поворачивает героя и ведёт удары в цель.
// этап 7.8 — дебаффы смертей (GDD v2.0 §4.2): каждая смерть режет
// максимум HP/стамины/реген; недоступный хвост шкал HUD подсвечен
// отдельным цветом (запрос юзера: «та часть баров, которая недоступна,
// подсвечивается другим цветом»).
//
// 7.1 (merge): склейка потерянных веток. Дельта этапа 7 приехала из новой
// песочницы БЕЗ кода этапов 4–6 юзера: app.cpp заменился на версию, которая
// звала player_.fixed_update уже не существующей сигнатурой (без aim_dir) —
// сборка падала, юзер гонял СТАРЫЙ бинарник, «I не работает» — оттуда.
// Этот app.h/app.cpp — честная склейка ОБОИХ веток: бой/враги/стамина (4–6)
// + лут/инвентарь (7) в одном цикле. CMakeLists собирает combat/enemy/
// debug_render обратно; inventory_test из потерянной сессии НЕ собирается
// (API не совпадает с текущим inventory.h) — файл оставлен, см. devlog.

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <glm/glm.hpp>

#include "combat.h"      // CombatDummy, StrikeEvent (этап 5)
#include "debuffs.h"     // PlayerDebuffs: дебаффы смертей (этап 7.8)
#include "enemy.h"       // Enemy, EnemyProfile (этап 6)
#include "input.h"
#include "inventory.h"
#include "loot.h"
#include "physics_world.h"
#include "player.h"
#include "scene_render.h"
#include "toast.h"     // этап 7.4: лента тостов подбора (pickup_feed_)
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
    static constexpr double kFixedDt = 1.0 / 60.0;   // фиксированный шаг физики
    static constexpr int kSubSteps = 4;              // рекомендованное число подшагов

    App();
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Полный жизненный цикл: init → run → shutdown. Возвращает код выхода.
    // argv: --screenshot=<путь> — сохранить кадр и выйти (CI, Xvfb);
    // --spawn=<имя> — точка спавна из зоны (default "player");
    // --seed=<число> — сид лута (default 20261231);
    // --inv-open — инвентарь с первого кадра (скриншот-верификация);
    // --no-hide — выключить Diablo-скрытие стен (A/B-верификация);
    // --kill-dummies / --kill-enemies — добить всех перед снимком
    // (CI-кадры «после смерти»: манекены исчезли, кости лежат);
    // --mouse-x=<px> / --mouse-y=<px> (этап 7.2) — курсор для CI-снимка:
    // ховер ХП над врагом и оверлей инвентаря рисуются с этим курсором;
    // --inv-demo — контрольный набор предметов в инвентарь (снимок иконок);
    // --ci-lmb (этап 7.3) — синтетический клик ЛКМ на 30-м шаге прогрева
    // (скриншот-режим): печатает стамину после клика — с --inv-open она
    // НЕ должна упасть (панель ест клик), без панели — падает на цену удара;
    // --toast-demo (этап 7.4) — контрольные тосты подбора с первого кадра
    // (CI-снимок плашек без честного обыска, как --inv-demo для иконок).
    int run(int argc, char** argv);

private:
    bool init();
    void shutdown();
    void poll_events();
    void update(const InputState& input, float dt);   // фиксированный шаг, 60 Гц
    void render();                                    // каждый кадр
    void loop();
    bool save_screenshot(const char* path);     // SDL_Surface → BMP

    // Этап 5: курсор → мировая точка на полу (прицел ударов).
    bool mouse_world_point(const InputState& in, glm::vec3* out);

    // Этап 7.7: ховер по ВСЕМУ ТЕЛУ скелета (враги, потом манекены —
    // порядок общий с сетом скелетов рендера; ноги НА ПОЛУ, рост — по
    // модели/капсуле). Один путь для прицела (update: курсор на враге →
    // прицел В НЕГО, не в пол за ним) и для ХП-полоски (render).
    // out_feet — точка ног наведённого (куда целиться/смотреть);
    // возвращает индекс в общем порядке или -1. Учитывает forced_mouse_
    // (--mouse-x/y CI) и печатает дамп экраных стоек при
    // dump_skeleton_screen_ (двухпрогонная CI-схема как в 7.2).
    int hover_body_pick(const InputState& in, glm::vec3* out_feet);

    // Этап 5→6: событие удара игрока → манекены И враги (урон+отброс).
    void apply_strike(const StrikeEvent& strike);

    // Этап 6: шаг всех врагов; урон игроку, смерть → респавн.
    void update_enemies(float dt);

    // Этап 6: HP героя упал в ноль → дебафф смерти + возврат на спавн
    // (труп с лутом — пост-MVP по GDD, сейчас честный рестарт позиции).
    // Этап 7.8: смерть ≠ бесплатный ресет — счётчик смертей растёт,
    // капы vitals режутся (debuffs_.on_death + apply_debuffs).
    void respawn_player();

    // Этап 7.8: применить текущие дебаффы к vitals героя — зажать HP
    // по эффективному капу, пересчитать эффективный максимум/реген
    // стамины в Player (set_vitals). Вызывается после смерти и из
    // --ci-deaths (CI-снимок баров с дебаффом без честной гибели).
    void apply_debuffs();

    // Этап 7: E — обыск ближайшей точки лута ИЛИ подбор ближайшей
    // кости-дропа (обе вещи в kInteractRadius, приоритет — кость).
    void try_search_loot();

    // Этап 7: ввод открытого инвентаря (ЛКМ/ПКМ по ячейкам).
    void handle_inventory_input(const InputState& in);

    // Этап 7.2: --inv-demo — контрольный набор предметов в инвентарь
    // (CI-снимок иконок: все 11 типов + стаки разной полноты, факел в руке).
    void fill_demo_inventory();

    // Этап 7.3: синтетический клик ЛКМ по ЦЕНТРУ ячейки (0,0) для CI
    // (--ci-lmb): событие мыши с координатами через Input::handle_event —
    // клик проходит тем же путём, что живой (инвентарь/бой видят его).
    void synthetic_lmb_click();

    // assets/ от корня репозитория: сине́м из build/<preset>/, поднимаемся
    // до каталога с CMakeLists.txt.
    static std::filesystem::path find_assets_root(const char* argv0);

    // Коллбэк для build_zone_blockers: габариты префаба через MeshPool.
    static const PropCollider* prop_bounds_of(void* ctx, const std::string& prefab);

    // Этап 7: сид по умолчанию; радиус обыска (капсула 0.35 + рука).
    static constexpr std::uint64_t kDefaultRunSeed = 20261231ull;
    static constexpr float kInteractRadius = 1.8f;

    // Этап 5: два манекена у спавна (R — хилка; врагов R не чинит).
    static constexpr int kDummyCount = 2;
    // Этап 6: патруль в деревне — 2 мечника, тяжёлый, лучник (GDD §5.3).
    static constexpr int kEnemyCount = 4;
    // Этап 6: HP героя (бинт из инвентаря лечит +35, этап 7.1).
    // Этап 7.8: kPlayerMaxHp — НОМИНАЛ; эффективный кап = номинал ×
    // множитель дебаффов (hp_max_eff()); лечение капится по нему.
    static constexpr float kPlayerMaxHp = 100.0f;
    static constexpr float kBandageHeal = 35.0f;

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ = nullptr;
    bool quit_ = false;
    bool screenshot_mode_ = false;   // --screenshot: один кадр и выход
    std::string screenshot_path_;
    std::string spawn_name_ = "player";   // --spawn=<имя> из zone.spawns
    bool no_hide_ = false;                // --no-hide: A/B-верификация скрытия
    bool kill_dummies_ = false;           // --kill-dummies (CI-снимок)
    bool kill_enemies_ = false;           // --kill-enemies (CI-кадр дропа)
    std::filesystem::path assets_root_;   // запоминаем для init() сцены

    glm::vec3 player_spawn_{0.0f, 4.0f, 0.0f};   // респавн при смерти (этап 6)

    Input input_;
    PhysicsWorld physics_;
    SceneRender scene_;
    Player player_;
    FrameStats stats_;
    std::unique_ptr<Zone> zone_;   // мир-сцена этапа 3 (null, если зоны нет)

    // ── Этап 5: манекены ──
    CombatDummy dummies_[kDummyCount];
    const GlbModel* dummy_model_ = nullptr;   // enemy_skel_melee для манекенов

    // ── Этап 6: враги ──
    Enemy enemies_[kEnemyCount];
    const GlbModel* enemy_models_[kEnemyCount] = {};
    glm::vec3 enemy_prev_[kEnemyCount] = {};  // yaw по движению (face_to —
                                              // рендеру задаёт App)
    float player_hp_ = kPlayerMaxHp;

    // ── Этап 7.8: дебаффы смертей (GDD v2.0 §4.2/§4.4) ──
    PlayerDebuffs debuffs_;

    // Эффективный максимум HP прогона: номинал × множитель дебаффов.
    float hp_max_eff() const {
        return kPlayerMaxHp * debuffs_.hp_max_mul();
    }

    // ── Этап 7.5: модель героя ──
    const GlbModel* hero_model_ = nullptr;   // hero_body.glb (нет файла —
                                              // бокс-силуэт, как в 1–7.4)

    // ── Этап 7: лут и инвентарь ──
    LootRun loot_run_;        // состояние точек лута прогона (роллы/обыски)
    Inventory inventory_;     // сетка 6×5 + 2 руки + сумка
    bool inv_open_ = false;   // I — панель инвентаря поверх сцены
    ItemStack cursor_stack_;  // ЛКМ «взять/положить»: стак в руке мыши
    std::uint64_t run_seed_ = kDefaultRunSeed;  // сид прохождения (--seed=)
    bool start_inv_open_ = false;   // --inv-open (скриншот-верификация оверлея)
    PickupFeed pickup_feed_;  // этап 7.4: тосты подбора (push в try_search_loot)

    // Этап 7.2: --mouse-x/--mouse-y — «курсор» CI-снимка (ховер ХП над
    // врагом, позиция стака в оверлее). Плюс дамп экранных позиций скелетов
    // перед сохранением снимка: куда наводить курсор следующим прогоном.
    bool forced_mouse_ = false;
    float forced_mouse_x_ = 0.0f;
    float forced_mouse_y_ = 0.0f;
    bool dump_skeleton_screen_ = false;
    bool inv_demo_ = false;   // --inv-demo (CI-снимок иконок инвентаря)
    bool ci_lmb_ = false;     // --ci-lmb (этап 7.3): тест стамины при клике в инвентаре
    bool toast_demo_ = false;   // --toast-demo (этап 7.4): контрольные тосты подбора
    int ci_deaths_ = 0;       // --ci-deaths=N (этап 7.8): N «смертей» с
                              // первого кадра — CI-снимок баров с хвостом
                              // недоступного (см. check_debuff_bars.py);
                              // живой игре не нужен, умирают честно.
};

}  // namespace unav
