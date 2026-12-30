// Этап 3: реализация сборки физики зоны. Комментарии по решениям — в
// zone_build.h; здесь — только механика.

#include "zone_build.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace unav {

// Мелкий декор ниже этого размера (метры, max-габарит AABB) коллизии не
// получает: игрок перешагивает черепа/траву, Box3D не считает их вовсе.
// 1.0 м отсекает черепа/свечи/грибы и оставляет валуны/гробы/саркофаги.
constexpr float kBlockerMinSize = 1.0f;

void build_zone_physics(const Zone& zone, PhysicsWorld& world) {
    // Пол: плита по габариту поляны (толщина 1 м, верх в y=0).
    const float half = zone.ground_half();
    world.create_static_box(0.0f, -0.5f, 0.0f, half, 0.5f, half);

    // Невидимый периметр (Diablo-правило этапа 2.2): упасть с края
    // поляны нельзя. Высота 4 м — «снаряды» будущих этапов не перелетят.
    // Длина стены = сторона + 2 толщины — углы перекрываются без щелей.
    constexpr float kWallH = 4.0f;
    constexpr float kWallHalf = 0.5f;
    const float wall_cy = -0.5f + kWallH / 2.0f;
    const float edge = half + kWallHalf;
    const float wall_half_len = half + kWallHalf;
    world.create_static_box(0.0f, wall_cy, -edge, wall_half_len, kWallH / 2.0f, kWallHalf);
    world.create_static_box(0.0f, wall_cy, +edge, wall_half_len, kWallH / 2.0f, kWallHalf);
    world.create_static_box(-edge, wall_cy, 0.0f, kWallHalf, kWallH / 2.0f, wall_half_len);
    world.create_static_box(+edge, wall_cy, 0.0f, kWallHalf, kWallH / 2.0f, wall_half_len);

    // Дома: стены и крыши — повёрнутые боксы (yaw дома). Физика видит ВСЁ:
    // Diablo-скрытие — чисто рендерная фича (план §5.2: «коллизии,
    // рейкасты ИИ и хитбоксы продолжают видеть стены»).
    for (const ZoneHouse& house : zone.houses()) {
        for (const ZoneWall& wall : house.walls) {
            world.create_static_box_rot(wall.center.x, wall.center.y, wall.center.z,
                                        wall.half.x, wall.half.y, wall.half.z,
                                        wall.yaw);
        }
    }
}

void build_zone_blockers(const Zone& zone, PhysicsWorld& world,
                         const PropCollider* (*bounds_of)(void* ctx,
                                                          const std::string& prefab),
                         void* ctx) {
    // Пропы-блокеры: бокс по AABB GLB. AABB — из bounds документа:
    // габариты модели конвейера = её мировые размеры (нода scale=1,
    // аудит этапа 0.5). Мелкий декор (max-габарит < 1 м) пропускаем.
    for (const ZoneProp& prop : zone.props()) {
        const PropCollider* col = bounds_of(ctx, prop.prefab);
        if (col == nullptr) {
            continue;   // ассета нет — нечего и блокировать
        }
        const glm::vec3 size = col->bounds_max - col->bounds_min;
        const float max_dim = std::max(std::max(size.x, size.y), size.z);
        if (max_dim < kBlockerMinSize) {
            continue;   // мелкий декор: перешагивается, без хулла
        }
        // Хулл по габариту. РЕНДЕР ставит модель на пол через
        // y_offset = -bounds_min.y (scene_render.cpp): в prop-локали
        // модель занимает [pos.y, pos.y + H]. Физика ОБЯЗАНА совпадать,
        // иначе валун «утоплен»: старая формула центра (min+max)/2
        // держала вершину boulder01 на 0.75 м вместо 1.49 — луч
        // выстрела (y=1.0) летел НАД камнем, укрытие не работало
        // (ревью: «лучник бьёт за камнем»).
        const float cx = prop.pos.x;
        const float cy = prop.pos.y + size.y / 2.0f;
        const float cz = prop.pos.z;
        world.create_static_box_rot(cx, cy, cz,
                                    size.x / 2.0f, size.y / 2.0f, size.z / 2.0f,
                                    prop.yaw);
    }
}

}  // namespace unav
