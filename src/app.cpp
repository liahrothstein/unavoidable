// Этап 0→7.1: реализация App. Склейка веток юзера (этапы 4–6: стамина,
// боёвка прицелом, манекены, враги с ФСМ и костями) с песочницей этапа 7
// (точки лута по сиду + grid-инвентарь). Причина склейки — см. app.h.
//
// Порядок фиксированного шага (важно для честности физики):
//   aim (курсор→пол) → Player::fixed_update (пишет скорость, страйк) →
//   apply_strike (урон/отброс манекенам и врагам) → враги fixed_update →
//   PhysicsWorld::step → камера/скрытие.
// Этап 7 поверх: E — обыск/подбор, I — инвентарь (ЛКМ/ПКМ по ячейкам).
// Этап 7.5: модель героя (hero_body) — сет на кадр в рендер до draw().
// Специфика среды: песочница без дисплея, прогон под Xvfb; если окно не
// создаётся, печатаем понятную ошибку.

#include "app.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "gl_loader.h"
#include "items.h"

namespace unav {

namespace {

// Фолбэк спавна: зона не далась или точки «player» нет — центр поляны,
// y=4: падение «оживляет» физику и не пересекается с домами.
constexpr glm::vec3 kDefaultSpawn{0.0f, 4.0f, 0.0f};

// Этап 7.5: рост модели героя (tools/make_hero_glb.py) — совпадает с
// капсулой стоя (2*(0.50+0.35)); присед-сплющивание = рост/рост-модели.
constexpr float kHeroBodyHeight = 1.70f;

// Этап 7.7: рост СТОЙКИ скелета для ховера по телу: по фактическим
// bounds модели (модели врагов ~1.98 м), нет ассета — капсула 1.7.
float model_height(const GlbModel* model) {
    if (model != nullptr && !model->parts.empty()) {
        const float h = model->bounds_max.y - model->bounds_min.y;
        if (h > 1e-4f) {
            return h;
        }
    }
    return 1.70f;
}

// Индекс действия в массивах InputState (короче, чем каст в каждом месте).
constexpr std::size_t act(Action a) {
    return static_cast<std::size_t>(a);
}

// Этап 6: расстановка врагов в деревне. Профили — enemy.h (GDD §5.3:
// «патрули скелетов трёх типов»). Маршруты — пинг-понг из 2–3 точек
// (враги юзера ходят A↔B, ревью: «патруль = туда и обратно»).
struct EnemySpawn {
    const EnemyProfile* profile;
    const char* zone_spawn;      // точка из zone_village.json, если есть
    glm::vec3 fallback;          // иначе — сюда
    glm::vec3 patrol[3];          // маршрут (пинг-понг)
    int patrol_len;
};
// Порядок: мечник у кладбища, мечник у ручья, тяжёлый у руин, лучник
// на опушке. Координаты — от спавна «player» (0,0): ручьём/поляна из
// zone_village.json, ничего поверх домов и точек лута.
constexpr EnemySpawn kEnemySpawns[4] = {
    {&kEnemyMelee, "skeleton_melee", {-12.0f, 0.0f, -10.0f},
     {{-12.0f, 0.0f, -10.0f}, {-4.0f, 0.0f, -7.0f}, {-10.0f, 0.0f, -2.0f}}, 3},
    {&kEnemyMelee, nullptr, {6.0f, 0.0f, -14.0f},
     {{6.0f, 0.0f, -14.0f}, {13.0f, 0.0f, -12.0f}}, 2},
    {&kEnemyHeavy, nullptr, {-16.0f, 0.0f, 7.0f},
     {{-16.0f, 0.0f, 7.0f}, {-9.0f, 0.0f, 5.0f}, {-14.0f, 0.0f, 1.0f}}, 3},
    {&kEnemyRanged, "skeleton_ranged", {14.0f, 0.0f, 8.0f},
     {{14.0f, 0.0f, 8.0f}, {18.0f, 0.0f, 2.0f}}, 2},
};

}  // namespace

// assets/ от корня репозитория. Запускаемся из build/<preset>/unavoidable —
// корень на два уровня выше бинарника. Фолбэк: текущий каталог.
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

    // Зона этапа 3: мир-сцена из JSON. Нет файла/битый — выходим с ошибкой.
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
    player_spawn_ = spawn;
    if (!player_.init(physics_, spawn)) {
        std::fprintf(stderr, "unavoidable: player body creation failed\n");
        return false;
    }

    // Этап 7.5→7.7: модель героя (hero_body). С этапа 7.7 в проекте лежит
    // РЕАЛЬНАЯ модель юзера (assets/models/hero_body.glb: 45k вершин,
    // текстура embedded PNG, БЕЗ NORMAL — лоадер посчитал сглаженные;
    // origin в центре, рост ~1.98 м, лицом +Z — подгон под капсулу 7.6).
    // Нет файла — бокс-силуэт этапов 1–7.4 (не ошибка: сборка без
    // ассетов обязана работать, как у врагов/манекенов).
    hero_model_ = scene_.mesh_pool().load_prefab(assets_root_, "hero_body");
    if (hero_model_ == nullptr) {
        std::fprintf(stderr,
                     "unavoidable: warning: hero_body.glb missing — hero "
                     "renders as box\n");
    }

    // Манекены (этап 5): скелеты-тренировки по бокам от спавна; R — хилка.
    {
        const glm::vec3 right = scene_.camera().right_xz();
        const bool okA = dummies_[0].init(physics_, spawn + right * 2.5f + glm::vec3(0.0f, 4.0f, 0.0f));
        const bool okB = dummies_[1].init(physics_, spawn - right * 2.5f + glm::vec3(0.0f, 4.0f, 0.0f));
        if (!okA || !okB) {
            std::fprintf(stderr, "unavoidable: dummy creation failed\n");
            return false;
        }
        dummy_model_ = scene_.mesh_pool().load_prefab(assets_root_, "enemy_skel_melee");
        if (dummy_model_ == nullptr) {
            std::fprintf(stderr,
                         "unavoidable: warning: enemy_skel_melee.glb missing — "
                         "skeletons will not render (bodies remain)\n");
        }
    }

    // Враги (этап 6): спавн из kEnemySpawns (точка зоны — если есть в JSON,
    // фолбэк — своя); маршрут — пинг-понг. Модель — по профилю.
    for (int i = 0; i < kEnemyCount; ++i) {
        const EnemySpawn& es = kEnemySpawns[i];
        glm::vec3 pos = es.fallback;
        if (es.zone_spawn != nullptr) {
            if (const ZoneSpawn* s = zone_->spawn(es.zone_spawn)) {
                pos = s->pos;
            }
        }
        glm::vec3 patrol[3];
        for (int k = 0; k < es.patrol_len; ++k) {
            patrol[k] = es.patrol[k];
        }
        if (!enemies_[i].init(physics_, *es.profile, pos, patrol, es.patrol_len)) {
            std::fprintf(stderr, "unavoidable: enemy %d creation failed\n", i);
            return false;
        }
        enemy_models_[i] = scene_.mesh_pool().load_prefab(assets_root_,
                                                         es.profile->model_name);
        if (enemy_models_[i] == nullptr) {
            std::fprintf(stderr, "unavoidable: warning: %s.glb missing — "
                                 "enemy %d renders as box\n",
                         es.profile->model_name, i);
        }
        enemy_prev_[i] = pos;
    }

    // Этап 7: точки лута зоны → состояние прогона (роллы/обыски по сиду).
    loot_run_.init(zone_->loot());
    inv_open_ = start_inv_open_;   // --inv-open: панель с первого кадра
    if (inv_demo_) {
        fill_demo_inventory();   // этап 7.2: CI-набор для снимка иконок
    }
    if (ci_deaths_ > 0) {
        // Этап 7.8: N «смертей» до старта — CI-снимок баров с недоступным
        // хвостом (контрольное состояние, как --inv-demo/--toast-demo;
        // честной гибели не было — позицию и лут не трогаем).
        for (int d = 0; d < ci_deaths_; ++d) {
            debuffs_.on_death();
        }
        apply_debuffs();
        player_hp_ = hp_max_eff();
        std::printf("unavoidable: ci-deaths=%d: hp-кап %.0f, стамина-кап %.0f,"
                    " реген х%.2f\n",
                    ci_deaths_, hp_max_eff(), player_.stamina_max(),
                    debuffs_.stamina_regen_mul());
    }
    if (toast_demo_) {
        // Этап 7.4, --toast-demo: контрольные тосты для CI-снимка — как
        // --inv-demo для иконок. Прогрев 60 шагов = 1 с — тосты на плато
        // (после fade-in 0.25 с), снимок ловит плашки на полной альфе.
        pickup_feed_.push(ItemId::Bone, 3);
        pickup_feed_.push(ItemId::Bandage, 2);
        pickup_feed_.push(ItemId::Torch, 1);
    }

    return true;
}

const PropCollider* App::prop_bounds_of(void* ctx, const std::string& prefab) {
    // Габариты префаба через уже загруженную модель (MeshPool кэширует).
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
            // Этап 7.6: резайз — в ПИКСЕЛЯХ (data1/2 — логические точки):
            // glViewport/аспект должны описывать бэкбуфер, иначе на Windows
            // с масштабом 125-150% сцена рисовалась бы меньшим прямоугольником.
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(window_, &pw, &ph);
            if (pw > 0 && ph > 0) {
                scene_.resize(static_cast<std::size_t>(pw),
                              static_cast<std::size_t>(ph));
            }
            continue;
        }
        // Этап 7.6: координаты мыши SDL — ЛОГИЧЕСКИЕ точки, а весь рендер
        // (прицел mouse_world_point, ховер, оверлей инвентаря) считает их
        // против ПИКСЕЛЬНЫХ размеров окна. На HiDPI-масштабе Windows
        // (125-150%) это разворачивало прицел мимо курсора. Переводим в
        // копии события ДО карты ввода — все потребители дальше видят одни
        // и те же пиксели; при scale 1.0 (CI/Xvfb, обычный десктоп) — идентично.
        if (ev.type == SDL_EVENT_MOUSE_MOTION ||
            ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
            ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            int pw = 0, ph = 0, lw = 0, lh = 0;
            SDL_GetWindowSizeInPixels(window_, &pw, &ph);
            SDL_GetWindowSize(window_, &lw, &lh);
            if (pw > 0 && ph > 0 && lw > 0 && lh > 0 &&
                (pw != lw || ph != lh)) {
                const float sx = static_cast<float>(pw) / static_cast<float>(lw);
                const float sy = static_cast<float>(ph) / static_cast<float>(lh);
                if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                    ev.motion.x *= sx;
                    ev.motion.y *= sy;
                } else {
                    ev.button.x *= sx;
                    ev.button.y *= sy;
                }
            }
        }
        // Esc — действие приложения (выход), не игры; обрабатываем до карты.
        if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) {
            quit_ = true;
            continue;
        }
        input_.handle_event(ev);
    }
}

bool App::mouse_world_point(const InputState& in, glm::vec3* out) {
    // Ортокамера: пиксель мыши → NDC → (proj*view)⁻¹ → точка на луче
    // взгляда; пересечение с плоскостью пола y=0 даёт мировую точку.
    // Этап 7.5: CI-режим (--mouse-x/y) действует и на прицел — раньше
    // форсированный курсор читали только ховер/оверлей, а прицел в Xvfb
    // всегда стоял в (0,0) — героя на CI-кадрах было не повернуть
    // (живая игра не затронута: forced_mouse_ там false).
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (w <= 0 || h <= 0) {
        return false;
    }
    const float mx = forced_mouse_ ? forced_mouse_x_ : in.mouse_x;
    const float my = forced_mouse_ ? forced_mouse_y_ : in.mouse_y;
    const glm::vec4 ndc(2.0f * mx / static_cast<float>(w) - 1.0f,
                        1.0f - 2.0f * my / static_cast<float>(h),
                        -1.0f, 1.0f);   // z: ближняя плоскость NDC
    const glm::mat4 inv_pv = glm::inverse(scene_.camera().projection()
                                          * scene_.camera().view());
    const glm::vec4 world4 = inv_pv * ndc;
    const glm::vec3 pworld(world4.x, world4.y, world4.z);
    const glm::vec3 dir = scene_.camera().target() - scene_.camera().eye();
    if (std::fabs(dir.y) < 1e-4f) {
        return false;   // взгляд горизонтален — пол не встретим
    }
    const float t = -pworld.y / dir.y;
    if (t < 0.0f) {
        return false;   // пол позади луча (ракурс сверху — не бывает)
    }
    *out = pworld + dir * t;
    return true;
}

int App::hover_body_pick(const InputState& in, glm::vec3* out_feet) {
    // Стойки видимых скелетов: ноги НА ПОЛУ (y=0 — как дропы 7.3 и герой;
    // до 7.7 модели вставали в ЦЕНТР КАПСУЛЫ и висели ~0.85 м — отсюда
    // «наведение выше ног не ловилось»). Рост — по модели (модели ~2 м).
    // Порядок общий с сетом скелетов рендера: враги, потом манекены.
    glm::vec3 feet[kEnemyCount + kDummyCount];
    float heights[kEnemyCount + kDummyCount];
    float capsule_y[kEnemyCount + kDummyCount];   // CI-дамп: центр капсулы
    int visible = 0;
    for (int i = 0; i < kEnemyCount; ++i) {
        const Enemy& e = enemies_[i];
        if (!e.alive() || !e.has_body()) {
            continue;   // мёртв — тела нет (деспаун), не наводим
        }
        const glm::vec3 now = e.render_position();
        feet[visible] = glm::vec3(now.x, 0.0f, now.z);
        heights[visible] = model_height(enemy_models_[i]);
        capsule_y[visible] = now.y;
        ++visible;
    }
    for (int i = 0; i < kDummyCount; ++i) {
        if (!dummies_[i].has_body()) {
            continue;   // умер — исчез
        }
        const glm::vec3 now = dummies_[i].render_position();
        feet[visible] = glm::vec3(now.x, 0.0f, now.z);
        heights[visible] = model_height(dummy_model_);
        capsule_y[visible] = now.y;
        ++visible;
    }
    if (visible <= 0) {
        return -1;
    }
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (w <= 0 || h <= 0) {
        return -1;
    }
    const glm::mat4 pv = scene_.camera().projection() * scene_.camera().view();
    // Радиус ~0.85 м в пикселях (зажат 20..80: зум 0.4..2.5) — тот же,
    // что в 7.2: теперь он ГОРИЗОНТАЛЬНЫЙ запас вокруг всего тела.
    const float ppm = static_cast<float>(w) /
        (2.0f * Camera::kBaseHalfWidth * scene_.camera().zoom_level());
    const float radius = glm::clamp(0.85f * ppm, 20.0f, 80.0f);
    const float mx = forced_mouse_ ? forced_mouse_x_ : in.mouse_x;
    const float my = forced_mouse_ ? forced_mouse_y_ : in.mouse_y;
    const int hovered = pick_hovered_skeleton_body(pv, mx, my, w, h, feet,
                                                    heights, visible, radius);
    // CI-верификация ховера (двухпрогонная схема 7.2): финальный кадр
    // печатает экраные СТОЙКИ (середина тела) — куда навести --mouse-x/y
    // следующим прогоном, и попал ли ховер.
    if (dump_skeleton_screen_) {
        dump_skeleton_screen_ = false;
        std::printf("unavoidable: skeleton screen positions "
                    "(%d visible, cursor %.0fx%.0fy):\n", visible, mx, my);
        for (int i = 0; i < visible; ++i) {
            const glm::vec4 clip = pv * glm::vec4(
                feet[i].x, feet[i].y + heights[i] * 0.5f, feet[i].z, 1.0f);
            const float sx = (clip.x / clip.w * 0.5f + 0.5f) * w;
            const float sy = (0.5f - clip.y / clip.w * 0.5f) * h;
            std::printf("unavoidable: skeleton %d: %.0f %.0f "
                        "(world %.1f,%.1f h%.1f; капсула y=%.2f)%s\n",
                        i, sx, sy, feet[i].x, feet[i].z, heights[i],
                        capsule_y[i],
                        i == hovered ? "  <- hover" : "");
        }
    }
    if (hovered >= 0 && out_feet != nullptr) {
        *out_feet = feet[hovered];
    }
    return hovered;
}

void App::apply_strike(const StrikeEvent& strike) {
    // Событие удара: цели — тела из resolve_strike. Ищутся по body id
    // по манекенам и врагам. Деспауненные (мертвы) в хитбокс не попадают —
    // тела в мире нет. Отброс ДО урона: take_hit может деспаунить тело.
    const glm::vec3 from = player_.render_position();
    for (int i = 0; i < strike.count; ++i) {
        for (CombatDummy& d : dummies_) {
            if (B3_ID_EQUALS(d.body(), strike.bodies[i])) {
                glm::vec3 kick = d.render_position() - from;
                kick.y = 0.0f;
                if (glm::dot(kick, kick) > 1e-8f) {
                    apply_kick(d.body(), glm::normalize(kick),
                              strike.profile.kick_speed);
                }
                d.take_hit(physics_, strike.profile.damage);
            }
        }
        for (Enemy& e : enemies_) {
            if (!e.alive() || !e.has_body()) {
                continue;   // мёртвый задет быть не может
            }
            if (!B3_ID_EQUALS(e.body(), strike.bodies[i])) {
                continue;
            }
            glm::vec3 kick = e.render_position() - from;
            kick.y = 0.0f;
            if (glm::dot(kick, kick) > 1e-8f) {
                apply_kick(e.body(), glm::normalize(kick),
                           strike.profile.kick_speed);
            }
            if (e.take_hit(physics_, strike.profile.damage)) {
                std::printf("unavoidable: враг (%s) убит — кость-дроп\n",
                            e.profile().model_name);
            }
        }
    }
}

void App::update_enemies(float dt) {
    // Этап 6: шаг врагов — урон/отброс игроку пишут они сами (out-параметры),
    // HP и смерть — здесь. Скорость игрока — для «слышал бег».
    const b3Vec3 b3v = b3Body_GetLinearVelocity(player_.body());
    const glm::vec3 ppos = player_.render_position();
    const glm::vec3 pvel(b3v.x, b3v.y, b3v.z);

    for (Enemy& e : enemies_) {
        float dmg = 0.0f;
        bool kick = false;
        e.fixed_update(physics_, dt, ppos, pvel, dmg, kick);
        if (dmg > 0.0f) {
            player_hp_ -= dmg;
            std::printf("unavoidable: урон игроку %.0f (hp %.0f)\n",
                        dmg, player_hp_);
        }
        if (kick) {
            // Отброс — от врага прочь (тяжёлый толкает, GDD §5.2).
            glm::vec3 away = ppos - e.render_position();
            away.y = 0.0f;
            if (glm::dot(away, away) > 1e-8f) {
                apply_kick(player_.body(), glm::normalize(away),
                           e.profile().kick_speed);
            }
        }
    }

    if (player_hp_ <= 0.0f) {
        respawn_player();
    }
}

void App::respawn_player() {
    // Смерть: труп со всем лутом по GDD — пост-MVP; сейчас возврат на спавн
    // (инвентарь НЕ теряем — честно предупредили в devlog). Этап 7.8
    // (GDD v2.0 §4.2): смерть больше НЕ бесплатный ресет — дебафф
    // стакается (максимумы HP/стамины и реген режутся), просыпаемся
    // уже ослабленным: HP = НОВЫЙ эффективный максимум, бак — тоже.
    debuffs_.on_death();
    apply_debuffs();
    player_hp_ = hp_max_eff();   // «снижение максимального/текущего HP»
    b3Pos p;
    p.x = player_spawn_.x;
    p.y = player_spawn_.y;
    p.z = player_spawn_.z;
    b3Body_SetTransform(player_.body(), p, b3Quat_identity);
    b3Body_SetLinearVelocity(player_.body(), b3Vec3{0.0f, 0.0f, 0.0f});
    std::printf("unavoidable: смерть #%d — возврат на спавн (hp %.0f/%.0f, "
                "стамина-кап %.0f, реген х%.2f)\n",
                debuffs_.deaths(), player_hp_, kPlayerMaxHp,
                player_.stamina_max(), debuffs_.stamina_regen_mul());
}

void App::apply_debuffs() {
    // Этап 7.8: пересчитать vitals по текущим дебаффам. HP зажимается
    // сверху эффективным капом (дальше живой урон только вниз);
    // стамина — set_vitals (бак = новый кап, выдох снят). Отдельно от
    // respawn_player, чтобы --ci-deaths мог ставить состояние без
    // телепорта/сброса позиции.
    player_hp_ = std::min(player_hp_, hp_max_eff());
    player_.set_vitals(player_.tuning().stamina_max * debuffs_.stamina_max_mul(),
                       debuffs_.stamina_regen_mul());
}

void App::try_search_loot() {
    const glm::vec3 pos = player_.render_position();

    // 1) Кости-дроп врагов (этап 6): подбор в тот же радиус E — валюта
    // бартера падает В инвентарь (костям не нужен отдельный «предмет на
    // полу», одна кость = один дроп по GDD).
    for (Enemy& e : enemies_) {
        if (!e.has_drop() || e.drop().taken) {
            continue;
        }
        if (glm::length(glm::vec2(e.drop().pos.x - pos.x,
                                  e.drop().pos.z - pos.z)) > kInteractRadius) {
            continue;
        }
        ItemStack bones{ItemId::Bone, 1};
        if (inventory_.add(bones)) {
            e.consume_drop();
            pickup_feed_.push(ItemId::Bone, 1);   // этап 7.4: тост подбора
            std::printf("unavoidable: подобрана кость (в инвентаре: %d)\n",
                        inventory_.count(ItemId::Bone));
            return;
        }
        std::printf("unavoidable: инвентарь полон — кость осталась\n");
        return;   // кость рядом, но не влезла — точку лута не трогаем
    }

    // 2) Обыск точки лута (этап 7): ролл от сида + перенос в инвентарь.
    const int idx = loot_run_.nearest_within(pos, kInteractRadius);
    if (idx < 0) {
        return;   // рядом нечего обыскивать
    }
    // Голод (жалость при <30%) — система этапов 8+; хук готов.
    const LootContext ctx{1.0f};

    LootPoint& p = loot_run_.point(static_cast<std::size_t>(idx));
    LootTable::ensure_rolled(p, run_seed_, static_cast<std::uint32_t>(idx), ctx);
    if (!p.searched) {
        if (p.contents.empty()) {
            std::printf("unavoidable: обыск (%s): пусто\n",
                        loot_category_name(p.category));
        } else {
            std::printf("unavoidable: обыск (%s):", loot_category_name(p.category));
            for (const ItemStack& st : p.contents) {
                std::printf(" %s x%d", item_def(st.item).name, st.count);
            }
            std::printf("\n");
        }
    }
    // Этап 7.4: снапшот содержимого ДО search — дифф с остатком даёт, что
    // РЕАЛЬНО перешло в инвентарь (частичный перенос при полном инвентаре
    // покажет честные числа), без изменения API LootRun::search.
    const std::vector<ItemStack> before_search = p.contents;
    const int moved = loot_run_.search(static_cast<std::size_t>(idx),
                                       run_seed_, ctx, inventory_);
    if (moved == 0 && !loot_run_.point(static_cast<std::size_t>(idx)).contents.empty()) {
        std::printf("unavoidable: инвентарь полон — остаток остался в точке\n");
    }
    for (const PickupDiff& d : diff_loot_taken(before_search, p.contents)) {
        pickup_feed_.push(d.item, d.added);   // этап 7.4: тосты подбора
    }
}

void App::handle_inventory_input(const InputState& in) {
    SlotRef s{};
    const bool hit = inv_slot_at(in.mouse_x, in.mouse_y, inventory_, &s);
    if (!hit) {
        return;
    }
    // ЛКМ — взять/положить: пустая «рука мыши» берёт ячейку целиком;
    // занятая кладёт (доливка стака / свап, остаток остаётся в руке).
    if (in.pressed[act(Action::AttackLight)]) {
        if (cursor_stack_.empty()) {
            cursor_stack_ = inventory_.take(s);
        } else {
            inventory_.put(s, cursor_stack_);
        }
        return;
    }
    // ПКМ — использовать/экипировать (расходник/рука — см. Inventory::use).
    if (in.pressed[act(Action::AttackHeavy)]) {
        const ItemId used = inventory_.slot(s).valid()
            ? inventory_.slot(s).item : ItemId::None;
        switch (inventory_.use(s)) {
            case Inventory::UseResult::Consumed:
                std::printf("unavoidable: использовано: %s\n",
                            item_def(used).name);
                // Бинт лечит (этап 7.1: HP-бар героя уже есть — этап 6).
                // Паёк: голод — этап 8+, еда «в стол» пока без эффекта.
                if (used == ItemId::Bandage) {
                    player_hp_ = std::min(hp_max_eff(), player_hp_ + kBandageHeal);
                    std::printf("unavoidable: бинт: hp %.0f (кап %.0f)\n",
                                player_hp_, hp_max_eff());
                }
                break;
            case Inventory::UseResult::Equipped:
                std::printf("unavoidable: взято в руку\n");
                break;
            case Inventory::UseResult::Unequipped:
                std::printf("unavoidable: убрано в сетку\n");
                break;
            case Inventory::UseResult::NoSpace:
                std::printf("unavoidable: некуда (сетка полна)\n");
                break;
            case Inventory::UseResult::NotUsable:
                break;   // пусто/книга/материалы — молча
        }
    }
}

void App::synthetic_lmb_click() {
    // Этап 7.3, --ci-lmb: клик «внутрь» инвентаря — центр ячейки (0,0)
    // (геометрия InvUiGeom: margin + cell/2). События проходят через
    // Input::handle_event — путь живого клика (панель/бой видят их как
    // настоящие). До этого — синтетический MOVE с той же позицией,
    // чтобы хит-тест панели попал в ячейку, а не в (0,0) окна.
    SDL_Event move{};
    move.type = SDL_EVENT_MOUSE_MOTION;
    move.motion.x = InvUiGeom::margin_x + InvUiGeom::cell * 0.5f;
    move.motion.y = InvUiGeom::margin_y + InvUiGeom::cell * 0.5f;
    input_.handle_event(move);

    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    input_.handle_event(down);
    SDL_Event up{};
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.button = SDL_BUTTON_LEFT;
    input_.handle_event(up);
}

void App::fill_demo_inventory() {
    // Этап 7.2: контрольный набор для CI-снимка оверлея — все 11 типов
    // (каждая иконка обязана появиться в кадре) + стаки разной полноты,
    // чтобы бар заполнения читался. Раскладка детерминирована: put() в
    // пустую ячейку кладёт всё.
    const struct DemoItem {
        ItemId id;
        int n;
        SlotRef slot;
    } items[] = {
        {ItemId::Ration, 3, SlotRef{InvArea::Grid, 0}},
        {ItemId::Bandage, 2, SlotRef{InvArea::Grid, 1}},
        {ItemId::Bone, 5, SlotRef{InvArea::Grid, 2}},
        {ItemId::Stick, 2, SlotRef{InvArea::Grid, 3}},
        {ItemId::Rag, 4, SlotRef{InvArea::Grid, 4}},
        {ItemId::SkillBook, 1, SlotRef{InvArea::Grid, 5}},
        {ItemId::Club, 1, SlotRef{InvArea::Grid, 6}},
        {ItemId::Knife, 1, SlotRef{InvArea::Grid, 7}},
        {ItemId::Rope, 2, SlotRef{InvArea::Grid, 8}},
        {ItemId::Leather, 1, SlotRef{InvArea::Grid, 9}},
        {ItemId::Torch, 1, SlotRef{InvArea::Hands, 0}},
    };
    for (const DemoItem& d : items) {
        ItemStack st{d.id, d.n};
        inventory_.put(d.slot, st);
    }
    std::printf("unavoidable: inv-demo: %d предметов в инвентаре\n",
                inventory_.used_grid_slots() + 1);
}

void App::update(const InputState& in, float dt) {
    // Зум камеры: щелчки колеса, накопленные с прошлого update.
    if (in.wheel != 0) {
        scene_.camera().zoom(in.wheel);
    }

    // Этап 7.4: лента тостов подбора стареет фиксированным шагом (tick
    // удаляет протухшие — рендер каждый кадр рисует только живое).
    pickup_feed_.tick(dt);

    // Этап 7: E — обыск ближайшей точки лута / подбор кости.
    if (in.pressed[act(Action::Interact)]) {
        try_search_loot();
    }
    // Этап 7: I — панель инвентаря поверх сцены.
    if (in.pressed[act(Action::Inventory)]) {
        inv_open_ = !inv_open_;
    }
    if (inv_open_) {
        handle_inventory_input(in);
    }

    // Этап 7.3: панель открыта — ЛКМ/ПКМ принадлежат инвентарю, не бою.
    // Раньше клик по ячейке шёл И в handle_inventory_input, И в Player
    // — стамина тратилась и стартовал замах («нажимаю ЛКМ в инвентаре —
    // тратится стамина»). Копия InputState с обнулёнными атаками уходит в
    // Player; движение/спринт/прицел работают как в Diablo (панель не
    // замораживает героя), клик по ячейке — событие панели.
    InputState in_combat = in;
    if (inv_open_) {
        in_combat.held[act(Action::AttackLight)] = false;
        in_combat.held[act(Action::AttackHeavy)] = false;
        in_combat.pressed[act(Action::AttackLight)] = false;
        in_combat.pressed[act(Action::AttackHeavy)] = false;
    }

    // Этап 5: прицел — курсор в мировую точку на полу.
    // Этап 7.7: сперва ХОВЕР ПО ТЕЛУ: курсор на враге (ЛЮБАЯ часть —
    // ноги/торс/голова) → прицел В НЕГО, а не в пол ЗА ним. Изо-камера
    // смотрит сверху (~30°): точка пола под «верхом» скелета лежит ЗА
    // телом — герой смотрел «сквозь» врага, а сфера удара шла мимо
    // капсулы (фидбек юзера: «навожусь выше ног — гг смотрит не на него
    // и попасть не могу»). НЕТ врага под курсором — прежний путь 5.
    glm::vec3 aim(0.0f, 0.0f, -1.0f);
    {
        glm::vec3 hover_feet(0.0f);
        if (hover_body_pick(in, &hover_feet) >= 0) {
            aim = hover_feet - player_.render_position();
        } else {
            glm::vec3 world;
            if (mouse_world_point(in, &world)) {
                aim = world - player_.render_position();
            }
        }
        aim.y = 0.0f;   // бьём в плоскости пола, не «в копку»
        if (glm::dot(aim, aim) < 1e-8f) {
            aim = scene_.camera().forward_xz();   // курсор на игроке
        } else {
            aim = glm::normalize(aim);
        }
    }

    // Игрок: ввод → скорость; aim — «куда бить» (этап 5). Этап 7.3: ввод —
    // отфильтрованная копия (панель инвентаря ест клики атак).
    player_.fixed_update(in_combat, physics_,
                         scene_.camera().forward_xz(),
                         scene_.camera().right_xz(), aim, dt);

    // Этап 5→6: событие удара этого шага → манекены И враги.
    if (player_.consume_strike().count > 0) {
        apply_strike(player_.consume_strike());
    }

    // R — хилка манекеней (debug этапа 5; врагов R не чинит: «настоящие»).
    if (in.pressed[act(Action::RespawnDummies)]) {
        for (CombatDummy& d : dummies_) {
            d.respawn(physics_);
        }
    }

    // Этап 6: враги (урон игроку, смерть, память целей).
    update_enemies(dt);

    physics_.step(dt, kSubSteps);

    // Камера следует за героем В FIXED-ШАГЕ (Fix Your Timestep; поймано
    // пиксель-чеком этапа 3 — см. devlog).
    scene_.camera().update_follow(dt, player_.render_position());

    // Diablo-скрытие по ПЕРЕКРЫТИЮ (ревью 3.1): стена между камерой и
    // героем перекрывает героя → рендер рисует стаб, крыша скрыта.
    if (!no_hide_) {
        zone_->update_occlusion(player_.render_position(),
                                scene_.camera().eye());
    } else {
        zone_->clear_occlusion();
    }

    input_.end_frame();
}

void App::render() {
    // Позиция игрока из физики → модельная матрица (бокс-силуэт 0.7×1.7×0.7).
    const glm::vec3 pos = player_.render_position();
    const glm::vec3 half = player_.render_half_extents();
    glm::mat4 model = glm::translate(glm::mat4(1.0f), pos);
    model = glm::scale(model, half * 2.0f);

    // Сет врагов/манекенов/дропов для SceneRender — ДО draw() (рисуются
    // внутри кадра). Yaw: в атаке — лицом к игроку; в остальном — по
    // фактическому движению (враг сам повороты не хранит, ревью 6).
    // Этап 7.7: ПОЗИЦИИ — ТОЧКИ НОГ (y=0): модель стоит на полу, как
    // герой и дропы (до 7.7 вставали в центр капсулы и ВИСЕЛИ ~0.85 м).
    {
        SceneRender::Skeleton skels[kEnemyCount + kDummyCount];
        float hp01[kEnemyCount + kDummyCount];
        bool alive[kEnemyCount + kDummyCount];
        int visible = 0;

        for (int i = 0; i < kEnemyCount; ++i) {
            Enemy& e = enemies_[i];
            if (!e.alive() || !e.has_body()) {
                enemy_prev_[i] = e.render_position();
                continue;   // мёртв — ни меша, ни полоски (деспаун)
            }
            const glm::vec3 now = e.render_position();
            glm::vec3 moved = now - enemy_prev_[i];
            moved.y = 0.0f;
            float yaw = std::atan2(moved.x, moved.z);
            if (glm::dot(moved, moved) < 1e-8f ||
                e.state() == EnemyState::Attack) {
                // Стоит (или бьёт) — лицом к игроку.
                const glm::vec3 to_p = pos - now;
                yaw = std::atan2(to_p.x, to_p.z);
            }
            enemy_prev_[i] = now;
            skels[visible].model = enemy_models_[i];
            skels[visible].position = glm::vec3(now.x, 0.0f, now.z);
            skels[visible].yaw = yaw;
            hp01[visible] = e.hp() / e.profile().max_hp;
            alive[visible] = e.alive();
            ++visible;
        }
        for (int i = 0; i < kDummyCount; ++i) {
            if (!dummies_[i].has_body()) {
                continue;   // умер — исчез
            }
            const glm::vec3 now = dummies_[i].render_position();
            skels[visible].model = dummy_model_;
            skels[visible].position = glm::vec3(now.x, 0.0f, now.z);
            const glm::vec3 to_player = pos - skels[visible].position;
            skels[visible].yaw = std::atan2(to_player.x, to_player.z);
            hp01[visible] = dummies_[i].hp() / CombatDummy::kMaxHp;
            alive[visible] = dummies_[i].alive();
            ++visible;
        }

        // Этап 7.2→7.7: скелет под курсором — ХП виден над ним (даже у
        // здорового, «раньше было — вернули»). Пик — по ВСЕМУ ТЕЛУ
        // (ноги→голова) и тем же путём, что прицел удара (hover_body_pick):
        // курсор на торсе/голове тоже наводит — как просил юзер.
        const int hovered = hover_body_pick(input_.state(), nullptr);
        scene_.set_skeletons(skels, hp01, alive, visible, hovered);

        // Кости-дроп (этап 6): черепа на местах смертей, не подобранные.
        glm::vec3 drops[kEnemyCount];
        int drop_count = 0;
        for (Enemy& e : enemies_) {
            if (e.has_drop() && !e.drop().taken) {
                drops[drop_count++] = e.drop().pos;
            }
        }
        scene_.set_drops(drops, drop_count);
    }

    // Подсветка ближайшей обыскиваемой точки лута (этап 7.1): «что E
    // сейчас обыщет» — читается без текста (текст — HUD этапа 9).
    {
        glm::vec3 hint(0.0f);
        const int idx = loot_run_.nearest_within(pos, kInteractRadius);
        if (idx >= 0) {
            hint = loot_run_.point(static_cast<std::size_t>(idx)).pos;
            scene_.set_loot_hint(&hint);
        } else {
            scene_.set_loot_hint(nullptr);
        }
    }

    // Этап 7.5: сет героя — модель hero_body. Facing — к прицелу (Player
    // ведёт yaw по aim: туда же идёт удар этапа 5 — видно, куда смотрит,
    // И СТОЯ), bob — синус походки (ноги на полу + смещение по Y), присед —
    // сплющивание модели по Y (рост капсулы / рост модели). Нет ассета —
    // set_hero с model == nullptr, draw() рисует прежний бокс-силуэт.
    //
    // Этап 7.6: scale — vec3 (замена squash): модель ЛЮБОГО роста подгоняется
    // под капсулу — fit = рост_стоя / рост_модели (по фактическим bounds
    // лоадера, origin где угодно): своя модель юзера в метрах/дециметрах/
    // сантиметрах встанет в 1.7 м честно; присед = fit * (рост/1.7).
    {
        SceneRender::HeroVisual hero;
        hero.model = hero_model_;
        hero.position = glm::vec3(pos.x, player_.bob_offset(), pos.z);
        hero.yaw = player_.facing_yaw();
        float model_h = kHeroBodyHeight;   // фолбэк: рост капсулы стоя
        if (hero_model_ != nullptr && !hero_model_->parts.empty()) {
            const float h = hero_model_->bounds_max.y - hero_model_->bounds_min.y;
            if (h > 1e-4f) {
                model_h = h;
            }
        }
        const float fit = kHeroBodyHeight / model_h;
        const float crouch = player_.current_height() / kHeroBodyHeight;
        hero.scale = glm::vec3(fit, fit * crouch, fit);
        scene_.set_hero(hero);
    }

    scene_.draw(model, zone_.get());

    // HUD (этап 4+6): полоски HP и стамины поверх сцены. Этап 7.8: шкалы —
    // в НОМИНАЛЬНОМ масштабе: передаём и текущее (доля базы), и эффективный
    // кап: рендер подсвечивает хвост [кап..1] «недоступного» места пеплом
    // проклятия — смерти не просто режут бак, их ВИДНО на шкале (запрос
    // юзера). Смертей нет → капы = номинал, хвоста нет, вид как раньше.
    {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        if (w > 0 && h > 0) {
            const float st_nominal = player_.tuning().stamina_max;
            scene_.draw_hud(player_hp_ / kPlayerMaxHp,
                            hp_max_eff() / kPlayerMaxHp,
                            player_.stamina() / st_nominal,
                            player_.stamina_max() / st_nominal,
                            player_.exhausted(),
                            static_cast<std::size_t>(w),
                            static_cast<std::size_t>(h));
            // Этап 7.3: ХП-бары врагов/манекенов — тем же 2D-стилем, что и
            // полоски героя, над головой (видимость: наведённый/раненый).
            scene_.draw_skeleton_hp(static_cast<std::size_t>(w),
                                    static_cast<std::size_t>(h));
            // Этап 7.4: тосты подбора — правый верхний угол, поверх HUD и
            // ДО инвентарь-оверлея (панель модальна и лежит поверх всего).
            scene_.draw_pickup_toasts(pickup_feed_,
                                      static_cast<std::size_t>(w),
                                      static_cast<std::size_t>(h));
        }
    }

    // Этап 7: инвентарь-оверлей поверх сцены (I).
    if (inv_open_) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        if (w > 0 && h > 0) {
            // CI: курсор снимка (--mouse-x/y) действует и на оверлей —
            // стаки «в руке мыши» и хайлайт ячеек рисуются по нему.
            const float mx = forced_mouse_ ? forced_mouse_x_
                                           : input_.state().mouse_x;
            const float my = forced_mouse_ ? forced_mouse_y_
                                           : input_.state().mouse_y;
            scene_.draw_inventory_overlay(inventory_, cursor_stack_, mx, my,
                                          static_cast<std::size_t>(w),
                                          static_cast<std::size_t>(h));
        }
    }
    SDL_GL_SwapWindow(window_);
}

void App::loop() {
    // Fix Your Timestep: аккумулятор + капитуляция (max 5 шагов за кадр).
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

        // Сглаженный FPS в заголовке; hp/st — цифрой дублируют полоски
        // («!» = красная фаза стамины — бак был в ноль). Этап 7.8:
        // «deaths N» — счётчик смертей (дебаффов), чтобы масштаб проклятия
        // читался и цифрой, не только хвостами баров.
        stats_.frame++;
        const double inst_fps = frame_time > 0.0 ? 1.0 / frame_time : 0.0;
        stats_.fps = stats_.fps == 0.0 ? inst_fps : 0.95 * stats_.fps + 0.05 * inst_fps;
        if (stats_.frame % 60 == 0) {
            char title[128];
            char deaths_tag[16] = "";
            if (debuffs_.deaths() > 0) {
                std::snprintf(deaths_tag, sizeof(deaths_tag),
                              " | deaths %d", debuffs_.deaths());
            }
            std::snprintf(title, sizeof(title),
                          "unavoidable — stage 7+6 | %.1f fps | zoom %.2f | "
                          "hp %.0f | st %.0f%s%s%s%s",
                          stats_.fps, scene_.camera().zoom_level(),
                          player_hp_, player_.stamina(),
                          deaths_tag,
                          player_.exhausted() ? "!" : "",
                          player_.crouching() ? " | crouch" : "",
                          player_.grounded() ? " | ground" : "");
            SDL_SetWindowTitle(window_, title);
        }

        render();
        SDL_Delay(1);  // не зажимаем CPU, когда VSync нет
    }
}

int App::run(int argc, char** argv) {
    // Разбор аргументов (см. app.h run-комментарий).
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--screenshot=", 13) == 0) {
            screenshot_mode_ = true;
            screenshot_path_ = argv[i] + 13;
        } else if (std::strncmp(argv[i], "--spawn=", 8) == 0) {
            spawn_name_ = argv[i] + 8;
        } else if (std::strncmp(argv[i], "--seed=", 7) == 0) {
            run_seed_ = std::strtoull(argv[i] + 7, nullptr, 0);
        } else if (std::strncmp(argv[i], "--inv-open", 10) == 0) {
            start_inv_open_ = true;
        } else if (std::strncmp(argv[i], "--mouse-x=", 10) == 0) {
            forced_mouse_x_ = static_cast<float>(std::atof(argv[i] + 10));
            forced_mouse_ = true;
        } else if (std::strncmp(argv[i], "--mouse-y=", 10) == 0) {
            forced_mouse_y_ = static_cast<float>(std::atof(argv[i] + 10));
            forced_mouse_ = true;
        } else if (std::strncmp(argv[i], "--inv-demo", 10) == 0) {
            inv_demo_ = true;
        } else if (std::strncmp(argv[i], "--toast-demo", 12) == 0) {
            toast_demo_ = true;   // этап 7.4: контрольные тосты подбора
        } else if (std::strncmp(argv[i], "--ci-lmb", 8) == 0) {
            ci_lmb_ = true;
        } else if (std::strncmp(argv[i], "--ci-deaths=", 12) == 0) {
            // Этап 7.8: N «смертей» с первого кадра — CI-снимок баров с
            // подсвеченным недоступным хвостом (см. check_debuff_bars.py).
            ci_deaths_ = std::atoi(argv[i] + 12);
            if (ci_deaths_ < 0) {
                ci_deaths_ = 0;
            }
        } else if (std::strncmp(argv[i], "--no-hide", 9) == 0) {
            no_hide_ = true;
        } else if (std::strncmp(argv[i], "--kill-dummies", 14) == 0) {
            kill_dummies_ = true;
        } else if (std::strncmp(argv[i], "--kill-enemies", 14) == 0) {
            kill_enemies_ = true;
        }
    }
    assets_root_ = find_assets_root(argc > 0 ? argv[0] : "");

    if (!init()) {
        shutdown();
        return 1;
    }
    std::printf("unavoidable: stage 7+6 running (seed %llu, fixed dt=%.4f, "
                "substeps=%d)\n",
                static_cast<unsigned long long>(run_seed_), kFixedDt,
                kSubSteps);

    if (screenshot_mode_) {
        // Прогрев: 60 фиксированных шагов — кубы осаживаются, туман и
        // изометрия выходят на устоявшийся кадр; снимаем бэкбуфер.
        // Этап 7.3, --ci-lmb: синтетический клик на 30-м шаге — верификация
        // барьера инвентаря (стамина не тратится при открытой панели; без
        // панели клик — честный удар за 10 стамины). Печать на 31-м шаге,
        // после того как Player увидел нажатие и списал цену попытки.
        for (int i = 0; i < 60; ++i) {
            poll_events();
            if (ci_lmb_ && i == 30) {
                synthetic_lmb_click();
            }
            update(input_.state(), static_cast<float>(kFixedDt));
            if (ci_lmb_ && i == 31) {
                std::printf("unavoidable: ci-lmb: stamina %.1f (панель %s)\n",
                            player_.stamina(), inv_open_ ? "открыта" : "закрыта");
            }
            render();
        }
        // CI-кадр «после боя» (--kill-*): манекены исчезают (деспаун),
        // на местах врагов лежат кости-дроп — рендер проверяет это.
        if (kill_dummies_) {
            for (CombatDummy& d : dummies_) {
                if (d.has_body()) {
                    d.take_hit(physics_, CombatDummy::kMaxHp);   // 100 HP
                }
            }
        }
        if (kill_enemies_) {
            for (Enemy& e : enemies_) {
                if (e.has_body()) {
                    e.take_hit(physics_, 1e6f);   // гарантированная смерть
                }
            }
        }
        if (kill_dummies_ || kill_enemies_) {
            render();
        }
        // Этап 7.2: финальный кадр перед снимком печатает экранные позиции
        // скелетов и ховер — двухпрогонная CI-схема: первый прогон узнаёт
        // куда навести, второй (с --mouse-x/y) снимает «ХП при наведении».
        dump_skeleton_screen_ = true;
        render();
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

    // glReadPixels(GL_RGBA) кладёт байты как R,G,B,A → в SDL-нотации это
    // SDL_PIXELFORMAT_ABGR8888 (R в младшем байте), НЕ RGBA8888.
    SDL_Surface* surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
    if (surf == nullptr) {
        std::fprintf(stderr, "unavoidable: screenshot: SDL_CreateSurface: %s\n", SDL_GetError());
        return false;
    }

    // Перевернуть строки: OpenGL origin — левый НИЖНИЙ угол, SDL — верхний.
    const std::size_t row = static_cast<std::size_t>(w) * 4;
    unsigned char* dst = static_cast<unsigned char*>(surf->pixels);
    for (int y = 0; y < h; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * row,
                    pixels.data() + static_cast<std::size_t>(h - 1 - y) * row,
                    row);
    }

    // SDL3 core умеет только BMP; PNG живёт в SDL3_image (не тянем).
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
