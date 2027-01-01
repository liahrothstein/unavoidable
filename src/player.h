#pragma once
// Этап 2.2: управляемый персонаж в духе Diablo. Капсула Box3D (без вращения —
// motion locks), WASD camera-relative (W — «вверх экрана» относительно
// взгляда камеры, базис передаётся параметром: Player не знает про класс
// Camera, тесты остаются синтетическими), спринт Shift, присед LCtrl для
// стелса. Прыжков нет — мир замкнут невидимыми стенами, упасть нельзя.
// Этап 7.5: модель героя (hero_body) — «куда смотрит» и «идёт»: facing_yaw
// к прицелу (курсор) и bob походки синусом (чистая логика, тест 7).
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

#include "combat.h"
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
    // Стамина (этап 4, GDD §1: методичность — бег «заслушенный», не
    // бесконечный). Значения — стартовые тюнинг-константы.
    // 4.2: спринт высаживает бак ДО НУЛЯ; на нуле латчится exhausted —
    // красная фаза с медленным регеном. 4.2.2 (юзер: «красная до
    // примерно середины, потом опять жёлтая и можно бегать снова»):
    // фаза гаснет на stamina_resume = СЕРЕДИНА шкалы — не на полном
    // баке. Частичная трата — обычные регены.
    float stamina_max = 100.0f;        // полный бак, у.е.
    float stamina_sprint_drain = 20.0f;  // трата при спринте, /с (5 с бега)
    float stamina_regen_idle = 15.0f;  // покой/присед-отдых, /с
    float stamina_regen_walk = 8.0f;  // ходьба/присед-шаг, /с
    float stamina_regen_idle_exhausted = 5.0f;   // красная фаза: покой, /с
    float stamina_regen_walk_exhausted = 3.0f;   // красная фаза: ходьба, /с
    float stamina_resume = 50.0f;  // выдох снят: середина шкалы, спринт снова
    // Атаки (этап 5, GDD §5): лёгкая/тяжёлая. Тяжёлая — дольше замах и
    // откат, дороже и больнее, ОТБРАСЫВАЕТ (GDD §5.1-5.2). Больше урона
    // ради меньшей скорости — то самое «тяжёлое и медленное».
    WeaponProfile attack_light{
        0.12f,   // windup
        0.28f,   // recovery
        10.0f,   // stamina_cost
        1.7f,    // range
        20.0f,   // damage
        2.5f,    // kick (лёгкий — только пощёчина)
    };
    WeaponProfile attack_heavy{
        0.35f,   // windup: выраженный замах
        0.65f,   // recovery: поплатись таймингом
        25.0f,   // stamina_cost
        2.1f,    // range чуть дальше
        50.0f,   // damage: х2.5
        6.0f,    // kick: отброс (GDD §5.1)
    };
    // Движение в фазах удара: НАМЕРЕННО медленнее ходьбы — замах
    // «прощупать» шагом можно, спам-рывок сквозь строй — нет.
    float attack_move_factor = 0.45f;
    // Этап 7.5 (план §6.1 «bob синусом»): амплитуда покачивания модели
    // при ходьбе (м) и длина полного цикла шагов (м) — фаза набирается
    // пройденными метрами: стоит на месте = качания нет.
    float bob_amplitude = 0.03f;
    float bob_stride = 1.9f;
};

class Player {
public:
    // Создать тело в физическом мире (спавн — над полом, падение с высоты).
    // Вызывать один раз после создания статики. false — если Box3D отказал.
    bool init(PhysicsWorld& world, const glm::vec3& spawn);

    // Один фиксированный шаг: чтение ввода → управление скоростью.
    // cam_forward_xz / cam_right_xz — базис камеры на земле (unit, y=0):
    // WASD интерпретируется относительно взгляда, не мировых осей.
    // aim_dir — направление удара (курсор в мир, App рейкастит):
    // игрок ДЕРЖИТ его всё время, бьёт по нему в момент страйка.
    // Вызывать ПЕРЕД PhysicsWorld::step (пишем скорость, потом мир считает).
    void fixed_update(const InputState& in, PhysicsWorld& world,
                      const glm::vec3& cam_forward_xz,
                      const glm::vec3& cam_right_xz,
                      const glm::vec3& aim_dir, float dt);

    // Тело для рендера/тестов; валидность проверяет init().
    b3BodyId body() const { return body_; }

    // Позиция центра тела для модельной матрицы.
    glm::vec3 render_position() const;
    // Габариты визуального бокса-заглушки: capsule r=0.35 → 0.7×рост×0.7.
    glm::vec3 render_half_extents() const;

    bool grounded() const { return grounded_; }
    bool crouching() const { return crouching_; }
    const PlayerTuning& tuning() const { return tune_; }
    // Стамина (этап 4): 0..stamina_max. HUD-полоска (этап 4, не 9:
    // юзер попросил видеть, что с баком происходит).
    float stamina() const { return stamina_; }
    // «Выдохся» (4.2): бак был высажен в ноль — красная фаза HUD,
    // медленный реген. 4.2.2: гаснет на stamina_resume (середина
    // шкалы) — оттуда спринт снова доступен. HUD красит полоску
    // красным, App пишет в заголовок окна.
    bool exhausted() const { return exhausted_; }

    // Атака (этап 5): фаза стейт-машины. None = удар доступен.
    AttackPhase attack_phase() const { return attack_phase_; }
    // Событие удара ИМЕННО ЭТОГО шага (Windup→active): фронт-семантика —
    // вернула true один шаг, App забирает цели и применяет урон/отброс.
    // Ссылка живёт до следующего шага fixed_update.
    const StrikeEvent& consume_strike() const { return strike_; }

    // Полный рост капсулы (метры) — общий случай для стоя/приседа.
    float current_height() const;

    // Этап 7.5: «куда смотрит герой» — yaw к ПРИЦЕЛУ (курсор; туда же
    // идёт удар этапа 5 — модель показывает направление удара И СТОЯ).
    // Конвенция как у врагов: atan2(dir.x, dir.z), модель лицом +Z.
    // Вырожденный прицел держит прошлый yaw (не дёргается).
    float facing_yaw() const { return facing_yaw_; }
    // Вертикальное смещение модели при ходьбе: синус от фазы шагов,
    // амплитуда входит/уходит со скоростью (0 на месте). Метры.
    float bob_offset() const;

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
    // Стамина (этап 4): бак 0..stamina_max; 4.2 — флаг «выдохся»
    // (спринт высадил бак в ноль; 4.2.2 — красная фаза до середины
    // шкалы stamina_resume, там гаснет).
    float stamina_ = 100.0f;
    bool exhausted_ = false;
    // Атака (этап 5): стейт-машина удара. attack_timer_ — время до конца
    // фазы; strike_ — событие удара шага (заполняется в переходе
    // Windup→Recovery: цель бьётся ОДИН раз, на границе фаз).
    AttackPhase attack_phase_ = AttackPhase::None;
    float attack_timer_ = 0.0f;
    StrikeEvent strike_{};
    // Этап 7.5: рендер-состояние героя (обновляется в fixed_update —
    // та же частота, что и физика; рендер только читает).
    float facing_yaw_ = 0.0f;   // куда смотрит (к прицелу), рад
    float bob_phase_ = 0.0f;    // фаза шагов: пройдено метров / цикл
    float bob_amount_ = 0.0f;   // амплитуда 0..1 (входит/уходит со скоростью)
};

}  // namespace unav
