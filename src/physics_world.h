#pragma once
// Этап 0: тонкая обёртка над Box3D v0.1.0 (C API, b3*-хэндлы).
// Соглашения движка, важные для проекта (docs/hello.md + box3d.h v0.1.0):
//   * +Y — вверх, гравитация по умолчанию {0, -10, 0};
//   * тела — непрозрачные b3BodyId, передаются по значению;
//   * b3MakeBoxHull принимает ПОЛУразмеры (half extents);
//   * фиксированный шаг 1/60 с + 4 подшага;
//   * bodyDef.position имеет тип b3Pos (= b3Vec3 в одинарной точности;
//     double — только при BOX3D_DOUBLE_PRECISION) — отличие от hello.md.

#include <box3d/box3d.h>

namespace unav {

class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Один шаг фиксированной симуляции. dt всегда kFixedDt из App.
    void step(float dt, int sub_steps);

    // Статичный бокс-хулл (пол, стены). Координаты центра — метры.
    b3BodyId create_static_box(float cx, float cy, float cz,
                               float hx, float hy, float hz);

    // Статичный бокс с поворотом вокруг Y (стены повёрнутых домов, этап 3).
    // half — полуразмеры в ЛОКАЛЬНЫХ осях тела (поворот применяется к хуллу).
    b3BodyId create_static_box_rot(float cx, float cy, float cz,
                                   float hx, float hy, float hz, float yaw_deg);

    // Динамический куб для smoke-теста (полуразмер h, плотность 1).
    b3BodyId create_dynamic_cube(float cx, float cy, float cz, float h);

    // Динамическая КАПСУЛА как у игрока (радиус 0.35, полувысота
    // 0.5): тест-мир этапа 6 кладёт её как «игрока» — регрессия
    // «враги не бьют» жила именно в ней: луч выстрела упирался в
    // капсулу и считал её препятствием. API для тестов, не для гейма.
    b3BodyId create_dynamic_capsule(float cx, float cy, float cz);

    b3Pos position(b3BodyId body) const { return b3Body_GetPosition(body); }
    bool is_awake(b3BodyId body) const { return b3Body_IsAwake(body); }

    b3WorldId world() const { return world_; }

private:
    b3WorldId world_;
};

}  // namespace unav
