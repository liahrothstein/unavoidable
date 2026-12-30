#pragma once
// Этап 6: враги (GDD раздел 5.3 + §12-этап 6): скелеты ×3 типа
// (мечник / тяжёлый / лучник), ФСМ «патруль → агр → атака → возврат»,
// дроп костей при смерти. Манекен этапа 5 был проверкой удара; враг —
// тот же физический слот (капсула Box3D) + мозги поверх.
//
// GDD §5.5: «состояния ИИ — базовый конечный автомат», без телеграфов:
// игрок читает дистанцию/стойку сам. Конус зрения + слух бега — упрощённо
// (радиус агро-сферы; зрение лучника длиннее). Тяжёлый — плотный,
// медленный; его удар отбрасывает игрока (GDD §5.2 interrupt_weight).
//
// Смерть = деспаун (этап 5.2 — решение юзера) + DROP: на месте смерти
// появляется кость (меш skull01) как подбираемый предмет — валюта
// бартера (этап 8). R врагов не чинит: это манекены тренировки, враги
// «настоящие»; их место — в зоне при новом заходе.

#include <box3d/box3d.h>

#include <glm/glm.hpp>

#include "combat.h"
#include "physics_world.h"

namespace unav {

// Патруль (ревью юзера: «ходили бы туда и обратно»):
constexpr float kPatrolPause = 1.5f;   // пауза-осматривание на точке, с
constexpr float kPatrolStuck = 2.5f;   // застой: путь к точке перегорожен, с
constexpr float kPatrolNear = 3.0f;     // «почти у точки» кружит — пора
                                        // переключать (камень на точке), с

// Обход препятствий (ревью юзера: «камень или стена на пути — обходить,
// в сторону следующей точки патруля»):
constexpr float kAvoidAhead = 1.6f;    // «ус» прямо: заглянуть вперёд, м
constexpr float kAvoidSide = 2.0f;     // «ус» вбок (45/90/120°), м
constexpr int kAvoidAngles[3] = {45, 90, 120};  // веер: пологий, тангенс,
                                                 // разворот вплотную
constexpr float kAvoidGiveUp = 0.7f;  // доля уса: ближе — «занято»
                                        // (0.55 пропускал «касательный»
                                        // камень — капсула цепляла)
constexpr float kWallFollow = 4.0f;   // режим «вдоль стены»: держать, с

// Луч выстрела/удара: высота «коридора» пули над полом, м. Плоский
// (y не меняется по длине): валун/стена ≥1 м на отрезке блокирует
// попадание (ревью: «за препятствием лучник всё равно достаёт»).
constexpr float kShotRayY = 1.0f;

// ПАМЯТЬ ЦЕЛИ (ревью юзера: «спрятался за камнем — лучник сразу
// же забывает»): после потери зрения враг НЕ бросает цель мгновенно —
// kAggroMemory секунд помнит, ГДЕ игрока видел в последний раз:
// идёт туда, осматривается; увидел снова — мгновенно в погоню.
constexpr float kAggroMemory = 5.0f;    // сколько секунд помнит цель, с
constexpr float kSearchArrive = 0.8f;   // «дошёл до последней позиции», м

// ── Профиль типа врага (GDD §5.3: три базовых + нарастающая мощь) ──
struct EnemyProfile {
    const char* model_name;   // ассет из MeshPool («enemy_skel_melee»…)
    float max_hp = 50.0f;
    float walk_speed = 1.6f;        // патруль, м/с
    float chase_speed = 3.2f;       // погоня, м/с
    float aggro_radius = 7.0f;      // «зрение+слух»: радиус сферы
    float attack_range = 1.8f;      // дистанция удара/выстрела
    float attack_damage = 12.0f;    // урон игроку
    float attack_cooldown = 1.2f;   // между ударами, с
    float attack_windup = 0.45f;    // замах: считывается игроком по стойке
    float kick_speed = 2.5f;        // отброс игрока при попадании
    bool ranged = false;            // лучник: стреляет издалека
    float aggro_radius_ranged = 11.0f;  // лучник видит дальше
    glm::vec3 render_half{0.35f, 0.85f, 0.35f};
};

inline constexpr EnemyProfile kEnemyMelee{
    "enemy_skel_melee", 50.0f, 1.7f, 3.4f, 7.0f, 1.8f, 10.0f, 1.1f, 0.35f, 2.5f,
    false, 0.0f, glm::vec3(0.35f, 0.85f, 0.35f)};
inline constexpr EnemyProfile kEnemyHeavy{
    "enemy_skel_heavy", 120.0f, 1.1f, 2.2f, 6.0f, 2.0f, 25.0f, 1.8f, 0.70f, 5.0f,
    false, 0.0f, glm::vec3(0.45f, 0.95f, 0.45f)};
inline constexpr EnemyProfile kEnemyRanged{
    "enemy_skel_ranged", 35.0f, 1.5f, 2.8f, 11.0f, 9.0f, 8.0f, 2.0f, 0.50f, 1.5f,
    true, 11.0f, glm::vec3(0.35f, 0.85f, 0.35f)};

// ── ФСМ (GDD §5.5: патруль → агр → атака → возврат) ──────────────────
enum class EnemyState : std::uint8_t {
    Patrol,    // идём по кольцу точек, зеваем
    Aggro,     // увидели игрока: погоня
    Attack,    // в досягаемости: замах → удар (cooldown между)
    Return,    // игрок потерян (сбежал/радиус возврата): домой
    Search,    // потерял ИЗ ВИДУ: помнит цель — идёт к последней
               // виденной позиции, осматривается (память цели,
               // ревью юзера: «лучник сразу же забывает»)
};

// Точка лута-дропа: кость на земле, подбор E (GDD: кости = валюта).
struct BoneDrop {
    glm::vec3 pos{};
    bool taken = false;
};

class Enemy {
public:
    // Создать тело и маршрут. Патруль = кольцо из точек (GDD: патрули
    // скелетов в угодьях); пустой путь = стоячий часовой.
    bool init(PhysicsWorld& world, const EnemyProfile& profile,
              const glm::vec3& pos, const glm::vec3* patrol, int patrol_len);

    // Один фиксированный шаг: ФСМ + движение + удар, если достал.
    // player_body — для дистанции; player_hit_cb вызывается при уроне
    // (урон «прикладывает» App — враг не знает про HP-шкалу героя).
    void fixed_update(PhysicsWorld& world, float dt, const glm::vec3& player_pos,
                      const glm::vec3& player_vel, float& out_player_damage,
                      bool& out_player_kick);

    // Урон от игрока: hp -= damage; смерть → деспаун тела + дроп-кость.
    // Возвращает true, если этим ударом враг умер.
    bool take_hit(PhysicsWorld& world, float damage);

    bool has_body() const { return b3Body_IsValid(body_); }
    bool alive() const { return alive_; }
    float hp() const { return hp_; }
    EnemyState state() const { return state_; }
    b3BodyId body() const { return body_; }
    const EnemyProfile& profile() const { return prof_; }
    glm::vec3 render_position() const;

    // Дроп (для App): кость на месте смерти; taken после подбора E.
    const BoneDrop& drop() const { return drop_; }
    void consume_drop() { drop_.taken = true; }
    bool has_drop() const { return has_drop_; }

    // Отладка/CI: состояние фронтами не мутируем — геттер выше.

private:
    void face_to(const glm::vec3& target);
    // Ходьба к цели с ОБХОДОМ препятствий: «усы»-лучи (прямо + веер
    // ±35°/60°/85°) из пояса; занято впереди → рулим вбок, сторону
    // подсказывает sign_hint (к следующей точке патруля). Возвращает
    // true, если пришли (расстояние < 0.1 м). dt — для сглаживания
    // поворота руля (плавный переход между усями).
    bool move_towards(PhysicsWorld& world, const glm::vec3& target,
                      float speed, float dt, float sign_hint = 0.0f);
    // Луч «уса» из пояса по направлению dir: есть ли препятствие
    // (стена/камень/сосед-капсула) ближе kAvoidGiveUp доли длины.
    bool feeler_blocked(PhysicsWorld& world, const glm::vec3& from,
                        const glm::vec2& dir, float len) const;
    // Направление обхода: «усы» по обеим сторонам; если указан hint
    // (крест к следующей точке патруля) — предпочитаем ту сторону.
    // Чисто → {dir, 0}; тупик везде → {zero, true}. ГИСТЕРЕЗИС:
    // выбранная сторона (avoid_side_) живёт, пока чисто — знак
    // креста на коллинеарном маршруте шумит, без гистерезиса
    // сторона меняется каждый шаг (вибрация на месте).
    struct AvoidDir {
        glm::vec2 dir{0.0f, 0.0f};
        bool dead_end = false;
    };
    AvoidDir avoid_direction(PhysicsWorld& world, const glm::vec3& from,
                              const glm::vec2& to_target, float sign_hint);
    // Индекс следующей точки патруля: пинг-понг (на конце — разворот
    // направления; в 2-точечном патруле = A↔B туда-обратно).
    int next_patrol_index() const;
    // Переключиться на следующую точку (ping-pong разворот направления).
    void advance_patrol();
    // Горизонталь в ноль (вертикаль — гравитации): в Attack стоим.
    void stop_moving();
    // Зрение: чистый луч глаз врага → груди игрока (стены блокируют,
    // ревью юзера: «видят через стены»). Слух сквозь стену работает.
    bool line_of_sight(const PhysicsWorld& world, const glm::vec3& from,
                       const glm::vec3& to) const;
    // Луч ВЫСТРЕЛА/удара (ревью юзера: «за препятствием лучник всё
    // равно достаёт»): из руки (~1.2 м) в грудь (~0.65 м) — НИЖЕ
    // LOS-глаза: валун/плита ростом до ~1 м перекрывают ПОПАДАНИЕ,
    // даже когда глаз (1.6 м) видит игрока над камнем. Урон в Attack
    // только по чистому выстрелу: укрытие работает.
    bool shot_line_clear(const PhysicsWorld& world, const glm::vec3& from,
                         const glm::vec3& to) const;
    bool in_range(const glm::vec3& player_pos) const;

    EnemyProfile prof_{};
    EnemyState state_ = EnemyState::Patrol;
    b3BodyId body_ = {};
    float hp_ = 0.0f;
    bool alive_ = true;
    float attack_timer_ = 0.0f;   // до следующего удара (cooldown)
    float windup_timer_ = 0.0f;    // текущий замах (до урона)
    glm::vec3 home_{};             // Return ведёт сюда
    glm::vec3 patrol_[8]{};
    int patrol_len_ = 0;
    int patrol_idx_ = 0;
    // Пинг-понг патруля: 0..len-1 вверх, потом назад (A→B→A…).
    // Направление обхода; next_patrol_index() разворачивает на концах.
    bool patrol_backward_ = false;
    float pause_timer_ = 0.0f;   // пауза «осматриваюсь» на точке, с
    float stuck_timer_ = 0.0f;   // застой у недостижимой точки, с
    float stuck_dist_ = 1e9f;    // прошлый шаг до цели (растёт = не идём)
    float near_timer_ = 0.0f;    // «почти у точки» с обходом: пора
                                  // переключать (не кружить вечно), с
    // Гистерезис стороны обхода: выбранная сторона хранится, пока
    // чисто; смена — только если сторона ЗАМЕТНО занята (полный
    // тупик). Без этого на коллинеарном A↔B знак креста — шум
    // ±ε, сторона мигала КАЖДЫЙ шаг: враг «вибрировал» на месте
    // (vel ±1.7 попеременно, поза стоит).
    float avoid_side_ = 0.0f;    // +1 право / -1 лево / 0 не выбрано
    float follow_timer_ = 0.0f;   // «прямой ус занят» подряд, с (набор
                                   // до wall-follow при 1.2 с)
    float wall_follow_ = 0.0f;   // >0: режим «вдоль стены»: держим
                                  // 90° от цели kWallFollow с (гистерезис
                                  // стороны; выход по чистому прямому
                                  // усу ИЛИ таймауту)
    // ПАМЯТЬ ЦЕЛИ (ревью юзера: «за камнем лучник сразу же забывает»):
    // последняя виденная позиция игрока (обновляется каждый шаг
    // с чистым LOS; слух позицию НЕ пишет — звук не пеленг). После
    // потери зрения идём СЮДА и осматриваемся kAggroMemory секунд.
    glm::vec3 last_seen_{};      // где игрока видели в последний раз
    float memory_timer_ = 0.0f;  // сколько ещё помним цель, с
    BoneDrop drop_{};
    bool has_drop_ = false;
    // Кэш позы: дроп при смерти берёт ПОСЛЕ деспауна (id уже невалиден),
    // а рендер зовёт из const-контекста — mutable по той же причине,
    // что у манекена spawn_pos_ (5.2).
    mutable glm::vec3 render_pos_{};
};

}  // namespace unav
