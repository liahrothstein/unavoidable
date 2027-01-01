#pragma once
// Этап 1→7.3: сценический рендер. Lit-шейдер (MVP, направленный свет, туман),
// процедурная текстура-сетка 1×1 м, земля по габариту зоны, герой-бокс,
// дома этапа 3 (батч боксов стен/крыш с Diablo-скрытием) и пропы/лут
// из зоны через MeshPool. Этап 6: скелеты-враги/манекены (set_skeletons)
// с HP-полосками и кости-дропы (set_drops). Этап 7: UI-оверлей
// инвентаря и HUD-полоски героя (unlit-шейдер + ортокамера окна).
// Этап 7.2: а) в оверлее предметы рисуются 2D-иконками PNG из
// assets/icons (спрайт-шейдер с альфой; нет файла — цветовой фолбэк
// этапа 7); б) ХП над врагом видно при НАВЕДЕНИИ курсора — даже
// у здорового (раньше полоска появлялась только у раненого).
// Этап 7.3: а) ХП-бар врага — ТЕМ ЖЕ стилем, что HUD героя (unlit-квады,
// те же цвета; прежние мировые боксы под lit-шейдером выглядели чужеродно);
// б) кость-дроп — череп ~30 см НА полу (scale 0.16 + DepthMask-обход
// изо-луча), фикс ревью-6, потерянный в merge 7.1.
// Этап 7.4: тосты подбора (draw_pickup_toasts) — плашки с иконкой/цветом
// предмета и баром стака в ПРАВОМ ВЕРХНЕМ углу; UI-шейдер получил u_alpha
// (default 1.0 — прежние непрозрачные квады не меняются).
// Этап 7.5: модель героя hero_body (GLB) — сет на кадр через set_hero
// (как set_skeletons): поворот к прицелу (лицо +Z), bob походки по Y,
// присед — сплющивание по Y (scale модели стал vec3). Нет ассета —
// прежний бокс-силуэт капсулы (этапы 1–7.4).
//
// Наследует конвенцию этапа 0: шейдеры в исходнике (R"GLSL"), GL-функции —
// через gl_loader, никаких структур SDL в интерфейсе.

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "camera.h"
#include "gl_loader.h"
#include "glb_mesh.h"
#include "inventory.h"
#include "toast.h"    // этап 7.4: draw_pickup_toasts(PickupFeed, ...)
#include "zone.h"   // ZoneHouse/ZoneProp: кит-рендер домов (3.2.2)

namespace unav {

// ── Этап 7: геометрия UI-оверлея инвентаря ───────────────────────────────────
// Общие константы для рендера (SceneRender) и хит-теста (App): если бы
// геометрия жила в двух местах, она бы разъехалась на первом же рефакторе.
// Координаты — пиксели окна, origin — левый ВЕРХНИЙ угол, y вниз.
// Сетка 6×5 слева; правее — колонка: рука / рука / сумка.
struct InvUiGeom {
    static constexpr float cell = 68.0f;      // ячейка, px
    static constexpr float gap = 10.0f;       // зазор между ячейками
    static constexpr float margin_x = 96.0f;  // сетка от левого края окна
    static constexpr float margin_y = 110.0f; // сетка от верхнего края
    static constexpr float side_gap = 28.0f;  // сетка → колонка рук/сумки
    static constexpr float pad = 26.0f;       // поля панели вокруг всего

    static constexpr float grid_w =
        kInvGridW * cell + (kInvGridW - 1) * gap;
    static constexpr float grid_h =
        kInvGridH * cell + (kInvGridH - 1) * gap;
    static constexpr float hands_x = margin_x + grid_w + side_gap;

    // Прямоугольник панели (x, y, w, h).
    static void panel_rect(float* x, float* y, float* w, float* h);
};

// Прямоугольник ячейки по адресу (px). false — некорректный адрес
// (индексы вне диапазона; сумка до крафта — геометрия есть, доступ — нет).
bool inv_slot_rect(const SlotRef& s, float* x, float* y, float* w, float* h);

// Ячейка под курсором (mx, my — px от левого верхнего угла).
// false — мимо панелей (сумка до разблокировки не хит-тестится).
bool inv_slot_at(float mx, float my, const Inventory& inv, SlotRef* out);

// Этап 7.2: какой скелет (враг/манекен) под курсором. proj_view — матрица
// сценической камеры (projection * view), positions — центры капсул,
// mouse — px от левого-верху, radius_px — радиус «попадания» в пикселях.
// Возвращает индекс (0..count-1) или -1. Чистая математика без GL/SDL —
// проверяется headless-тестом (tests/hover_test.cpp).
int pick_hovered_skeleton(const glm::mat4& proj_view, float mouse_x,
                          float mouse_y, int win_w, int win_h,
                          const glm::vec3* positions, int count,
                          float radius_px);

// Этап 7.7: ховер по ВСЕМУ ТЕЛУ скелета — ноги → голова, а не одна точка
// «грудь». Диагноз юзера: «навожусь на часть скелета ВЫШЕ НОГ — гг не
// смотрит на него и попасть не могу»: одиночный якорь (центр капсулы
// +0.9) терял торс/голову при отдалённом зуме, а прицел уходил в пол
// ЗА врагом. Здесь курсор натягивается на ОТРЕЗОК (ноги→макушка) в
// пикселях: наведение на ноги/торс/голову работает одинаково.
// feet — точки НОГ на полу (модель стоит на них), heights — рост каждого
// (модель/капсула), radius_px — горизонтальный «запас» в пикселях.
// Возвращает индекс (0..count-1) или -1. Чистая математика без GL/SDL —
// проверяется headless-тестом (tests/aim_pick_test.cpp).
int pick_hovered_skeleton_body(const glm::mat4& proj_view, float mouse_x,
                               float mouse_y, int win_w, int win_h,
                               const glm::vec3* feet, const float* heights,
                               int count, float radius_px);

class Zone;

class SceneRender {
public:
    // Этап 6: один «скелет» сцены — враг или манекен. model == nullptr
    // (ассет не грузился) рисуется боксом-заглушкой. yaw задаёт App
    // (лицом к игроку/по движению).
    struct Skeleton {
        const GlbModel* model = nullptr;
        glm::vec3 position{0.0f};
        float yaw = 0.0f;
    };

    // Этап 7.5: сет героя на кадр — модель hero_body. position — точка НОГ
    // на полу (y = bob походки; origin модели в ногах, у origin-центри-
    // рованных моделей y_offset всё равно ставит пол в pos.y); yaw — куда
    // смотрит (к прицелу, модель лицом +Z, РАДИАНЫ — контракт 7.6);
    // scale (этап 7.6, вместо squash) — vec3-подгон ЛЮБОЙ модели под капсулу:
    // App считает fit = рост_капсулы/рост_модели и кладёт (fit, fit*crouch,
    // fit); модель 1.7 м в ногах → (1, crouch, 1) — как прежде.
    // model == nullptr → прежний бокс-силуэт капсулы (совместимость без ассетов).
    struct HeroVisual {
        const GlbModel* model = nullptr;
        glm::vec3 position{0.0f};
        float yaw = 0.0f;
        glm::vec3 scale{1.0f};
    };
    void set_hero(const HeroVisual& hero);

    // aspect — отношение сторон окна; assets_root — каталог ассетов;
    // zone — данные мира (габарит земли, пропы, дома).
    bool init(float aspect, const std::filesystem::path& assets_root,
              const Zone* zone);
    void shutdown();
    void resize(std::size_t width, std::size_t height);

    // Один кадр сцены: земля, дома (Diablo-скрытие), пропы/лут, дропы,
    // подсветка обыскиваемого, скелеты с HP-полосками, герой.
    void draw(const glm::mat4& hero_matrix, const Zone* zone);

    // Этап 6: сет врагов/манекенов на кадр ( App зовёт ПЕРЕД draw() —
    // рисуются внутри кадра после пропов). hp01 — 0..1, alive — мёртвых
    // можно передавать (полоска красится по hp в любом случае).
    // hovered_index (этап 7.2) — скелет под курсором: у него ХП-полоска
    // видна ВСЕГДА (даже полное здоровье); -1 — курсор ни на ком.
    void set_skeletons(const Skeleton* skeletons, const float* hp01,
                       const bool* alive, int count, int hovered_index = -1);

    // Этап 6: кости-дроп на местах смертей (модель skull01 из ассетов).
    void set_drops(const glm::vec3* positions, int count);

    // Этап 7.1: подсветка ближайшей обыскиваемой точки лута (E-подсказка:
    // яркая «тарелка» на полу под сундуком/трупом). nullptr — снять.
    void set_loot_hint(const glm::vec3* pos);

    // Этап 7.2: инвентарь-оверлей поверх сцены (I): сетка 6×5, руки, сумка,
    // предметы — 2D-иконками PNG из каталога (спрайт с альфой), бар
    // количества — заполнение полоска внизу ячейки (текст — этап 9);
    // нет иконки — цветовой фолбэк этапа 7. Подсветка ячейки под курсором,
    // стак «в руке мыши» у курсора. mouse — px от левого ВЕРХНЕГО угла окна.
    void draw_inventory_overlay(const Inventory& inv, const ItemStack& cursor,
                                float mouse_x, float mouse_y,
                                std::size_t win_w, std::size_t win_h);

    // Этап 4+6: HUD героя — полоски HP (красная) и стамины (жёлтая;
    // красная в фазе «выдохся») в левом нижнем углу окна.
    // Этап 7.8: шкалы рисуются в НОМИНАЛЬНОМ масштабе (полная ширина =
    // базовый максимум); значения — доли базы: hp01 — текущее HP,
    // hp_max01 — эффективный максимум (кап с дебаффами смертей), для
    // стамины так же. Хвост [hp_max01..1] — «недоступное» дебаффом
    // место — подсвечивается ОТДЕЛЬНЫМ цветом (пепел проклятия), игрок
    // видит, сколько шкалы съели смерти. Дебаффов нет → хвост нулевой,
    // кадр неотличим от прежнего.
    void draw_hud(float hp01, float hp_max01, float stamina01,
                  float stamina_max01, bool exhausted,
                  std::size_t win_w, std::size_t win_h);

    // Этап 7.3: ХП-бары врагов/манекенов — теми же unlit-квадами и ЦВЕТАМИ,
    // что draw_hud (фон 0.12/0.08/0.07 + красное заполнение 0.55/0.13/0.10
    // от левого края), над головой в экранных координатах. Вызывается App'ом
    // ПОСЛЕ draw() — отдельным 2D-проходом, как draw_hud. Видимость — как
    // в 7.2: наведённый скелет всегда, раненый и без наведения.
    void draw_skeleton_hp(std::size_t win_w, std::size_t win_h);

    // Этап 7.4: тосты подбора — лента плашек в ПРАВОМ ВЕРХНЕМ углу окна
    // (левая часть — панель инвентаря, левый низ — HUD героя): тёмный фон
    // в стиле HUD, слева цветовая ПОЛУСКА предмета каталога, PNG-иконка
    // (спрайт 7.2; нет файла — цветовой фолбэк), бар заполнения стака.
    // Предмет «подписан» цветом/иконкой, количество — баром (текст —
    // этап 9). Затухание — alpha-кривая PickupFeed::alpha_for (fade-in →
    // плато → fade-out). Вызывается App'ом ПОСЛЕ draw_hud/draw_skeleton_hp
    // и ДО инвентарь-оверлея (модальная панель поверх всего).
    void draw_pickup_toasts(const PickupFeed& feed, std::size_t win_w,
                            std::size_t win_h);

    Camera& camera() { return camera_; }

    // Пул мешей этапа 3: зона просит префабы по имени — App грузит их
    // через пул сцены (один кэш на процесс, GL-контекст уже создан).
    MeshPool& mesh_pool() { return mesh_pool_; }

private:
    // Компиляция шейдера с логом; 0 при ошибке (как в DebugRender этапа 0).
    unsigned compile_shader(unsigned type, const char* src);

    // UI-шейдер этапа 7: unlit-квад по u_color (без света/тумана).
    bool init_ui_program();
    // Квад в ортокоординатах окна: тот же VAO куба, модель translate+scale.
    void draw_ui_quad(const glm::mat4& proj, float x, float y, float w, float h,
                      const glm::vec3& color);

    // Этап 7.4: то же, но с АЛЬФОЙ (uniform u_alpha; blending держит
    // вызывающий). После каждого вызова alpha восстанавливается в 1.0 —
    // непрозрачные квады HUD/оверлея (draw_ui_quad) не задеть.
    void draw_ui_quad_alpha(const glm::mat4& proj, float x, float y,
                            float w, float h, const glm::vec3& color,
                            float alpha);

    // Спрайт-шейдер этапа 7.2: квад с текстурой и АЛЬФОЙ (иконки лута).
    bool init_sprite_program();
    // Текстурованный квад в ортокоординатах окна: свой VAO (pos+uv),
    // blending включается на время вызова. tint — множитель RGBA.
    void draw_ui_sprite(const glm::mat4& proj, float x, float y, float w,
                        float h, unsigned tex, const glm::vec4& tint);

    // Этап 7.2: иконки предметов из assets/icons (PNG каталога items.h).
    // Отсутствующий файл НЕ ошибка: icon_tex_[id] = 0 → оверлей рисует
    // цветовой фолбэк (логика этапа 7 остаётся рабочей без ассетов).
    bool init_item_icons(const std::filesystem::path& assets_root);
    unsigned item_icon(ItemId id) const;

    // GLB-модель в точке (props/скелеты/дропы — один путь: translate →
    // rotateY → scale → y_offset на пол; по частям, текстуры из модели).
    // model == nullptr — бокс-заглушка с тинтом. scale (этап 7.5) — vec3:
    // герою нужно сплющивание по Y (присед), остальным — uniform.
    // Этап 7.6: yaw — РАДИАНЫ вокруг Y (atan2-математика вызывающих;
    // пропы зоны в градусах конвертируются в draw_props на границе).
    // texture_tint (этап 7.3) — множитель АЛЬБЕДО ТЕКСТУРНОЙ модели (по
    // умолчанию 1 — прежнее поведение); fallback_tint красит только бокс-заглушку.
    void draw_model_at(const GlbModel* model, const glm::vec3& pos, float yaw,
                       const glm::vec3& fallback_tint,
                       const glm::vec3& scale = glm::vec3(1.0f),
                       const glm::vec3& texture_tint = glm::vec3(1.0f));

    // Отладочная сетка 1×1 м: RGBA 64×64, процедурно (без файлов на диске).
    unsigned make_grid_texture();

    // Проп сцены: GLB + позиция (этап 3: из зоны, не хардкод).
    struct Prop {
        const GlbModel* model = nullptr;  // из MeshPool
        glm::vec3 position{0.0f};
        float yaw = 0.0f;                // поворот вокруг Y
        float scale = 1.0f;                // per-instance масштаб (gdd2 §2.4)
        float y_offset = 0.0f;            // модели origin в центре → ставим на пол
    };
    bool load_zone_props(const Zone& zone, const std::filesystem::path& assets_root);
    void draw_props();

    // Бокс одной стены (фолбэк без кита): скрытая → тёмный стаб 0.5 м,
    // крыша скрыта целиком; обычная — бокс с тинтом цвета стены/крыши.
    void draw_wall_box(const ZoneWall& wall, const glm::vec3& wall_tint,
                       const glm::vec3& roof_tint);

    // Кит-модули домов (3.2.2): GLB-стены/углы/крыша из house.kit_props
    // + стабы скрытых модулей (bld_wall_stub_plain/door). Меши кэшируются
    // в kit_models_ (prefab → GlbModel).
    void draw_house_kit(const ZoneHouse& house);
    void draw_kit_module(const GlbModel* model, const ZoneProp& p);
    const GlbModel* kit_model(const std::string& prefab);
    void draw_zone_houses(const Zone& zone);

    // Куб по модельной матрице с тинтом (герой/стены/крыши — один VAO).
    void draw_box_tinted(const glm::mat4& model, const glm::vec3& tint);
    void draw_ground();

    unsigned program_ = 0;
    unsigned vao_ = 0;
    unsigned vbo_ = 0;
    unsigned ebo_ = 0;
    unsigned ground_vao_ = 0;
    unsigned ground_vbo_ = 0;
    unsigned ground_ebo_ = 0;
    unsigned grid_tex_ = 0;

    MeshPool mesh_pool_;

    // Unlit-программа оверлея/HUD этапа 7.
    unsigned ui_program_ = 0;
    int u_ui_mvp_ = -1;
    int u_ui_color_ = -1;
    int u_ui_alpha_ = -1;   // этап 7.4: fade тостов (в шейдере default 1.0)

    // Спрайт-программа этапа 7.2 (иконки лута в оверлее).
    unsigned sprite_program_ = 0;
    int u_sprite_mvp_ = -1;
    int u_sprite_tint_ = -1;
    int u_sprite_tex_ = -1;
    unsigned sprite_vao_ = 0;
    unsigned sprite_vbo_ = 0;
    unsigned sprite_ebo_ = 0;

    // Текстуры иконок по ItemId (0 = нет → цветовой фолбэк).
    unsigned icon_tex_[static_cast<int>(ItemId::Count)] = {};

    // Uniform-позиции (кэш после линковки).
    int u_mvp_ = -1;
    int u_model_ = -1;
    int u_light_dir_ = -1;
    int u_light_color_ = -1;
    int u_camera_pos_ = -1;
    int u_fog_center_ = -1;
    int u_tint_ = -1;
    int u_fog_color_ = -1;
    int u_fog_density_ = -1;

    std::vector<Prop> props_;

    // ── Этап 6: сет App → кадр ──
    struct SkeletonSlot {
        const GlbModel* model = nullptr;
        glm::vec3 position{0.0f};
        float yaw = 0.0f;
        float hp01 = 1.0f;
        bool alive = true;
        bool hovered = false;   // этап 7.2: курсор на скелете
    };
    std::vector<SkeletonSlot> skeletons_;
    HeroVisual hero_;   // этап 7.5: model == nullptr → бокс-фолбэк в draw()
    std::vector<glm::vec3> drops_;
    glm::vec3 loot_hint_{0.0f};
    bool loot_hint_set_ = false;
    const GlbModel* drop_model_ = nullptr;   // skull01 (дроп-кость)

    std::filesystem::path assets_root_;   // для kit_model lazy-load (3.2.2)
    std::unordered_map<std::string, const GlbModel*> kit_models_;

    Camera camera_;
};

}  // namespace unav
