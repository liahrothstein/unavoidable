// Этап 0: реализация обёртки Box3D. Проверено по include/box3d/box3d.h v0.1.0:
//  * b3DefaultWorldDef() — инициализация структуры (в C нет конструкторов);
//  * b3Pos — алиас b3Vec3 (float) в дефолтной одинарной точности; double
//    он становится только при BOX3D_DOUBLE_PRECISION (мы её не включаем),
//    поэтому никаких кастов к double при записи координат;
//  * shapeDef.baseMaterial.friction — материал в форме, не в теле;
//  * density = 0 у статичных тел по умолчанию — так и надо.

#include "physics_world.h"

#include <cstdio>

#include <glm/glm.hpp>   // glm::radians (core)

namespace unav {

PhysicsWorld::PhysicsWorld() {
    b3WorldDef def = b3DefaultWorldDef();
    // Составные литерали (T){...} — C-расширение: MSVC их не компилирует,
    // поэтому простые field-присваивания. +Y вверх, метры/сек².
    def.gravity.x = 0.0f;
    def.gravity.y = -10.0f;
    def.gravity.z = 0.0f;
    world_ = b3CreateWorld(&def);
}

PhysicsWorld::~PhysicsWorld() {
    if (b3World_IsValid(world_)) {
        b3DestroyWorld(world_);
    }
}

void PhysicsWorld::step(float dt, int sub_steps) {
    b3World_Step(world_, dt, sub_steps);
}

b3BodyId PhysicsWorld::create_static_box(float cx, float cy, float cz,
                                         float hx, float hy, float hz) {
    b3BodyDef def = b3DefaultBodyDef();  // static по умолчанию
    // b3Pos = b3Vec3 (float) в одинарной точности: присваиваем напрямую.
    def.position.x = cx;
    def.position.y = cy;
    def.position.z = cz;
    b3BodyId body = b3CreateBody(world_, &def);

    // b3MakeBoxHull принимает ПОЛУразмеры: пол 100×100 м → hx=hz=50.
    b3BoxHull box = b3MakeBoxHull(hx, hy, hz);
    b3ShapeDef shape_def = b3DefaultShapeDef();
    b3CreateHullShape(body, &shape_def, &box.base);
    return body;
}

b3BodyId PhysicsWorld::create_static_box_rot(float cx, float cy, float cz,
                                             float hx, float hy, float hz,
                                             float yaw_deg) {
    // Как create_static_box, но тело повёрнуто вокруг +Y: хулл задаётся в
    // локальных осях (как и рендерная модельная матрица дома), кватернион —
    // правое вращение, та же конвенция, что у glm::rotate (проверено
    // соответствием матриц поворота вокруг Y).
    b3BodyDef def = b3DefaultBodyDef();
    def.position.x = cx;
    def.position.y = cy;
    def.position.z = cz;
    const float r = glm::radians(yaw_deg);
    def.rotation = b3MakeQuatFromAxisAngle(b3Vec3_axisY, r);
    b3BodyId body = b3CreateBody(world_, &def);

    b3BoxHull box = b3MakeBoxHull(hx, hy, hz);
    b3ShapeDef shape_def = b3DefaultShapeDef();
    b3CreateHullShape(body, &shape_def, &box.base);
    return body;
}

b3BodyId PhysicsWorld::create_dynamic_cube(float cx, float cy, float cz, float h) {
    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_dynamicBody;  // без этого тело не будет реагировать на гравитацию
    def.position.x = cx;
    def.position.y = cy;
    def.position.z = cz;
    b3BodyId body = b3CreateBody(world_, &def);

    b3BoxHull box = b3MakeCubeHull(h);
    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.density = 1.0f;               // динамичное тело требует ненулевую плотность
    shape_def.baseMaterial.friction = 0.3f;
    b3CreateHullShape(body, &shape_def, &box.base);
    return body;
}

b3BodyId PhysicsWorld::create_dynamic_capsule(float cx, float cy, float cz) {
    // Капсула игрока (player.cpp: центр y≈0.85 над полом, центр1/2
    // на ±0.5, радиус 0.35) — для тест-мира «игрок стоит в N метрах».
    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_dynamicBody;
    def.position.x = cx;
    def.position.y = cy;
    def.position.z = cz;
    def.motionLocks.angularX = true;
    def.motionLocks.angularY = true;
    def.motionLocks.angularZ = true;
    b3BodyId body = b3CreateBody(world_, &def);
    if (!b3Body_IsValid(body)) {
        return body;
    }

    b3Capsule capsule{};
    capsule.center1 = b3Vec3{0.0f, 0.5f, 0.0f};
    capsule.center2 = b3Vec3{0.0f, -0.5f, 0.0f};
    capsule.radius = 0.35f;
    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.density = 1.0f;
    b3CreateCapsuleShape(body, &shape_def, &capsule);
    return body;
}

}  // namespace unav
