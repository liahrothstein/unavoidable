// Этап 6, тест врагов: ФСМ «патруль → агр → атака → возврат»,
// профили ×3 (мечник/тяжёлый/лучник), смерть = деспаун + дроп кости.
// Мир синтетический как в combat_test (пол + игрок), БЕЗ окна.
// Критерии:
//   1) ПАТРУЛЬ: враг далеко (вне агро) — идёт по кольцу точек;
//      состояние Patrol, позиция меняется вдоль маршрута;
//   2) АГР: игрок в агро-радиусе — Patrol → Aggro; враг приближается
//      (дистанция падает за N шагов);
//   3) АТАКА: враг в attack_range — Aggro → Attack; после windup —
//      урон игроку приходит (out_player_damage > 0), потом cooldown;
//   4) ОТКАТ/ВОЗВРАТ: игрок телепортом далеко — враг через радиус
//      потерял: Aggro → Return → Patrol (домой);
//   5) СЛУХ БЕГА: игрок бежит в агро*1.5 — Patrol → Aggro даже
//      вне прямого радиуса;
//   6) СМЕРТЬ = ДЕСПАУН + ДРОП: take_kill hp → 0, has_body=0,
//      has_drop=true, дроп в позиции смерти; повторный удар по
//      мёртвому — false (ранний выход);
//   7) ТЯЖЁЛЫЙ vs ЛЁГКИЙ: урон тяжёлого 25 > урон мечника 10
//      (профили, GDD §5.3 «нарастающая мощь»).

#include <cmath>
#include <cstdio>

#include <glm/glm.hpp>

#include "enemy.h"
#include "physics_world.h"

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr int kSubSteps = 4;

// Шаг мира с позицией игрока (враг «видит» её каждый шаг).
void step(unav::PhysicsWorld& world, unav::Enemy& e,
          const glm::vec3& player_pos, const glm::vec3& player_vel,
          int n) {
    float dmg = 0.0f;
    bool kick = false;
    for (int i = 0; i < n; ++i) {
        e.fixed_update(world, kDt, player_pos, player_vel, dmg, kick);
        world.step(kDt, kSubSteps);
    }
}

// Тот же прогон с СУММОЙ урона игроку (кейс «укрытие от лучника»:
// считаем попадания за окно, а не только последний шаг).
void step_sum(unav::PhysicsWorld& world, unav::Enemy& e,
              const glm::vec3& player_pos, const glm::vec3& player_vel,
              int n, float& out_total_damage) {
    float dmg = 0.0f;
    bool kick = false;
    for (int i = 0; i < n; ++i) {
        dmg = 0.0f;
        e.fixed_update(world, kDt, player_pos, player_vel, dmg, kick);
        out_total_damage += dmg;
        world.step(kDt, kSubSteps);
    }
}

float dist2d(const unav::Enemy& e, const glm::vec3& p) {
    const glm::vec3 ep = e.render_position();
    return std::sqrt((ep.x - p.x) * (ep.x - p.x) + (ep.z - p.z) * (ep.z - p.z));
}

}  // namespace

int main() {
    using unav::Enemy;
    using unav::PhysicsWorld;

    // Мир: пол 120×120, стен не нужно (патруль по плоскости).
    PhysicsWorld world;
    world.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);

    // ── 1) Патруль: далеко от игрока — ход по кольцу ────────────────
    {
        Enemy melee;
        const glm::vec3 ring[3] = {glm::vec3(0.0f, 0.0f, 0.0f),
                                   glm::vec3(4.0f, 0.0f, 0.0f),
                                   glm::vec3(0.0f, 0.0f, 4.0f)};
        if (!melee.init(world, unav::kEnemyMelee,
                        glm::vec3(0.0f, 1.0f, 0.0f), ring, 3)) {
            std::fprintf(stderr, "enemy_test: melee init failed\n");
            return 1;
        }
        // Игрок за 40 м — вне всего.
        const glm::vec3 far_away(40.0f, 0.0f, 40.0f);
        step(world, melee, far_away, glm::vec3(0.0f), 90);   // осадка
        const glm::vec3 p0 = melee.render_position();
        step(world, melee, far_away, glm::vec3(0.0f), 120);  // 2 с патруля
        const glm::vec3 p1 = melee.render_position();
        const float walked = glm::length(p1 - p0);
        std::printf("patrol: walked %.2f m in 2s (walk_speed %.1f m/s)\n",
                    walked, unav::kEnemyMelee.walk_speed);
        if (melee.state() != unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (aggro from afar)\n");
            return 1;
        }
        // Патруль реально ходит: 2 с * 1.7 м/с ≈ 3.4 м; но 0.5-м допуск
        // точки смены + сон тела могут срезать — принимаем > 0.5 м.
        if (walked < 0.5f) {
            std::fprintf(stderr, "enemy_test: FAIL (patrol stuck)\n");
            return 1;
        }
    }

    // ── 1a) Пинг-понг: A↔B туда-обратно, не кольцо ────────────────
    // Ревью юзера: «патруль = А до Б и всё; надо ходить вперёд и
    // назад». Маршрут A(0,0) ↔ B(6,0), 25 с: позиция по X должна
    // пересечь СЕРЕДИНУ отрезка (x=3) минимум 4 раза (два полных
    // туда-обратно). Кольцо по 2 точкам дало бы то же (индексы те
    // же), поэтому строгий признак пинг-понга: медиана X позиции
    // тяготеет к СЕРЕДИНЕ маршрута, а к endTime — пауза на точке
    // (не бег без остановки). Проверяем и то и другое.
    {
        PhysicsWorld w_pp;
        w_pp.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Enemy melee;
        const glm::vec3 ab[2] = {glm::vec3(0.0f, 0.0f, 0.0f),
                                 glm::vec3(6.0f, 0.0f, 0.0f)};
        melee.init(w_pp, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), ab, 2);
        const glm::vec3 far_away(40.0f, 0.0f, 40.0f);
        int mid_crossings = 0;      // пересечения середины x=3
        bool above_mid = false;     // был ли x > 3 на прошлом замере
        bool initialized = false;
        float min_x = 1e9f, max_x = -1e9f;
        for (int i = 0; i < 25 * 60; ++i) {
            float dmg = 0.0f;
            bool kick = false;
            melee.fixed_update(w_pp, 1.0f / 60.0f, far_away,
                               glm::vec3(0.0f), dmg, kick);
            w_pp.step(1.0f / 60.0f, 4);
            const float x = melee.render_position().x;
            min_x = glm::min(min_x, x);
            max_x = glm::max(max_x, x);
            const bool now_above = x > 3.0f;
            if (initialized && now_above != above_mid) {
                ++mid_crossings;
            }
            above_mid = now_above;
            initialized = true;
        }
        // Полный размах: дошли к обеим концам (0.5-м порог смены
        // точки = враг «на точке» уже в 4.5-5.5 — так задумано).
        std::printf("pingpong: x in [%.2f, %.2f], mid crossings %d\n",
                    min_x, max_x, mid_crossings);
        if (min_x > 0.75f || max_x < 4.25f) {
            std::fprintf(stderr, "enemy_test: FAIL (pingpong reach: "
                                 "[%.2f, %.2f])\n", min_x, max_x);
            return 1;
        }
        if (mid_crossings < 4) {
            std::fprintf(stderr, "enemy_test: FAIL (pingpong crossings %d "
                                 "< 4 — не туда-обратно?)\n", mid_crossings);
            return 1;
        }
    }

    // ── 1b) Застой: валун НА точке Б — не стоять вечно ────────────
    // Порог достижения 0.5 м недостижим (камень между) — раньше враг
    // «дошёл почти до Б и замер навсегда» (ревью: «А до Б и всё»).
    // kPatrolStuck сек — переключение на другую точку маршрута.
    {
        PhysicsWorld w_stuck;
        w_stuck.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // Валун 1×1×1 прямо на Б(5,0): капсула упирается в ~4.0-4.2.
        w_stuck.create_static_box(5.0f, 0.5f, 0.0f, 0.5f, 0.5f, 0.5f);
        Enemy heavy;
        const glm::vec3 ab[2] = {glm::vec3(0.0f, 0.0f, 0.0f),
                                 glm::vec3(5.0f, 0.0f, 0.0f)};
        heavy.init(w_stuck, unav::kEnemyHeavy, glm::vec3(0.0f, 1.0f, 0.0f),
                   ab, 2);
        const glm::vec3 far_away(40.0f, 0.0f, 40.0f);
        float last_x = 0.0f;
        bool moved_after = false;
        for (int i = 0; i < 20 * 60; ++i) {
            float dmg = 0.0f;
            bool kick = false;
            heavy.fixed_update(w_stuck, 1.0f / 60.0f, far_away,
                               glm::vec3(0.0f), dmg, kick);
            w_stuck.step(1.0f / 60.0f, 4);
            const float x = heavy.render_position().x;
            if (i > 10 * 60 && std::abs(x - last_x) > 0.01f) {
                moved_after = true;   // после 10 с всё ещё живо движется
            }
            last_x = x;
        }
        std::printf("stuck: after boulder-on-waypoint x=%.2f (moved=%d)\n",
                    last_x, moved_after ? 1 : 0);
        // Прожили 20 с и НЕ замерли у камня навсегда: застой
        // переключает точку — патруль продолжает жить.
        if (!moved_after) {
            std::fprintf(stderr, "enemy_test: FAIL (stuck forever at "
                                 "blocked waypoint)\n");
            return 1;
        }
    }

    // ── 1c) Обход препятствий: камень/стена на пути ───────────────
    // Ревью юзера: «если на пути камень или стена — обходить, в
    // сторону следующей точки патруля». Два подслучая:
    //   (а) валун ПОСЕРЕДИНЕ отрезка A(0)→B(6): усы-руление должно
    //       вильнуть вбок (|z| > 0.4), обойти и продолжить маршрут
    //       (размах x > 4, минимум 2 пересечения середины).
    //   (б) плита-стена поперёк (полудлина 1.5, высота 2): wall-follow
    //       вдоль стены до края (|z| > 1.3 — за краем плиты), обход,
    //       маршрут жив.
    // Стены/камни ставим ВЫШЕ линии луча усов (0.5 м) — как в зоне.
    {
        // (а) валун посередине
        PhysicsWorld w_avoid;
        w_avoid.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        w_avoid.create_static_box(3.0f, 0.5f, 0.0f, 0.5f, 0.5f, 0.5f);
        Enemy melee;
        const glm::vec3 ab[2] = {glm::vec3(0.0f, 0.0f, 0.0f),
                                 glm::vec3(6.0f, 0.0f, 0.0f)};
        melee.init(w_avoid, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f),
                   ab, 2);
        const glm::vec3 far_away(40.0f, 0.0f, 40.0f);
        float max_side = 0.0f, min_x = 1e9f, max_x = -1e9f;
        int mid_crossings = 0;
        bool above_mid = false, initialized = false;
        for (int i = 0; i < 40 * 60; ++i) {
            float dmg = 0.0f;
            bool kick = false;
            melee.fixed_update(w_avoid, 1.0f / 60.0f, far_away,
                               glm::vec3(0.0f), dmg, kick);
            w_avoid.step(1.0f / 60.0f, 4);
            const glm::vec3 p = melee.render_position();
            max_side = glm::max(max_side, std::abs(p.z));
            min_x = glm::min(min_x, p.x);
            max_x = glm::max(max_x, p.x);
            const bool now_above = p.x > 3.0f;
            if (initialized && now_above != above_mid) {
                ++mid_crossings;
            }
            above_mid = now_above;
            initialized = true;
        }
        std::printf("avoid-boulder: side |z|max=%.2f, x in [%.2f, %.2f], "
                    "cross=%d\n", max_side, min_x, max_x, mid_crossings);
        if (max_side < 0.4f) {
            std::fprintf(stderr, "enemy_test: FAIL (no sidestep around "
                                 "boulder)\n");
            return 1;
        }
        if (max_x < 4.0f || mid_crossings < 2) {
            std::fprintf(stderr, "enemy_test: FAIL (boulder: route dead "
                                 "x[%.2f..%.2f] cross=%d)\n",
                         min_x, max_x, mid_crossings);
            return 1;
        }

        // (б) стена поперёк маршрута
        PhysicsWorld w_wall;
        w_wall.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // Плита 0.4 м толщиной, 3 м длиной (|z| < 1.5), 2 м высотой.
        w_wall.create_static_box(3.0f, 1.0f, 0.0f, 0.2f, 1.0f, 1.5f);
        Enemy melee2;
        melee2.init(w_wall, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f),
                    ab, 2);
        max_side = 0.0f;
        min_x = 1e9f;
        max_x = -1e9f;
        mid_crossings = 0;
        above_mid = false;
        initialized = false;
        for (int i = 0; i < 40 * 60; ++i) {
            float dmg = 0.0f;
            bool kick = false;
            melee2.fixed_update(w_wall, 1.0f / 60.0f, far_away,
                                glm::vec3(0.0f), dmg, kick);
            w_wall.step(1.0f / 60.0f, 4);
            const glm::vec3 p = melee2.render_position();
            max_side = glm::max(max_side, std::abs(p.z));
            min_x = glm::min(min_x, p.x);
            max_x = glm::max(max_x, p.x);
            const bool now_above = p.x > 3.0f;
            if (initialized && now_above != above_mid) {
                ++mid_crossings;
            }
            above_mid = now_above;
            initialized = true;
        }
        std::printf("avoid-wall: side |z|max=%.2f, x in [%.2f, %.2f], "
                    "cross=%d\n", max_side, min_x, max_x, mid_crossings);
        if (max_side < 1.3f) {
            std::fprintf(stderr, "enemy_test: FAIL (no wall-follow to "
                                 "slab edge: |z|=%.2f)\n", max_side);
            return 1;
        }
        if (max_x < 4.0f || mid_crossings < 2) {
            std::fprintf(stderr, "enemy_test: FAIL (wall: route dead "
                                 "x[%.2f..%.2f] cross=%d)\n",
                         min_x, max_x, mid_crossings);
            return 1;
        }
    }

    // ── 2+3) Агр → атака → урон игроку ─────────────────────────────
    {
        PhysicsWorld w_case;   // свой мир: соседи-капсулы
        w_case.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // из прошлых кейсов НЕ должны блокировать LOS этого врага.

        Enemy melee;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        melee.init(w_case, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        // Осадка врага БЕЗ игрока рядом (иначе враг законно агрится
        // за 90 шагов — игрок в 5 м < агро 7 всё время осадки).
        step(w_case, melee, glm::vec3(40.0f, 0.0f, 40.0f), glm::vec3(0.0f), 90);
        // Игрок появляется в 5 м (агро 7), вне attack_range 1.8: враг
        // его ещё НЕ видел (предыдущий шаг игрок был за 56 м) — Patrol.
        const glm::vec3 player(5.0f, 0.0f, 0.0f);
        if (melee.state() != unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (aggro too early)\n");
            return 1;
        }
        // Один шаг «увидел»: 5 < 7 → Aggro.
        float dmg = 0.0f;
        bool kick = false;
        melee.fixed_update(w_case, kDt, player, glm::vec3(0.0f), dmg, kick);
        if (melee.state() != unav::EnemyState::Aggro) {
            std::fprintf(stderr, "enemy_test: FAIL (no aggro in radius)\n");
            return 1;
        }
        // Погоня: дистанция падает (3.4 м/с против 5 м — догонит).
        const float d0 = dist2d(melee, player);
        step(w_case, melee, player, glm::vec3(0.0f), 60);   // 1 с
        const float d1 = dist2d(melee, player);
        std::printf("chase: dist %.2f -> %.2f (state=%d)\n", d0, d1,
                    static_cast<int>(melee.state()));
        if (d1 >= d0) {
            std::fprintf(stderr, "enemy_test: FAIL (not closing in)\n");
            return 1;
        }
        // Атака: дождаться Attack + windup 0.35 с + ещё шаг.
        step(w_case, melee, player, glm::vec3(0.0f), 90);
        if (melee.state() != unav::EnemyState::Attack) {
            std::fprintf(stderr, "enemy_test: FAIL (not attacking in range: "
                                 "state=%d d=%.2f)\n",
                         static_cast<int>(melee.state()), dist2d(melee, player));
            return 1;
        }
        // Урон: windup 0.35 с = 21 шаг; замах кончился — dmg в кадр удара.
        float got = 0.0f;
        for (int i = 0; i < 40 && got <= 0.0f; ++i) {
            float dmg_i = 0.0f;
            bool kick_i = false;
            melee.fixed_update(w_case, kDt, player, glm::vec3(0.0f), dmg_i, kick_i);
            w_case.step(kDt, kSubSteps);
            if (dmg_i > 0.0f) {
                got = dmg_i;
            }
        }
        std::printf("attack: damage to player %.1f (melee 10)\n", got);
        if (got != unav::kEnemyMelee.attack_damage) {
            std::fprintf(stderr, "enemy_test: FAIL (attack damage %.1f)\n", got);
            return 1;
        }
    }

    // ── 4) Потеря → Return → Patrol ─────────────────────────────────
    {
        PhysicsWorld w_case;   // свой мир: соседи-капсулы
        w_case.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // из прошлых кейсов НЕ должны блокировать LOS этого врага.

        Enemy melee;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        melee.init(w_case, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        const glm::vec3 near_p(3.0f, 0.0f, 0.0f);
        step(w_case, melee, near_p, glm::vec3(0.0f), 90);   // осадка+агр
        if (melee.state() == unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (setup: no aggro)\n");
            return 1;
        }
        // Игрок «сбежал» на 40 м: агро*1.6 = 11.2 — потерян. Return
        // наступает в ПЕРВЫЙ же шаг после потери (дальше враг быстро
        // дойдёт до дома и станет Patrol — ждать 90 шагов нельзя).
        const glm::vec3 far_p(40.0f, 0.0f, 40.0f);
        step(w_case, melee, far_p, glm::vec3(0.0f), 3);
        if (melee.state() != unav::EnemyState::Return) {
            std::fprintf(stderr, "enemy_test: FAIL (not returning: %d)\n",
                         static_cast<int>(melee.state()));
            return 1;
        }
        // Возврат домой: 1.7 м/с, дистанция до дома (0,0) падает.
        const glm::vec3 home(0.0f, 0.0f, 0.0f);
        const float h0 = dist2d(melee, home);
        step(w_case, melee, far_p, glm::vec3(0.0f), 120);
        const float h1 = dist2d(melee, home);
        std::printf("return: dist to home %.2f -> %.2f (state=%d)\n", h0, h1,
                    static_cast<int>(melee.state()));
        if (h1 >= h0) {
            std::fprintf(stderr, "enemy_test: FAIL (not going home)\n");
            return 1;
        }
        if (melee.state() != unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (patrol not resumed)\n");
            return 1;
        }
    }

    // ── 5) Слух бега: вне радиуса, но бежит — агр ───────────────────
    {
        PhysicsWorld w_case;   // свой мир: соседи-капсулы
        w_case.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // из прошлых кейсов НЕ должны блокировать LOS этого врага.

        Enemy melee;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        melee.init(w_case, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        step(w_case, melee, glm::vec3(0.0f), glm::vec3(0.0f), 90);   // осадка
        // 8 м — вне агро 7, но бег (5.5 м/с > 4.5) в агро*1.5 = 10.5.
        float dmg = 0.0f;
        bool kick = false;
        melee.fixed_update(w_case, kDt, glm::vec3(8.0f, 0.0f, 0.0f),
                           glm::vec3(5.5f, 0.0f, 0.0f), dmg, kick);
        std::printf("hearing: runner at 8 m -> state %d\n",
                    static_cast<int>(melee.state()));
        if (melee.state() != unav::EnemyState::Aggro) {
            std::fprintf(stderr, "enemy_test: FAIL (runner not heard)\n");
            return 1;
        }
    }

    // ── 6) Смерть = деспаун + дроп кости ────────────────────────────
    {
        PhysicsWorld w_case;   // свой мир: соседи-капсулы
        w_case.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // из прошлых кейсов НЕ должны блокировать LOS этого врага.

        Enemy melee;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        melee.init(w_case, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        step(w_case, melee, glm::vec3(40.0f, 0.0f, 40.0f), glm::vec3(0.0f), 90);
        const glm::vec3 died_at = melee.render_position();
        const bool killed = melee.take_hit(w_case, unav::kEnemyMelee.max_hp);
        std::printf("death: killed=%d alive=%d has_body=%d has_drop=%d "
                    "drop=(%.1f, %.1f)\n",
                    killed ? 1 : 0, melee.alive() ? 1 : 0,
                    melee.has_body() ? 1 : 0, melee.has_drop() ? 1 : 0,
                    melee.drop().pos.x, melee.drop().pos.z);
        if (!killed || melee.alive() || melee.has_body() || !melee.has_drop()) {
            std::fprintf(stderr, "enemy_test: FAIL (death/despawn/drop)\n");
            return 1;
        }
        // Дроп — на месте смерти (кэш render_pos до деспауна).
        if (glm::length(melee.drop().pos - died_at) > 0.1f) {
            std::fprintf(stderr, "enemy_test: FAIL (drop misplaced)\n");
            return 1;
        }
        // Мёртвый не получает урона.
        if (melee.take_hit(w_case, 100.0f)) {
            std::fprintf(stderr, "enemy_test: FAIL (corpse took hit)\n");
            return 1;
        }
    }

    // ── 7) Тяжёлый бьёт больнее мечника (профили GDD §5.3) ──────────
    {
        std::printf("profiles: melee dmg %.0f / heavy dmg %.0f / ranged dmg %.0f; "
                    "hp %.0f / %.0f / %.0f\n",
                    unav::kEnemyMelee.attack_damage,
                    unav::kEnemyHeavy.attack_damage,
                    unav::kEnemyRanged.attack_damage,
                    unav::kEnemyMelee.max_hp, unav::kEnemyHeavy.max_hp,
                    unav::kEnemyRanged.max_hp);
        if (!(unav::kEnemyHeavy.attack_damage > unav::kEnemyMelee.attack_damage)) {
            std::fprintf(stderr, "enemy_test: FAIL (heavy not heavier)\n");
            return 1;
        }
        if (!(unav::kEnemyHeavy.max_hp > unav::kEnemyMelee.max_hp)) {
            std::fprintf(stderr, "enemy_test: FAIL (heavy hp)\n");
            return 1;
        }
        // Лучник — дальний: aggro_radius_ranged > attack_range мечника.
        if (!(unav::kEnemyRanged.aggro_radius_ranged >
              unav::kEnemyMelee.attack_range)) {
            std::fprintf(stderr, "enemy_test: FAIL (archer sight)\n");
            return 1;
        }
    }

    // ── 8) Зрение: стена между врагом и игроком — НЕ агр ────────────
    // (ревью юзера: «чувство, что видят через стены»). Луч глаз →
    // грудь перекрыт стеной 2.4 м — враг в 5 м остаётся в Patrol.
    // Слух сквозь стену оправдан GDD (звук огибает), но видит — нет.
    {
        PhysicsWorld walled;
        walled.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // Стена высотой 2.4 м между (0,0) и (5,0): x=2.5, толщина 0.4.
        walled.create_static_box(2.5f, 1.2f, 0.0f, 0.2f, 1.2f, 3.0f);
        Enemy melee;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        melee.init(walled, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        // Осадка отдельно (игрок «за спиной» — 40 м).
        step(walled, melee, glm::vec3(40.0f, 0.0f, 40.0f), glm::vec3(0.0f), 90);
        // Игрок в 5 м (в агро 7), НО за стеной: 120 шагов — Patrol.
        step(walled, melee, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.0f), 120);
        std::printf("los: player 5 m behind wall -> state %d (Patrol=%d)\n",
                    static_cast<int>(melee.state()),
                    static_cast<int>(unav::EnemyState::Patrol));
        if (melee.state() != unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (aggro through wall)\n");
            return 1;
        }
        // Контроль к тому же миру без стены: игрок в 5 м — агр есть.
        PhysicsWorld open;
        open.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Enemy melee2;
        melee2.init(open, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        step(open, melee2, glm::vec3(40.0f, 0.0f, 40.0f), glm::vec3(0.0f), 90);
        step(open, melee2, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.0f), 120);
        if (melee2.state() == unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (no aggro in open — "
                                 "LOS сломал обычное зрение?)\n");
            return 1;
        }
        std::printf("los: open field same 5 m -> state %d (aggro ok)\n",
                    static_cast<int>(melee2.state()));
    }

    // ── 9) Осадка: враг ОПУСКАЕТСЯ на пол (Y падает, не висит) ─────
    // (ревью: «преследуют как-то странно» — старый код морозил Y
    // каждый шаг, враг «плыл» над землёй при осадке).
    {
        PhysicsWorld w;
        w.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Enemy melee;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        melee.init(w, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f), stand, 1);
        const float y0 = melee.render_position().y;
        // Игрок далеко — враг в Patrol, гравитация работает свободно.
        step(w, melee, glm::vec3(40.0f, 0.0f, 40.0f), glm::vec3(0.0f), 90);
        const float y1 = melee.render_position().y;
        std::printf("settle: y %.2f -> %.2f (on floor: %s)\n", y0, y1,
                    y1 < 1.05f ? "yes" : "no");
        if (y1 > 1.05f) {
            std::fprintf(stderr, "enemy_test: FAIL (capsule floats: y=%.2f)\n", y1);
            return 1;
        }
    }

    // ── 10) УКРЫТИЕ от лучника (ревью: «за препятствием меня лучник
    // всё равно достаёт»). Лучник в 6 м, валун 1×1×1 ровно между
    // ними: глаз (1.6 м) видит игрока НАД камнем (агр жив), но луч
    // выстрела (плоский, y=1.0) перехвачен валуном — УРОНА НЕТ.
    // Без камня (контроль) — урон есть.
    {
        // Валидатор ожидает урон за 30 с обстрела.
        PhysicsWorld w_cover;
        w_cover.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // Валун ровно посередине отрезка лучник(0) → игрок(6,0):
        // x=3, полуразмер 0.5 → занимает [2.5, 3.5], рост 1 м.
        w_cover.create_static_box(3.0f, 0.5f, 0.0f, 0.5f, 0.5f, 0.5f);
        Enemy archer;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        archer.init(w_cover, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                    stand, 1);
        float total_dmg = 0.0f;
        // Игрок стоит в 6 м (attack_range лучника 9) за валуном.
        step_sum(w_cover, archer, glm::vec3(6.0f, 0.0f, 0.0f),
                 glm::vec3(0.0f), 30 * 60, total_dmg);
        std::printf("cover: archer + boulder -> damage %.1f (0 = blocked)\n",
                    total_dmg);
        if (total_dmg > 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (arrow through boulder: "
                                 "%.1f dmg)\n", total_dmg);
            return 1;
        }
        // Контроль: тот же мир БЕЗ валуна — лучник попадает.
        PhysicsWorld w_open;
        w_open.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Enemy archer2;
        archer2.init(w_open, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                     stand, 1);
        float total_dmg2 = 0.0f;
        step_sum(w_open, archer2, glm::vec3(6.0f, 0.0f, 0.0f),
                 glm::vec3(0.0f), 30 * 60, total_dmg2);
        std::printf("cover: archer open field -> damage %.1f (must >0)\n",
                    total_dmg2);
        if (total_dmg2 <= 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (archer can't hit in "
                                 "open — фикс сломал стрельбу)\n");
            return 1;
        }
    }

    // ── 11) РЕГРЕССИЯ «враги преследуют, но не бьют» (ревью-5).
    // В ЖИВОЙ игре игрок — ДИНАМИЧЕСКАЯ КАПСУЛА в физ-мире; тесты
    // выше передавали только координаты. Луч выстрела (плоский y=1.0)
    // упирался в капсулу игрока = «препятствие» → Attack вечно
    // откатывался в Aggro. Фикс: попадание в ДИНАМИЧЕСКОЕ тело не
    // блокирует (игрок = «попал в цель», сосед-враг = «мимо»),
    // блокирует ТОЛЬКО статика. Мир тут — как в игре: капсула
    // игрока реально стоит в 6 м. Ожидание: melee и лучник БЬЮТ.
    {
        PhysicsWorld w_live;
        w_live.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // Игрок: капсула радиуса 0.35, центр y=0.85, в (6, 0).
        const b3BodyId player_body =
            w_live.create_dynamic_capsule(6.0f, 0.85f, 0.0f);
        (void)player_body;
        const glm::vec3 stand[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        const glm::vec3 player(6.0f, 0.0f, 0.0f);

        // Лучник в 6 м: должен бить, несмотря на капсулу на пути.
        Enemy archer;
        archer.init(w_live, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                    stand, 1);
        float dmg_ranged = 0.0f;
        step_sum(w_live, archer, player, glm::vec3(0.0f), 30 * 60, dmg_ranged);
        std::printf("live: archer vs capsule player -> damage %.1f (must >0)\n",
                    dmg_ranged);
        if (dmg_ranged <= 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (ranged never hits with "
                                 "real player capsule — регрессия вернулась)\n");
            return 1;
        }

        // Melee вплотную: враг ИЗНАЧАЛЬКО на дистанции удара, капсула
        // игрока не должна блокировать замах.
        PhysicsWorld w_melee;
        w_melee.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        w_melee.create_dynamic_capsule(1.5f, 0.85f, 0.0f);   // игрок в (1.5,0)
        Enemy melee_live;
        melee_live.init(w_melee, unav::kEnemyMelee, glm::vec3(0.0f, 1.0f, 0.0f),
                        stand, 1);
        float dmg_melee = 0.0f;
        step_sum(w_melee, melee_live, glm::vec3(1.5f, 0.0f, 0.0f),
                 glm::vec3(0.0f), 30 * 60, dmg_melee);
        std::printf("live: melee vs capsule player -> damage %.1f (must >0)\n",
                    dmg_melee);
        if (dmg_melee <= 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (melee never hits with "
                                 "real player capsule)\n");
            return 1;
        }

        // А укрытие по-прежнему работает: капсула игрока + валун
        // между — урона нет (статика блокирует, динамика — нет).
        PhysicsWorld w_both;
        w_both.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        w_both.create_static_box(3.0f, 0.5f, 0.0f, 0.5f, 0.5f, 0.5f);
        w_both.create_dynamic_capsule(6.0f, 0.85f, 0.0f);
        Enemy archer_cover;
        archer_cover.init(w_both, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                          stand, 1);
        float dmg_cover = 0.0f;
        step_sum(w_both, archer_cover, glm::vec3(6.0f, 0.0f, 0.0f),
                 glm::vec3(0.0f), 30 * 60, dmg_cover);
        std::printf("live: archer + boulder + capsule -> damage %.1f "
                    "(0 = cover still works)\n", dmg_cover);
        if (dmg_cover > 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (arrow through boulder "
                                 "AND capsule)\n");
            return 1;
        }
    }

    // ── 12) РЕГРЕССИЯ «лучник бьёт за камнем» (ревью-6). Корень —
    // НЕ враг, а ФИЗИКА ПРОПОВ: рендер ставит валун на пол через
    // y_offset=-bounds_min.y, а хулл zone_build центрировал по AABB
    // без сдвига → камень «утоплен» на полроста: вершина хулла
    // boulder01 0.75 м при видимых 1.49. Луч выстрела (плоский y=1.0)
    // летел НАД утопленным хуллом. Проверка ПРЯМЫМ ЛУЧОМ (как в
    // zone_test 5f, но тут валун КАК В ИГРЕ: бокс H=1.49, поворот
    // 25°): плоский y=1.0 обязан перехватываться НАД полом (>0.9) —
    // утопленный хулл пропускал луч над камнем.
    // ПОВЕДЕНИЕ (память цели, ревью-7): валун ростом 1.49 закрывает
    // и ЛОС — старый тест «проходил» лишь из-за амнезии (лучник
    // мгновенно уходил домой → 0 урона). Теперь: LOS потерян →
    // Search → ОБХОДИТ валун и бьёт игрока в упор. Игрок за камнем
    // должен МЕНЯТЬ укрытие — урон > 0 = честный обход, не амнезия.
    {
        const glm::vec3 stand12[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        PhysicsWorld w_rock;
        w_rock.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        // boulder01: world bounds X [-1.00,0.99], Y [-0.74,0.75] —
        // после y_offset на полу: Y [0, 1.49]. Ставим в (3, 0).
        w_rock.create_static_box_rot(3.0f, 0.745f, 0.0f,
                                     0.995f, 0.745f, 0.75f, 25.0f);
        // (1) Геометрия хулла: луч выстрела y=1.0 перехвачен над полом.
        // Скобки-конструкторы, НЕ C compound literals — MSVC C4576.
        const b3Pos ray_origin{0.0f, 1.0f, 0.0f};
        const b3Vec3 ray_delta{6.0f, 0.0f, 0.0f};
        const b3RayResult ray_hit = b3World_CastRayClosest(
            w_rock.world(), ray_origin, ray_delta, b3DefaultQueryFilter());
        std::printf("live: boulder-on-floor ray y=1.0 -> hit=%d h=%.2f "
                    "(must hit >0.9)\n",
                    ray_hit.hit ? 1 : 0, ray_hit.point.y);
        if (!ray_hit.hit || ray_hit.point.y <= 0.9f) {
            std::fprintf(stderr, "enemy_test: FAIL (sunken boulder hull: "
                                 "shot ray passes over)\n");
            return 1;
        }
        // (2) Поведение: игрок за валуном — лучник ищет, обходит, бьёт.
        w_rock.create_dynamic_capsule(6.0f, 0.85f, 0.0f);
        Enemy archer_rock;
        archer_rock.init(w_rock, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                          stand12, 1);
        float dmg_rock = 0.0f;
        step_sum(w_rock, archer_rock, glm::vec3(6.0f, 0.0f, 0.0f),
                 glm::vec3(0.0f), 30 * 60, dmg_rock);
        std::printf("live: boulder flank -> damage %.1f "
                    "(>0 = hunted around, not amnesia)\n", dmg_rock);
        if (dmg_rock <= 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (archer forgot target "
                                 "behind boulder — no search)\n");
            return 1;
        }
    }

    // ── 13) ПАМЯТЬ ЦЕЛИ (ревью-7: «спрятался за камнем — лучник
    // сразу же забывает»). Раньше: потеря зрения → Return ТЕМ ЖЕ
    // КАДРОМ — «мгновенная амнезия». Теперь: kAggroMemory (5 с)
    // враг ПОМНИТ: идёт к последней виденной позиции (LKP), стоит
    // и осматривается; увидел снова — мгновенно в погоню.
    // 13a — широкая стена (за 5 с не обойти): Search живёт ~5 с,
    // НЕ дольше; затем Return → Patrol (вернулся домой).
    // 13b — тонкий столб: враг ОБХОДИТ укрытие, LOS снова чист —
    // атака возобновляется (урон игроку > 0).
    {
        const glm::vec3 stand13[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};

        // 13a: игрок в 10 м (радиус атаки лучника 9 — сперва погоня),
        // 1 с погони → стена x=[4,5] z=[-15,15] ростом 2.5 м между.
        PhysicsWorld w_wall;
        w_wall.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Enemy archer13;
        archer13.init(w_wall, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                      stand13, 1);
        step(w_wall, archer13, glm::vec3(10.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 60);   // 1 с: погоня при чистом LOS
        if (archer13.state() != unav::EnemyState::Attack) {
            std::fprintf(stderr, "enemy_test: FAIL (13a setup: state %d, "
                                 "expected Attack)\n",
                         static_cast<int>(archer13.state()));
            return 1;
        }
        // Стена во всю ширину (не обойти за память): LOS перекрыт.
        w_wall.create_static_box(4.5f, 1.25f, 0.0f, 0.5f, 1.25f, 15.0f);
        step(w_wall, archer13, glm::vec3(10.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 30);   // 0.5 с
        std::printf("memory: wall up -> state %d (Search = remembers)\n",
                    static_cast<int>(archer13.state()));
        if (archer13.state() != unav::EnemyState::Search) {
            std::fprintf(stderr, "enemy_test: FAIL (13a: instant forget — "
                                 "no Search, state %d)\n",
                         static_cast<int>(archer13.state()));
            return 1;
        }
        // Идёт К последней виденной позиции (LKP = игрок 10 м):
        // движение к стене/игроку, а не домой.
        const float x0 = archer13.render_position().x;
        step(w_wall, archer13, glm::vec3(10.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 120);   // 2 с поиска
        const float x1 = archer13.render_position().x;
        std::printf("memory: search moves to LKP: x %.2f -> %.2f\n", x0, x1);
        if (x1 - x0 < 0.5f) {
            std::fprintf(stderr, "enemy_test: FAIL (13a: not moving to "
                                 "last-known position)\n");
            return 1;
        }
        // Память истекла (5 с + запас): Search закончен.
        step(w_wall, archer13, glm::vec3(10.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 180);   // ещё 3 с
        std::printf("memory: after expire state %d (not Search)\n",
                    static_cast<int>(archer13.state()));
        if (archer13.state() == unav::EnemyState::Search) {
            std::fprintf(stderr, "enemy_test: FAIL (13a: search never "
                                 "ends — память не истекает)\n");
            return 1;
        }
        // Домой вернулся → патруль.
        step(w_wall, archer13, glm::vec3(10.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 600);   // 10 с на дорогу домой
        if (archer13.state() != unav::EnemyState::Patrol) {
            std::fprintf(stderr, "enemy_test: FAIL (13a: no return home, "
                                 "state %d)\n",
                         static_cast<int>(archer13.state()));
            return 1;
        }

        // 13b: тонкий столб (z ±0.3) — укрытие ОБХОДИМО: враг найдёт
        // игрока за ним и снова начнёт бить. Урон > 0 = «нашёл».
        PhysicsWorld w_pillar;
        w_pillar.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Enemy archerb;
        archerb.init(w_pillar, unav::kEnemyRanged, glm::vec3(0.0f, 1.0f, 0.0f),
                     stand13, 1);
        // Игрок в 6 м: сперва LOS чист (столба нет) — погоня.
        step(w_pillar, archerb, glm::vec3(6.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 60);
        // Столб между (x=3, z ±0.3, рост 2.5): LOS перекрыт → Search.
        w_pillar.create_static_box(3.0f, 1.25f, 0.0f, 0.5f, 1.25f, 0.3f);
        step(w_pillar, archerb, glm::vec3(6.0f, 0.0f, 0.0f),
             glm::vec3(0.0f), 30);
        if (archerb.state() != unav::EnemyState::Search) {
            std::fprintf(stderr, "enemy_test: FAIL (13b setup: no Search, "
                                 "state %d)\n",
                         static_cast<int>(archerb.state()));
            return 1;
        }
        // 4 с: обходит столб (LOS снова чист) → атака + урон.
        float dmg13b = 0.0f;
        step_sum(w_pillar, archerb, glm::vec3(6.0f, 0.0f, 0.0f),
                 glm::vec3(0.0f), 240, dmg13b);
        std::printf("memory: pillar round-up -> state %d, damage %.1f "
                    "(>0 = found and shooting)\n",
                    static_cast<int>(archerb.state()), dmg13b);
        if (dmg13b <= 0.0f) {
            std::fprintf(stderr, "enemy_test: FAIL (13b: found player but "
                                 "never shot)\n");
            return 1;
        }
    }

    std::printf("enemy_test: PASS\n");
    return 0;
}
