#pragma once
// Этап 2.2: управляемый персонаж в духе Diablo. Капсула Box3D (без вращения —
// motion locks), WASD camera-relative (W — «вверх экрана» относительно
// взгляда камеры, базис передаётся параметром: Player не знает про класс
// Camera, тесты остаются синтетическими), спринт Shift, присед LCtrl для
// стелса. Прыжков нет — мир замкнут невидимыми стенами, упасть нельзя.
//
// Присед — не скейл, а честная вторая капсула (r=0.35, рост 1.1 м): скейл
// в физике меняет инерцию и ведёт к туннелям, а пересоздание шейпа с
// телепортом центра вниз на (рост_стоя − рост_присед)/2 держит ноги на
// полу. Вставание — через overlap-запрос «есть ли место» (над головой
// может быть потолок — тогда сидим, пока игрок сам не отойдёт).
//
// Логика отделена от App: App владеет Player, но не знает про tuning;
// все «ручки ощущений» (скорости, время разгона) — в PlayerTuning.

#include <box3d/box3d.h>

#include <glm/glm.hpp>

#include "input.h"
#include "physics_world.h"

namespace unav {

struct PlayerTuning {
    // Геометрия капсулы (метры): высота = 2*(half_height + radius).
    float radius = 0.35f;         // радиус полусфер (одинаковый у обеих капсул)
    float stand_half_height = 0.50f;  // стоя: центр полусфер от центра тела
    float crouch_half_height = 0.20f; // присед: рост 2*(0.20+0.35)=1.1 м
    // Ощущение движения (GDD: ходьба ~4.5 м/с; бег — потом со стаминой).
    float walk_speed = 4.5f;      // целевая скорость ходьбы, м/с
    float sprint_speed = 7.0f;    // целевая скорость бега, м/с
    float crouch_speed = 2.2f;    // присед-стелс: медленно и тихо, м/с
    float accel_tau = 0.08f;      // время разгона/торможения, с
    float grounded_skin = 0.15f;  // рейкаст вниз: запас за ногами
};

class Player {
public:
    // Создать тело в физическом мире (спавн — над полом, падение с высоты).
    // Вызывать один раз после создания статики. false — если Box3D отказал.
    bool init(PhysicsWorld& world, const glm::vec3& spawn);

    // Один фиксированный шаг: чтение ввода → управление скоростью.
    // cam_forward_xz / cam_right_xz — базис камеры на земле (unit, y=0):
    // WASD интерпретируется относительно взгляда, не мировых осей.
    // Вызывать ПЕРЕД PhysicsWorld::step (пишем скорость, потом мир считает).
    void fixed_update(const InputState& in, PhysicsWorld& world,
                      const glm::vec3& cam_forward_xz,
                      const glm::vec3& cam_right_xz, float dt);

    // Тело для рендера/тестов; валидность проверяет init().
    b3BodyId body() const { return body_; }

    // Позиция центра тела для модельной матрицы.
    glm::vec3 render_position() const;
    // Габариты визуального бокса-заглушки: capsule r=0.35 → 0.7×рост×0.7.
    glm::vec3 render_half_extents() const;

    bool grounded() const { return grounded_; }
    bool crouching() const { return crouching_; }
    const PlayerTuning& tuning() const { return tune_; }

    // Полный рост капсулы (метры) — общий случай для стоя/приседа.
    float current_height() const;

private:
    // Рейкаст вниз из центра: до ног + grounded_skin.
    bool check_grounded(PhysicsWorld& world) const;

    // Сменить капсулу (стоя ↔ присед): разрушить шейп, создать новый,
    // телепортировать центр так, чтобы ноги остались на месте. return —
    // удалось ли (false только если Box3D отверг шейп).
    bool rebuild_capsule(PhysicsWorld& world, bool crouch);

    // Есть ли над головой место, чтобы встать (overlap стоячей капсулы
    // с миром, исключая собственный шейп). true — вставать можно.
    bool can_stand(PhysicsWorld& world) const;

    PlayerTuning tune_{};
    b3BodyId body_ = {};
    b3ShapeId capsule_shape_ = {};
    bool grounded_ = false;
    bool crouching_ = false;
};

}  // namespace unav
