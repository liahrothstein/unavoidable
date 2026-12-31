// Этап 3: реализация зоны. Ключевое решение — стена дома = ОДИН бокс-хулл
// по габаритам (план §5.2: «не по мешу!»), дверь = отсутствие бокса в
// проёме: сторона с дверью собирается из двух сегментов. Крыша — тоже
// бокс (тонкая плита поверх стен), в физике нужна (projectile/магия
// этапа 5+, и чтобы рейкасты ИИ «видели» дом), в рендере скрывается
// по Diablo-правилу.
//
// Направления в мировых осях (сверено со скриншотом этапа 2):
//   юг = +Z (низ экрана), север = −Z (верх экрана),
//   восток = +X (право экрана), запад = −X (лево экрана).
// Камера: азимут 45°, глаз в квадранте (+X,+Z) — при входе игрока в дом
// скрываем стены, обращённые К КАМЕРЕ: юг (+Z) и восток (+X).

#include "zone.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>

#include "mini_json.h"

namespace unav {

namespace {

// Рамка у входа больше не нужна (ревью 3.1: скрытие по лучу, а не по
// AABB-триггеру); толщина крыши остаётся.

// Толщина крыши в мировых метрах (визуальная плита поверх стен).
constexpr float kRoofThickness = 0.18f;

// ── Кит зданий: факты мешей (замер из GLB, этап 3.2.1) ─────────────────────
// Числа в ЕДИНИЦАХ КОНВЕЙЕРА (модуль вписан в 2-куб); в метры их переводит
// per-house kit_scale (gdd2 §2.4). Замеры после TRS-ротации ноды, пол = 0
// (скрипты/kit_measures.py). kit_scale=2.0 → стена 3.98×2.88 м (план §5.1
// «стена ~4 м, высота ~2.8»), проём двери 1.04×1.96 м — капсула героя
// 0.70×1.70 м проходит стоя с запасом.
constexpr float kKitWallLen     = 1.99f;  // X стены-модуля
constexpr float kKitWallH      = 1.44f;  // Y стены-модуля
constexpr float kKitDoorOpening = 0.52f; // проём двери X 0.76..1.28
constexpr float kKitDoorOffset  = 0.025f; // центр проёма X 1.02 − центр модуля
constexpr float kKitDoorLintel  = 0.98f;  // Y перемычки проёма
constexpr float kKitCornerLen  = 0.46f;  // X углового столба
constexpr float kKitRoofFlatH  = 0.42f;  // Y плоской крыши

// Ветка парсинга «пропа» (props/loot): {prefab, pos:[x,y,z], yaw, scale}.
// scale — per-instance (gdd2 §2.4): конвейер печатает модели в 2-кубе,
// кит зданий собирается в метры масштабом в zone JSON.
bool parse_prop(const mj::Value& v, ZoneProp* out, std::string* err) {
    const mj::Value* prefab = v.find("prefab");
    if (prefab == nullptr) {
        *err = "prop: missing 'prefab'";
        return false;
    }
    out->prefab = prefab->as_string("");
    const mj::Value* pos = v.find("pos");
    if (pos == nullptr || pos->size() != 3) {
        *err = "prop '" + out->prefab + "': 'pos' must be [x,y,z]";
        return false;
    }
    out->pos = glm::vec3(
        static_cast<float>(pos->at(0)->as_number(0.0)),
        static_cast<float>(pos->at(1)->as_number(0.0)),
        static_cast<float>(pos->at(2)->as_number(0.0)));
    out->yaw = static_cast<float>(v.find("yaw") != nullptr
        ? v.find("yaw")->as_number(0.0) : 0.0);
    const mj::Value* scale = v.find("scale");
    if (scale != nullptr) {
        const double s = scale->as_number(1.0);
        if (!(s > 0.05 && s < 40.0)) {
            *err = "prop '" + out->prefab + "': 'scale' out of range (0.05..40)";
            return false;
        }
        out->scale = static_cast<float>(s);
    }
    return true;
}

// Парсинг вектора из 3 чисел.
glm::vec3 parse_vec3(const mj::Value& v, const glm::vec3& def) {
    if (v.size() != 3) {
        return def;
    }
    return glm::vec3(
        static_cast<float>(v.at(0)->as_number(def.x)),
        static_cast<float>(v.at(1)->as_number(def.y)),
        static_cast<float>(v.at(2)->as_number(def.z)));
}

// Этап 7: парсинг точки лута — prop-поля + категория/пул/роллы/шанс пусто.
// Опциональные поля с дефолтами: category=container, pool=village,
// rolls=2, empty=0.3 (план §7.2). Невалидные значения — ошибка зоны:
// rolls вне 1..4, empty вне [0..1], незнакомая категория/пул.
bool parse_loot_point(const mj::Value& v, LootPoint* out, std::string* err) {
    // Проп-часть: prefab/pos/yaw — как у обычного пропа.
    const mj::Value* prefab = v.find("prefab");
    if (prefab == nullptr) {
        *err = "loot: missing 'prefab'";
        return false;
    }
    out->prefab = prefab->as_string("");
    const mj::Value* pos = v.find("pos");
    if (pos == nullptr || pos->size() != 3) {
        *err = "loot '" + out->prefab + "': 'pos' must be [x,y,z]";
        return false;
    }
    out->pos = glm::vec3(
        static_cast<float>(pos->at(0)->as_number(0.0)),
        static_cast<float>(pos->at(1)->as_number(0.0)),
        static_cast<float>(pos->at(2)->as_number(0.0)));
    out->yaw = static_cast<float>(v.find("yaw") != nullptr
        ? v.find("yaw")->as_number(0.0) : 0.0);

    // Категория: контейнер / тайник / труп.
    if (const mj::Value* cat = v.find("category")) {
        if (!parse_loot_category(cat->as_string("container"), &out->category)) {
            *err = "loot '" + out->prefab + "': unknown 'category' (use "
                    "container|stash|corpse)";
            return false;
        }
    }
    // Пул ассортимента: деревня / лес (Угодья).
    if (const mj::Value* pool = v.find("pool")) {
        if (!parse_loot_pool(pool->as_string("village"), &out->pool)) {
            *err = "loot '" + out->prefab + "': unknown 'pool' (use "
                    "village|forest)";
            return false;
        }
    }
    // Роллы: 1..4 броска (план §7.2).
    if (const mj::Value* rolls = v.find("rolls")) {
        out->rolls = static_cast<int>(rolls->as_number(2.0));
        if (out->rolls < 1 || out->rolls > 4) {
            *err = "loot '" + out->prefab + "': 'rolls' must be 1..4";
            return false;
        }
    }
    // Шанс пустой точки: 0..1 (план: 20–40%).
    if (const mj::Value* empty = v.find("empty")) {
        out->empty_chance = static_cast<float>(empty->as_number(0.3));
        if (out->empty_chance < 0.0f || out->empty_chance > 1.0f) {
            *err = "loot '" + out->prefab + "': 'empty' must be [0..1]";
            return false;
        }
    }
    return true;
}

// Сторона двери из строки ("S"/"E"/"N"/"W"/"none").
HouseDoor parse_door(const std::string& s) {
    if (s == "S") return HouseDoor::South;
    if (s == "E") return HouseDoor::East;
    if (s == "N") return HouseDoor::North;
    if (s == "W") return HouseDoor::West;
    return HouseDoor::None;
}

}  // namespace

// ── Сборка стен дома ────────────────────────────────────────────────────────

void Zone::build_house_walls(ZoneHouse& house) const {
    house.walls.clear();

    // Локальные оси дома с учётом yaw: u — «ширина» (локальная +X),
    // w — «глубина» (локальная +Z). Поворот вокруг центра дома.
    const float cy = std::cos(glm::radians(house.yaw));
    const float sy = std::sin(glm::radians(house.yaw));
    // Локальный (lx, lz) → мир: поворот вокруг Y на угол a:
    // x' = lx*cos(a) + lz*sin(a), z' = −lx*sin(a) + lz*cos(a)
    // (согласовано с glm::rotate; знаки сверены тестом).
    const auto to_world = [&](float lx, float lz, glm::vec3* out) {
        out->x = house.origin.x + lx * cy + lz * sy;
        out->y = house.origin.y;
        out->z = house.origin.z - lx * sy + lz * cy;
    };

    // ── Помодульная сетка (3.2.2): ЕДИНЫЙ источник геометрии ────────
    // для ФИЗИКИ и ВИЗУАЛА. Баг 3.2/3.2.1: физика — сплошной бокс по
    // half/wall_t из JSON, визуал — модули слотами 2·half/n (модуль
    // 3.98 м при стороне 6.8 м → перекрытия/торчания за углы), проём
    // физики не совпадал с проёмом меша → «коллизия кривая, капсула
    // проходит насквозь». Теперь: n модулей по стороне, сетка
    // mod_len, ЭФФЕКТИВНЫЕ габариты дома = n·mod_len/2 (≠ half из
    // JSON, если half не кратен сетке), каждый модуль — свой OBB
    // (толщина/высота из меша), дверной модуль — два джемба по
    // факту проёма меша (kKitDoorOpening·scale, центр проёма —
    // kKitDoorOffset·scale от центра модуля). Меш двери ставится
    // на ту же позицию → что видно, то и коллизит.
    const float s = house.kit_scale;
    const float mod_len = kKitWallLen * s;      // 3.98 м
    const float mod_h = kKitWallH * s;          // 2.88 м
    const float mod_t = 0.12f * s;              // толщина стены из меша
    const float hy = mod_h / 2.0f;
    house.height = mod_h;   // высота дома = стене из меша (JSON не решает)

    const int n_xs = house.kit_nx > 0 ? house.kit_nx : std::max(
        static_cast<int>(std::round(house.half.x * 2.0f / mod_len)), 1);
    const int n_zs = house.kit_nz > 0 ? house.kit_nz : std::max(
        static_cast<int>(std::round(house.half.y * 2.0f / mod_len)), 1);
    house.kit_nx = n_xs;
    house.kit_nz = n_zs;
    // Эффективные полуразмеры дома: ровно n модулей — сетка без
    // перекрытий и щелей; угловые столбы закрывают стыки сторон.
    const float hx = n_xs * mod_len / 2.0f;
    const float hz = n_zs * mod_len / 2.0f;

    // Слот i-го из n модулей вдоль стороны (локальная координата).
    const auto slot_center = [](int i, int n, float half_len) {
        const float step = (half_len * 2.0f) / static_cast<float>(n);
        return -half_len + step * (static_cast<float>(i) + 0.5f);
    };

    // Физический OBB модуля: центр в (вдоль ux, u·полутолщина) от
    // линии стороны, полуразмеры (вдоль, hy, поперёк).
    const auto push_wall_obb = [&](float along, float half_along,
                                   float lw_lx, float lw_lz,
                                   float ux, float uz, float side_off,
                                   WallFacing facing) {
        ZoneWall w;
        to_world(lw_lx + ux * along + uz * side_off,
                 lw_lz + uz * along - ux * side_off, &w.center);
        w.center.y = house.origin.y + hy;
        w.half = glm::vec3(ux * half_along + std::abs(uz) * mod_t / 2.0f,
                           hy,
                           std::abs(ux) * mod_t / 2.0f + uz * half_along);
        w.yaw = house.yaw;
        w.facing = facing;
        house.walls.push_back(w);
    };

    // Дверные джембы проёма из меша: проём X 0.76..1.28 ед. у двери
    // (ширина 0.52, центр +1.02 → офсет от центра модуля +0.02·scale).
    const float door_open = kKitDoorOpening * s;    // 1.04 м
    const float door_off = kKitDoorOffset * s;      // +0.04 м

    // Стороны: юг lz=+hz, север lz=−hz, восток lx=+hx, запад lx=−hx.
    // Модуль стоит ЦЕНТРОМ на линии стороны (thickness по обе стороны
    // плоскости) — как меш в кит-сборке (mod_t/2 внутрь и наружу).
    struct Side {
        float lx, lz;      // центр линии стороны
        float ux, uz;      // «вдоль»
        int n;             // модулей
        WallFacing facing;
        HouseDoor door;
    };
    const Side sides[4] = {
        {0.0f, +hz, 1.0f, 0.0f, n_xs, WallFacing::South, HouseDoor::South},
        {+hx, 0.0f, 0.0f, 1.0f, n_zs, WallFacing::East, HouseDoor::East},
        {0.0f, -hz, 1.0f, 0.0f, n_xs, WallFacing::North, HouseDoor::North},
        {-hx, 0.0f, 0.0f, 1.0f, n_zs, WallFacing::West, HouseDoor::West},
    };
    const int i_door_x = (n_xs - 1) / 2;   // центральный слот (любое n)
    const int i_door_z = (n_zs - 1) / 2;

    // ── Физика: модуль → OBB; дверной модуль → джембы ───────────────
    for (const Side& sd : sides) {
        const bool is_door_side = house.door == sd.door;
        const int i_door = (sd.ux != 0.0f) ? i_door_x : i_door_z;
        for (int i = 0; i < sd.n; ++i) {
            const float along = slot_center(i, sd.n,
                sd.ux != 0.0f ? hx : hz);
            if (!is_door_side || i != i_door) {
                push_wall_obb(along, mod_len / 2.0f, sd.lx, sd.lz,
                              sd.ux, sd.uz, 0.0f, sd.facing);
                continue;
            }
            // Дверной модуль: джембы [центр−half, проём] и [проём,
            // центр+half] — проём по мешу, физика = видимая дыра.
            const float mod_c = along;              // центр модуля
            const float left = mod_c - mod_len / 2.0f;
            const float right = mod_c + mod_len / 2.0f;
            const float open_c = mod_c + door_off;  // центр проёма
            const float open_l = open_c - door_open / 2.0f;
            const float open_r = open_c + door_open / 2.0f;
            const auto jambe = [&](float a, float b) {
                if (b - a <= 0.10f) {
                    return;
                }
                push_wall_obb((a + b) / 2.0f, (b - a) / 2.0f,
                              sd.lx, sd.lz, sd.ux, sd.uz, 0.0f, sd.facing);
            };
            jambe(left, open_l);
            jambe(open_r, right);
        }
    }

    // ── Кит: ВИЗУАЛ на тех же позициях (что коллизит, то и видно) ──
    const auto add_module = [&](const char* prefab, float along,
                                const Side& sd, float local_yaw_deg) {
        ZoneProp p;
        p.prefab = prefab;
        glm::vec3 wp;
        to_world(sd.lx + sd.ux * along, sd.lz + sd.uz * along, &wp);
        p.pos = wp;
        p.pos.y = house.origin.y;
        p.yaw = house.yaw + local_yaw_deg;
        p.scale = house.kit_scale;
        house.kit_props.push_back(p);
    };
    // Юг: меш без поворота (+X вдоль, «фасад» наружу +Z).
    // Север: 180°. Восток: 270°. Запад: 90° (как 3.2 — поворот в плоскости).
    for (const Side& sd : sides) {
        const bool is_door_side = house.door == sd.door;
        const int i_door = (sd.ux != 0.0f) ? i_door_x : i_door_z;
        const float local_yaw = sd.ux != 0.0f
            ? (sd.facing == WallFacing::South ? 0.0f : 180.0f)
            : (sd.facing == WallFacing::East ? 270.0f : 90.0f);
        for (int i = 0; i < sd.n; ++i) {
            const float along = slot_center(i, sd.n,
                sd.ux != 0.0f ? hx : hz);
            const bool is_door = is_door_side && i == i_door;
            const bool is_window = !is_door && (i % 2) == 1;
            add_module(is_door ? "bld_wall_door"
                               : (is_window ? "bld_wall_window"
                                            : "bld_wall_plain"),
                       along, sd, local_yaw);
        }
    }
    // Углы — столбы bld_corner на четырёх углах периметра.
    {
        const float c_off = kKitCornerLen * s / 2.0f;
        const float eps = mod_len / 2.0f - c_off;   // к линии угла
        struct Corner { float lx, lz; float yaw; };
        const Corner corners[4] = {
            {-hx + eps, hz - eps, 0.0f}, {hx - eps, hz - eps, 90.0f},
            {hx - eps, -hz + eps, 180.0f}, {-hx + eps, -hz + eps, 270.0f},
        };
        for (const Corner& c : corners) {
            ZoneProp p;
            p.prefab = "bld_corner";
            glm::vec3 wp;
            to_world(c.lx, c.lz, &wp);
            p.pos = wp;
            p.pos.y = house.origin.y;
            p.yaw = house.yaw + c.yaw;
            p.scale = house.kit_scale;
            house.kit_props.push_back(p);
        }
    }

    // ── Крыша: физика-бокс + визуал-модули bld_roof_flat ────────────
    ZoneWall roof;
    to_world(0.0f, 0.0f, &roof.center);
    roof.center.y = house.origin.y + house.height + kRoofThickness / 2.0f;
    const float over = 0.25f;
    roof.half = glm::vec3(hx + over, kRoofThickness / 2.0f, hz + over);
    roof.yaw = house.yaw;
    roof.is_roof = true;
    roof.facing = WallFacing::North;   // не используется у крыши
    house.walls.push_back(roof);
    {
        const float roof_h = kKitRoofFlatH * s / 2.0f;
        const float roof_mod_x = kKitWallLen * s;
        const float roof_mod_z = 1.36f * s;
        const int n_rx = std::max(1, static_cast<int>(
            std::round((hx * 2.0f + 0.5f) / roof_mod_x)));
        const int n_rz = std::max(1, static_cast<int>(
            std::round((hz * 2.0f + 0.5f) / roof_mod_z)));
        for (int i = 0; i < n_rx; ++i) {
            for (int j = 0; j < n_rz; ++j) {
                ZoneProp p;
                p.prefab = "bld_roof_flat";
                glm::vec3 wp;
                to_world(slot_center(i, n_rx, hx + 0.25f),
                         slot_center(j, n_rz, hz + 0.25f), &wp);
                p.pos = wp;
                p.pos.y = house.origin.y + house.height + roof_h;
                p.yaw = house.yaw;
                p.scale = house.kit_scale;
                house.kit_props.push_back(p);
            }
        }
    }

    // ── AABB дома по XZ (мировой, учитывает yaw): триггер видимости ──
    // Поворот на 45° даёт |cos|+|sin| ≥ 1 — расширяем по формуле AABB
    // повёрнутого прямоугольника: hx' = hx·|cos| + hz·|sin| и т.д.
    const float ex = hx * std::abs(cy) + hz * std::abs(sy);
    const float ez = hx * std::abs(sy) + hz * std::abs(cy);
    house.aabb_min = glm::vec2(house.origin.x - ex, house.origin.z - ez);
    house.aabb_max = glm::vec2(house.origin.x + ex, house.origin.z + ez);
}

// ── Diablo-правило по перекрытию (ревью 3.1) ────────────────────────────────

namespace {

// Slab-test: пересечение луча (origin + t*dir) с OBB (center, half, yaw).
// Возвращает t входа (0..1 — между героем и камерой), иначе −1.
// Локальные оси OBB: u = (cos yaw, 0, −sin yaw), v = (0,1,0),
// w = (sin yaw, 0, cos yaw) — согласовано с поворотом стен в сборке
// (to_world: x' = lx·cos + lz·sin, z' = −lx·sin + lz·cos).
float ray_obb_t(const glm::vec3& origin, const glm::vec3& dir,
                const glm::vec3& center, const glm::vec3& half, float yaw) {
    const float c = std::cos(glm::radians(yaw));
    const float s = std::sin(glm::radians(yaw));
    const glm::vec3 axes[3] = {
        glm::vec3(c, 0.0f, -s),    // локальная X стены
        glm::vec3(0.0f, 1.0f, 0.0f),  // локальная Y (высота)
        glm::vec3(s, 0.0f, c),     // локальная Z (толщина)
    };
    const glm::vec3 oc = origin - center;
    float t_min = 0.0f;
    float t_max = 1.0f;   // интересует только отрезок герой→камера
    for (int a = 0; a < 3; ++a) {
        const float dir_a = glm::dot(dir, axes[a]);
        const float oc_a = glm::dot(oc, axes[a]);
        const float h = a == 1 ? half.y : (a == 0 ? half.x : half.z);
        if (std::abs(dir_a) < 1e-6f) {
            // Луч параллелен плоскостям слэба: вне диапазона — мимо.
            if (oc_a < -h || oc_a > h) {
                return -1.0f;
            }
            continue;
        }
        float t1 = (-h - oc_a) / dir_a;
        float t2 = (h - oc_a) / dir_a;
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        t_min = std::max(t_min, t1);
        t_max = std::min(t_max, t2);
        if (t_min > t_max) {
            return -1.0f;
        }
    }
    return t_min;   // t входа в пределах отрезка (0..1)
}

}  // namespace

namespace {

// Наружная горизонтальная нормаль стены (world): юг +Z, восток +X,
// север −Z, запад −X в локальных осях дома, повёрнуто yaw'ом дома
// (to_world: x' = lx·c + lz·s, z' = −lx·s + lz·c).
glm::vec3 wall_outward(const ZoneWall& w) {
    const float c = std::cos(glm::radians(w.yaw));
    const float s = std::sin(glm::radians(w.yaw));
    glm::vec3 local(0.0f, 0.0f, 1.0f);
    switch (w.facing) {
        case WallFacing::South: local = glm::vec3(0.0f, 0.0f, 1.0f); break;
        case WallFacing::East:  local = glm::vec3(1.0f, 0.0f, 0.0f); break;
        case WallFacing::North: local = glm::vec3(0.0f, 0.0f, -1.0f); break;
        case WallFacing::West:  local = glm::vec3(-1.0f, 0.0f, 0.0f); break;
    }
    return glm::vec3(local.x * c + local.z * s, 0.0f,
                     -local.x * s + local.z * c);
}

// Герой ВНУТРИ дома (3.2.3): XZ-точка в контуре стен в ЛОКАЛЬНЫХ осях
// дома. Границы — внутренние грани модулей (габарит сетки минус
// полутолщина стены): центр капсулы в дверном проёме стоит НА линии
// стороны — это порог, а не интерьер, фасад с дверью остаётся видимым.
bool hero_inside_house(const ZoneHouse& h, const glm::vec3& p) {
    const float c = std::cos(glm::radians(h.yaw));
    const float s = std::sin(glm::radians(h.yaw));
    const glm::vec3 d = p - h.origin;
    const float lx = d.x * c - d.z * s;   // world → local (обратный поворот)
    const float lz = d.x * s + d.z * c;
    float span_x = 0.0f, span_z = 0.0f, t2 = 0.0f;
    for (const ZoneWall& w : h.walls) {
        if (w.is_roof) {
            continue;
        }
        const glm::vec3 wc = w.center - h.origin;
        const float wlx = wc.x * c - wc.z * s;
        const float wlz = wc.x * s + wc.z * c;
        if (w.facing == WallFacing::South || w.facing == WallFacing::North) {
            span_x = std::max(span_x, std::abs(wlx) + w.half.x);
            t2 = std::max(t2, w.half.z);   // толщина — поперёк стороны
        } else {
            span_z = std::max(span_z, std::abs(wlz) + w.half.z);
            t2 = std::max(t2, w.half.x);
        }
    }
    return std::abs(lx) < span_x - t2 && std::abs(lz) < span_z - t2;
}

}  // namespace

int Zone::update_occlusion(const glm::vec3& hero_pos, const glm::vec3& camera_pos) {
    // Луч ОТ ГЕРОЯ К КАМЕРЕ: стена между ними перекрывает героя в кадре.
    // dir НЕ нормализуем: тогда t=1 — точка камеры, и весь slab-test
    // работает в долях отрезка герой→камера (нормализация требовала бы
    // обратного шкалирования t — на ней и погорел первый вариант:
    // t входа 4.65 «долей» сравнивался с 1.0 и луч «промахивался»).
    const glm::vec3 dir = camera_pos - hero_pos;
    if (glm::length(dir) < 1e-4f) {
        return 0;   // камера в герое (вырожденный кадр) — ничего не скрываем
    }

    int hidden_count = 0;
    for (ZoneHouse& house : houses_) {
        // 3.2.3 (правило юзера): ВНУТРИ дома интерьер открывается ЦЕЛИКОМ.
        // Луч один и тонкий — из центра дома он уходит вверх в крышу, а
        // ближние стены (низ/право экрана) остаются нарисованными и
        // заслоняют комнату. Правило: внутри скрыты ВСЕ стены,
        // развёрнутые наружной нормалью к камере, и вся крыша; дальние
        // (фон интерьера) видны. Снаружи/за домом — прежний луч.
        const bool inside = hero_inside_house(house, hero_pos);
        for (ZoneWall& wall : house.walls) {
            wall.hidden = false;
            const float t = ray_obb_t(hero_pos, dir, wall.center, wall.half,
                                      wall.yaw);
            bool hide = t >= 0.0f && t <= 1.0f;
            if (!hide && inside) {
                hide = wall.is_roof ||
                    glm::dot(wall_outward(wall), camera_pos - wall.center)
                        > 0.0f;
            }
            wall.hidden = hide;
            hidden_count += hide ? 1 : 0;
        }
        // Кит-модули (3.2): рендер стен = GLB, скрытие синхронно с OBB.
        // Модуль относится к стене, если его центр лежит в OBB стены
        // (с запасом полмодуля по вертикали — крыша выше). Модуль вне
        // любой стены (крыша-модули) скрывается, если скрыт OBB-крыша:
        // их зоны совпадают по XZ. Дверной модуль НЕ лежит в OBB джембов
        // (между ними, в проёме) — для него допуск по оси ДЛИНЫ стены
        // расширяется на полпроёма + 0.1·scale: джембы скрыты изнутри →
        // дверь рисуется стабом с проёмом, а не полным мешом.
        const float door_slack = kKitDoorOpening * house.kit_scale / 2.0f
            + 0.1f * house.kit_scale;
        for (ZoneProp& p : house.kit_props) {
            bool p_hidden = false;
            const bool is_door_mod = p.prefab == "bld_wall_door";
            for (const ZoneWall& wall : house.walls) {
                if (!wall.hidden) {
                    continue;
                }
                // Расстояние до плоскости стены (по локальным осям)
                const float c = std::cos(glm::radians(wall.yaw));
                const float s2 = std::sin(glm::radians(wall.yaw));
                const glm::vec3 u(c, 0.0f, -s2);   // вдоль стены
                const glm::vec3 w(s2, 0.0f, c);    // поперёк
                const glm::vec3 d(p.pos - wall.center);
                const float along = glm::dot(d, u);
                const float across = glm::dot(d, w);
                // Длинная ось стены получает дверной допуск (у south/
                // north это X, у east/west — Z; определяем по тому,
                // какой полуразмер больше).
                const float slack_long = is_door_mod ? door_slack : 0.05f;
                const float h_along = wall.half.x + 0.05f +
                    (wall.half.x >= wall.half.z ? slack_long - 0.05f : 0.0f);
                const float h_across = wall.half.z + 0.05f +
                    (wall.half.z > wall.half.x ? slack_long - 0.05f : 0.0f);
                const float dy = std::abs(d.y);
                const float h_y = wall.half.y + 1.2f * house.kit_scale;
                p_hidden = p_hidden ||
                    (std::abs(along) <= h_along &&
                     std::abs(across) <= h_across &&
                     dy <= h_y);
            }
            p.hidden_kit = p_hidden;
        }
    }
    return hidden_count;
}

void Zone::clear_occlusion() {
    for (ZoneHouse& house : houses_) {
        for (ZoneWall& wall : house.walls) {
            wall.hidden = false;
        }
        for (ZoneProp& p : house.kit_props) {
            p.hidden_kit = false;
        }
    }
}

// ── Парсинг зоны ────────────────────────────────────────────────────────────

const ZoneSpawn* Zone::spawn(const std::string& want_name) const {
    for (const ZoneSpawn& s : spawns_) {
        if (s.name == want_name) {
            return &s;
        }
    }
    return nullptr;
}

std::unique_ptr<Zone> Zone::load(const std::filesystem::path& json_path) {
    std::ifstream f(json_path, std::ios::binary);
    if (!f) {
        std::fprintf(stderr, "unavoidable: zone: cannot open %s\n",
                     json_path.string().c_str());
        return nullptr;
    }
    std::stringstream buf;
    buf << f.rdbuf();
    const std::string text = buf.str();

    std::string err;
    std::unique_ptr<mj::Value> root = mj::parse(text, &err);
    if (root == nullptr) {
        std::fprintf(stderr, "unavoidable: zone %s: JSON error: %s\n",
                     json_path.string().c_str(), err.c_str());
        return nullptr;
    }

    auto zone = std::make_unique<Zone>();
    zone->name_ = root->find("name") != nullptr
        ? root->find("name")->as_string("zone") : "zone";
    if (const mj::Value* g = root->find("ground")) {
        if (const mj::Value* h = g->find("half")) {
            zone->ground_half_ = static_cast<float>(h->as_number(30.0));
        }
    }

    if (const mj::Value* arr = root->find("props")) {
        for (std::size_t i = 0; i < arr->size(); ++i) {
            ZoneProp prop;
            if (!parse_prop(*arr->at(i), &prop, &err)) {
                std::fprintf(stderr, "unavoidable: zone %s: props[%zu]: %s\n",
                             zone->name_.c_str(), i, err.c_str());
                return nullptr;
            }
            zone->props_.push_back(std::move(prop));
        }
    }
    if (const mj::Value* arr = root->find("loot")) {
        for (std::size_t i = 0; i < arr->size(); ++i) {
            LootPoint point;   // этап 7: категория/пул/роллы — см. parse_loot_point
            if (!parse_loot_point(*arr->at(i), &point, &err)) {
                std::fprintf(stderr, "unavoidable: zone %s: loot[%zu]: %s\n",
                             zone->name_.c_str(), i, err.c_str());
                return nullptr;
            }
            zone->loot_.push_back(std::move(point));
        }
    }
    if (const mj::Value* arr = root->find("spawns")) {
        for (std::size_t i = 0; i < arr->size(); ++i) {
            const mj::Value& v = *arr->at(i);
            const mj::Value* nm = v.find("name");
            const mj::Value* pos = v.find("pos");
            if (nm == nullptr || pos == nullptr || pos->size() != 3) {
                std::fprintf(stderr, "unavoidable: zone %s: spawns[%zu]: "
                                     "'name' and 'pos'[3] required\n",
                             zone->name_.c_str(), i);
                return nullptr;
            }
            ZoneSpawn s;
            s.name = nm->as_string("");
            s.pos = parse_vec3(*pos, glm::vec3(0.0f, 4.0f, 0.0f));
            zone->spawns_.push_back(std::move(s));
        }
    }
    if (const mj::Value* arr = root->find("houses")) {
        for (std::size_t i = 0; i < arr->size(); ++i) {
            const mj::Value& v = *arr->at(i);
            ZoneHouse house;
            const mj::Value* nm = v.find("name");
            if (nm != nullptr) house.name = nm->as_string("house");
            const mj::Value* pos = v.find("pos");
            if (pos == nullptr || pos->size() != 3) {
                std::fprintf(stderr, "unavoidable: zone %s: houses[%zu]: "
                                     "'pos' must be [x,y,z]\n",
                             zone->name_.c_str(), i);
                return nullptr;
            }
            house.origin = parse_vec3(*pos, glm::vec3(0.0f));
            house.origin.y = 0.0f;   // дом стоит на полу независимо от JSON
            const mj::Value* half = v.find("half");
            if (half == nullptr || half->size() != 2) {
                std::fprintf(stderr, "unavoidable: zone %s: houses[%zu]: "
                                     "'half' must be [hx,hz]\n",
                             zone->name_.c_str(), i);
                return nullptr;
            }
            house.half = glm::vec2(
                static_cast<float>(half->at(0)->as_number(3.0)),
                static_cast<float>(half->at(1)->as_number(3.0)));
            house.height = static_cast<float>(
                v.find("height") != nullptr ? v.find("height")->as_number(2.6) : 2.6);
            house.wall_t = static_cast<float>(
                v.find("wall_t") != nullptr ? v.find("wall_t")->as_number(0.3) : 0.3);
            house.door_w = static_cast<float>(
                v.find("door_w") != nullptr ? v.find("door_w")->as_number(0.0) : 0.0);
            // kit {nx, nz} (3.2.2): сетка модулей стены явно; 0 —
            // расчёт из half (round(2·half/mod_len)). Физика и визуал
            // строятся по одной этой сетке.
            if (const mj::Value* kit = v.find("kit")) {
                const mj::Value* nx = kit->find("nx");
                const mj::Value* nz = kit->find("nz");
                if (nx != nullptr) {
                    house.kit_nx = static_cast<int>(nx->as_number(0));
                }
                if (nz != nullptr) {
                    house.kit_nz = static_cast<int>(nz->as_number(0));
                }
                if (const mj::Value* ks = kit->find("scale")) {
                    house.kit_scale = static_cast<float>(ks->as_number(2.0));
                }
            }
            house.yaw = static_cast<float>(
                v.find("yaw") != nullptr ? v.find("yaw")->as_number(0.0) : 0.0);
            if (v.find("door") != nullptr) {
                house.door = parse_door(v.find("door")->as_string("S"));
            } else {
                house.door = HouseDoor::South;
            }
            if (const mj::Value* wc = v.find("wall_color")) {
                house.wall_color = parse_vec3(*wc, house.wall_color);
            }
            if (const mj::Value* rc = v.find("roof_color")) {
                house.roof_color = parse_vec3(*rc, house.roof_color);
            }
            if (house.height < 0.5f || house.half.x < 0.3f ||
                house.half.y < 0.3f) {
                std::fprintf(stderr, "unavoidable: zone %s: houses[%zu]: "
                                     "height >= 0.5 and half >= 0.3 required\n",
                             zone->name_.c_str(), i);
                return nullptr;
            }
            zone->build_house_walls(house);
            zone->houses_.push_back(std::move(house));
        }
    }

    std::printf("unavoidable: zone '%s': %zu props, %zu houses, %zu loot, "
                "%zu spawns, ground half=%.1f\n",
                zone->name_.c_str(), zone->props_.size(), zone->houses_.size(),
                zone->loot_.size(), zone->spawns_.size(), zone->ground_half_);
    return zone;
}

}  // namespace unav
