// Этап 0, smoke-тест: куб Box3D падает на пол, останавливается и ЗАСЫПАЕТ.
// Это контрольная точка «hello world» интеграции из плана (глава 4.1):
// окно не нужно — только консоль. Критерии PASS:
//   1) позиция y уменьшается со временем (куб реально падает);
//   2) |y_конечный − 1.0| < 0.05 (пол-куба на полу при h=1);
//   3) b3Body_IsAwake() == false к последнему шагу (island заснул);
//   4) скорость в конце < 1e-3 м/с.

#include <cmath>
#include <cstdio>

#include "physics_world.h"

int main() {
    using unav::PhysicsWorld;

    PhysicsWorld world;

    // Пол: статический бокс 100×100 м (полуразмеры 50), поверхность на y=0.
    world.create_static_box(0.0f, -10.0f, 0.0f, 50.0f, 10.0f, 50.0f);

    // Куб: полуразмер 1 → остановится на y = 0 + 1 = 1.
    const float half = 1.0f;
    b3BodyId cube = world.create_dynamic_cube(0.0f, 4.0f, 0.0f, half);

    constexpr float dt = 1.0f / 60.0f;
    constexpr int kSubSteps = 4;
    constexpr int kSteps = 90;  // 1.5 с симуляции, как в docs/hello.md

    double y0 = world.position(cube).y;
    double y_prev = y0;
    bool moved_down = false;
    double y_final = y0;
    bool awake_at_end = true;
    float speed_at_end = 1.0f;

    for (int i = 0; i < kSteps; ++i) {
        world.step(dt, kSubSteps);
        double y = world.position(cube).y;
        if (i > 0 && y < y_prev - 1e-6) {
            moved_down = true;
        }
        y_prev = y;

        if (i == kSteps - 1) {
            y_final = y;
            awake_at_end = world.is_awake(cube);
            speed_at_end = b3Body_GetLinearVelocity(cube).y;
        }
        if (i % 15 == 0) {
            std::printf("step %3d: y=%.4f awake=%d\n", i, y, world.is_awake(cube) ? 1 : 0);
        }
    }

    std::printf("final: y=%.4f (expect 1.0), awake=%d (expect 0), vy=%.6f\n",
                y_final, awake_at_end ? 1 : 0, speed_at_end);

    const bool pass = moved_down && std::fabs(y_final - 1.0) < 0.05 &&
                      !awake_at_end && std::fabs(speed_at_end) < 1e-3f;

    if (!pass) {
        std::fprintf(stderr, "physics_smoke: FAIL\n");
        return 1;
    }
    std::printf("physics_smoke: PASS\n");
    return 0;
}
