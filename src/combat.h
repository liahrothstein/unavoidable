#pragma once
// Этап 5: боёвка (GDD раздел 5). Здесь — «профиль оружия» и разрешение
// удара; стейт-машина (замах/откат) живёт в Player, урон и цели —
// в App/тестах. ИИ врагов — этап 6+, тут только механика удара.
//
// GDD §5.1: удары В СТОРОНУ КУРСОРА (App рейкастит мышь в мир и передаёт
// направление), без автодоводки и прилипания. GDD §5.5: windup, recovery,
// stamina_cost, impulse — параметры оружия, «тяжёлое и медленное»
// работает как единое правило, а не спец-кейсы.
//
// Хитбокс удара: overlap-СФЕРА (Box3D b3World_OverlapShape, proxy =
// точка+радиус) с центром между игроком и концом дошины: strict-вперёд
// по направлению прицела, радиус = половина дошины. Фильтр колбэка:
// только динамические тела, кроме собственной капсулы атакующего.

#include <box3d/box3d.h>

#include <glm/glm.hpp>

#include "physics_world.h"

namespace unav {

// Профиль оружия/атаки (GDD §5.5: всё — параметры, не хардкод).
struct WeaponProfile {
    float windup = 0.12f;        // замах, с
    float recovery = 0.28f;      // откат, с
    float stamina_cost = 10.0f;  // цена ПОПЫТКИ (промах тоже тратит)
    float range = 1.7f;          // дошина, м
    float damage = 20.0f;        // урон цели
    float kick_speed = 2.5f;     // отбрасывание: скорость цели, м/с
};

// Событие удара: тела, задетые в шаге «страйка», + профиль. Player
// заполняет в момент удара, App/тест забирает consume_strike и решает,
// что это за цели (урон/HP — не в Player: он не знает про игру).
inline constexpr int kMaxStrikeHits = 16;
struct StrikeEvent {
    int count = 0;
    b3BodyId bodies[kMaxStrikeHits] = {};
    WeaponProfile profile{};
};

// Фазы атаки (стейт-машина в Player).
enum class AttackPhase : std::uint8_t { None, Windup, Recovery };

// Разрешить удар: overlap-сфера от from по направлению dir_xz (unit, y=0),
// радиус/дальность — из профиля. Собственная капсула self исключается,
// статика не бьётся (пол/стены не получают импульсов). Возвращает число
// задетых тел (контрольный счётчик), сами тела — в out_bodies.
int resolve_strike(PhysicsWorld& world, const glm::vec3& from,
                   const glm::vec3& dir_xz, const WeaponProfile& profile,
                   b3ShapeId self, b3BodyId* out_bodies);

// Отбрасывание (GDD §5.1: тяжёлый удар — отброс): импульс = масса ×
// целевая скорость — независимо от того, сколько весит тело.
void apply_kick(b3BodyId body, const glm::vec3& dir_xz, float speed);

// Манекен (этап 5): тренировочная цель — капсула как у игрока, HP.
// ИИ врагов — этап 6; манекен проверяет механику удара честной физикой.
// 5.2 (юзер): смерть = ДЕСПАУН — b3DestroyBody, тело исчезает из мира
// (рендер/полоски/хитбоксы не видят труп — бить нечего). Трупы-пропсы
// — потом; R пересоздаёт тело на месте спавна.
class CombatDummy {
public:
    static constexpr float kMaxHp = 100.0f;

    // Создать тело (спавн над полом — падение осаживается миром).
    bool init(PhysicsWorld& world, const glm::vec3& pos);

    // Тело существует в мире? (деспаун при смерти → false; id Box3D
    // генерационный — повторное использование слота не подделает id.)
    bool has_body() const;
    b3BodyId body() const { return body_; }
    float hp() const { return hp_; }
    bool alive() const { return alive_; }

    // Урон: hp падает, на нуле — «умер»: тело УНИЧТОЖАЕТСЯ из мира
    // (despawn). Дальнейшие удары по нему физически невозможны.
    void take_hit(PhysicsWorld& world, float damage);

    // Хилка/возврат на исходную: HP=100, alive; тело (если деспаунено)
    // ПЕРЕСОЗДАЁТСЯ в spawn_pos — осадка честной физикой повторится.
    void respawn(PhysicsWorld& world);

    // Геометрия для рендера (как у Player: центр тела, бокс-силуэт).
    // Деспауненное тело → spawn_pos (App всё равно не рисует труп).
    glm::vec3 render_position() const;
    glm::vec3 render_half_extents() const { return glm::vec3(0.35f, 0.85f, 0.35f); }

private:
    // Создать/пересоздать капсулу-тело в pos (init и respawn общие).
    bool create_body(PhysicsWorld& world, const glm::vec3& pos);

    b3BodyId body_ = {};
    b3ShapeId shape_ = {};
    float hp_ = kMaxHp;
    bool alive_ = true;
    glm::vec3 spawn_pos_{};   // для respawn(): сюда вставали при init
};

}  // namespace unav
