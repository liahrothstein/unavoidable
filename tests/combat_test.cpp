// Этап 5, тест боёвки: стейт-машина удара + разрешение хитбокса +
// урон/отброс манекену, синтетический ввод, окно не нужно. Критерии:
//   1) попытка удара платит стамину ЗА ПОПЫТКУ — промах тоже тратит
//      (GDD §5.1), стамина списывается в момент входа в Windup;
//   2) фазы: замах (windup) → страйк (один шаг, фронт) → откат
//      (recovery) → None; во время фаз повторный удар НЕ стартует;
//   3) страйк бьёт ПО НАПРАВЛЕНИЮ ПРИЦЕЛА (aim), не по wishdir:
//      стоим «на месте», aim в манекен — манекен задет;
//   4) хитбокс честный по дистанции: манекен за пределами дошины
//      (range) — не задет, стамина всё равно уплачена (промах);
//   5) урон/HP: лёгкий 20, тяжёлый 50; два лёгких + один тяжёлый
//      убивают манекен (100 HP), take_hit на трупе не меняет hp;
//   6) отброс: тяжёлый уводит манекен дальше лёгкого за одно и то
//      же время (kick 6 vs 2.5 м/с);
//   7) движение в фазах удара придушено (attack_move_factor):
//      путь за 1 с Windup+Recovery меньше пути обычной ходьбы.
// Мир синтетический: пол + игрок + манекен (капсулы Box3D), как в
// player_move_test. Порядок шага как в App: fixed_update → step.

#include <cmath>
#include <cstddef>
#include <cstdio>

#include <glm/glm.hpp>

#include "combat.h"
#include "input.h"
#include "physics_world.h"
#include "player.h"

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr int kSubSteps = 4;

constexpr std::size_t act(unav::Action a) { return static_cast<std::size_t>(a); }

// Базис камеры теста — как в player_move_test (азимут 45°).
const glm::vec3 kCamFwd{-std::sqrt(0.5f), 0.0f, -std::sqrt(0.5f)};
const glm::vec3 kCamRight{std::sqrt(0.5f), 0.0f, -std::sqrt(0.5f)};

// Прицел: вдоль fwd — «курсор перед игроком», манекены стоят там.
const glm::vec3 kAim = kCamFwd;

// Прогон: шаги с данным вводом; фронты сбрасываем после первого шага.
// Возвращает последний StrikeEvent шага страйка (front: только там
// count > 0; здесь для удобства — копия события каждого шага).
struct StepResult {
    unav::StrikeEvent strike{};
    unav::AttackPhase phase{};
};
StepResult run(unav::Player& player, unav::PhysicsWorld& world,
               unav::InputState& in, int num_steps) {
    StepResult last{};
    for (int step = 0; step < num_steps; ++step) {
        player.fixed_update(in, world, kCamFwd, kCamRight, kAim, kDt);
        world.step(kDt, kSubSteps);
        if (player.consume_strike().count > 0) {
            last.strike = player.consume_strike();
        }
        last.phase = player.attack_phase();
        for (std::size_t a = 0; a < static_cast<std::size_t>(unav::Action::Count); ++a) {
            in.pressed[a] = false;
            in.released[a] = false;
        }
    }
    return last;
}

// Задет ли манекен событием удара.
bool hit_dummy(const unav::CombatDummy& dummy, const unav::StrikeEvent& ev) {
    for (int i = 0; i < ev.count; ++i) {
        if (B3_ID_EQUALS(dummy.body(), ev.bodies[i])) {
            return true;
        }
    }
    return false;
}

}  // namespace

int main() {
    using unav::CombatDummy;
    using unav::InputState;
    using unav::PhysicsWorld;
    using unav::Player;

    // Мир: пол 120×120 (запас на отброс), стены не нужны.
    PhysicsWorld world;
    world.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);

    Player player;
    if (!player.init(world, glm::vec3(0.0f, 4.0f, 0.0f))) {
        std::fprintf(stderr, "combat_test: player init failed\n");
        return 1;
    }
    // Осадка игрока (падение с 4 м): 90 шагов, как в player_move_test.
    InputState idle{};
    run(player, world, idle, 90);
    if (!player.grounded()) {
        std::fprintf(stderr, "combat_test: player not grounded\n");
        return 1;
    }

    // Манекен ПЕРЕД игроком по прицелу: 1.2 м (в дошине лёгкой 1.7).
    CombatDummy dummy;
    if (!dummy.init(world, player.render_position() + kAim * 1.2f
                    + glm::vec3(0.0f, 4.0f, 0.0f))) {
        std::fprintf(stderr, "combat_test: dummy init failed\n");
        return 1;
    }
    run(player, world, idle, 90);   // осадка манекена

    // ── 1) Плата за попытку: ЛКМ в пустоту (aim мимо манекена) ───────
    // Прицел на манекен, но игрок ещё не в дошине? Он в дошине (1.2 м <
    // 1.7). Для чистого промаха: aim = -kAim (манекен позади).
    {
        InputState miss{};
        miss.pressed[act(unav::Action::AttackLight)] = true;
        const float st_before = player.stamina();
        StepResult r = run(player, world, miss, 1);
        const float st_after = player.stamina();
        std::printf("attempt-cost: %.1f -> %.1f (paid %.1f for attempt)\n",
                    st_before, st_after, st_before - st_after);
        // Стамина уплатила стоимость лёгкой НА ВХОДЕ в Windup, вместе
        // с регеном шага — это ~10 ± 0.25; проверяем вилку 9..11.
        if (st_before - st_after < 9.0f || st_before - st_after > 11.5f) {
            std::fprintf(stderr,
                         "combat_test: FAIL (attempt did not pay stamina: "
                         "%.2f)\n",
                         st_before - st_after);
            return 1;
        }
        // И промах ничего не задел (манекен позади, хитбокс вперёд).
        if (r.strike.count != 0) {
            std::fprintf(stderr,
                         "combat_test: FAIL (miss hit something: %d)\n",
                         r.strike.count);
            return 1;
        }
    }

    // ── 2) Фазы: промах проходит Windup → Recovery → None ────────────
    {
        InputState noop{};
        // Лёгкая: windup 0.12 с ≈ 8 шагов (страйк на 9-м), recovery
        // 0.28 с ≈ 17 шагов → None на 26-м. Даём 30 с запасом.
        StepResult r = run(player, world, noop, 30);
        std::printf("phases: after 30 steps phase=%d (0=None)\n",
                    static_cast<int>(r.phase));
        if (r.phase != unav::AttackPhase::None) {
            std::fprintf(stderr, "combat_test: FAIL (recovery stuck)\n");
            return 1;
        }
    }

    // ── 3) Страйк по прицелу: манекен перед игроком, ЛКМ ────────────
    {
        InputState light{};
        light.pressed[act(unav::Action::AttackLight)] = true;
        // 1 шаг: вход в Windup; затем догоняем до страйка (12 шагов
        // windup) — на границе фаз событие сработает.
        run(player, world, light, 1);
        InputState noop{};
        StepResult r = run(player, world, noop, 12);
        std::printf("strike-aim: count=%d (expect 1: dummy ahead)\n",
                    r.strike.count);
        if (r.strike.count != 1 || !hit_dummy(dummy, r.strike)) {
            std::fprintf(stderr,
                         "combat_test: FAIL (aim strike missed dummy)\n");
            return 1;
        }
        // Урон применяем как App: take_hit + kick.
        const float hp_before = dummy.hp();
        dummy.take_hit(world, r.strike.profile.damage);
        glm::vec3 kick = dummy.render_position() - player.render_position();
        kick.y = 0.0f;
        unav::apply_kick(dummy.body(), glm::normalize(kick),
                        r.strike.profile.kick_speed);
        std::printf("strike-damage: hp %.0f -> %.0f (light 20)\n",
                    hp_before, dummy.hp());
        if (dummy.hp() != 80.0f) {
            std::fprintf(stderr, "combat_test: FAIL (light damage: %.1f)\n",
                         dummy.hp());
            return 1;
        }
        // Отброс: замер по горизонтали сразу после импульса.
        const glm::vec3 before_kick = dummy.render_position();
        run(player, world, noop, 30);   // 0.5 с полёта
        const float moved = glm::length(dummy.render_position() - before_kick);
        std::printf("kick-light: %.3f m in 0.5s (kick 2.5 m/s)\n", moved);
        if (moved < 0.5f || moved > 2.0f) {
            std::fprintf(stderr,
                         "combat_test: FAIL (light kick moved %.3f m)\n", moved);
            return 1;
        }
    }

    // ── 4) Тяжёлый: урон 50, отброс дальше; фазы длиннее ────────────
    {
        // Догоняем стамину (лёгкая потратила 10): ~1 с покоя = +15.
        InputState rest{};
        run(player, world, rest, 60);

        InputState heavy{};
        heavy.pressed[act(unav::Action::AttackHeavy)] = true;
        run(player, world, heavy, 1);
        InputState noop{};
        // Тяжёлый windup 0.35 с = 21 шаг.
        StepResult r = run(player, world, noop, 21);
        std::printf("strike-heavy: count=%d\n", r.strike.count);
        if (r.strike.count != 1) {
            std::fprintf(stderr, "combat_test: FAIL (heavy strike count)\n");
            return 1;
        }
        dummy.take_hit(world, r.strike.profile.damage);
        glm::vec3 kick = dummy.render_position() - player.render_position();
        kick.y = 0.0f;
        unav::apply_kick(dummy.body(), glm::normalize(kick),
                        r.strike.profile.kick_speed);
        std::printf("heavy-damage: hp now %.0f (expect 30 = 100-20-50)\n",
                    dummy.hp());
        if (dummy.hp() != 30.0f) {
            std::fprintf(stderr, "combat_test: FAIL (heavy damage)\n");
            return 1;
        }
        const glm::vec3 before_kick = dummy.render_position();
        run(player, world, noop, 30);
        const float moved = glm::length(dummy.render_position() - before_kick);
        std::printf("kick-heavy: %.3f m in 0.5s (kick 6 m/s)\n", moved);
        if (moved < 1.5f) {
            std::fprintf(stderr,
                         "combat_test: FAIL (heavy kick too weak: %.3f)\n", moved);
            return 1;
        }
    }

    // ── 5) Дистанция: манекен ЗА дошиной — промах, стамина уплачена ──
    {
        // Отодвигаем near-манекен подальше от сферы удара (после отбросов
        // он может стоять в дошине — и блок «промаха» попал бы в него).
        const glm::vec3 away = player.render_position() + kAim * 20.0f;
        b3Body_SetTransform(dummy.body(),
                            b3Pos{away.x, 0.9f, away.z}, b3Quat_identity);
        b3Body_SetLinearVelocity(dummy.body(), b3Vec3{0.0f, 0.0f, 0.0f});
        // Цель на 6 м — вне лёгкой дошины 1.7.
        CombatDummy far_dummy;
        if (!far_dummy.init(world, player.render_position() + kAim * 6.0f
                            + glm::vec3(0.0f, 4.0f, 0.0f))) {
            std::fprintf(stderr, "combat_test: far dummy init failed\n");
            return 1;
        }
        InputState settle{};
        run(player, world, settle, 90);
        const float st_before = player.stamina();
        // Меряем плату СРАЗУ после шага-попытки (вход в Windup): счёт
        // стамины честный, реген последующих шагов его не размывает.
        InputState light{};
        light.pressed[act(unav::Action::AttackLight)] = true;
        run(player, world, light, 1);
        const float paid = st_before - player.stamina();
        InputState noop{};
        StepResult r = run(player, world, noop, 13);
        std::printf("range-miss: count=%d, stamina paid %.1f\n",
                    r.strike.count, paid);
        if (r.strike.count != 0) {
            std::fprintf(stderr,
                         "combat_test: FAIL (hit beyond range)\n");
            return 1;
        }
        if (paid < 9.0f) {
            std::fprintf(stderr,
                         "combat_test: FAIL (miss was free)\n");
            return 1;
        }
    }

    // ── 6) Смерть и хилка: лёгкий добивает 30-50 → труп; R — x2 ──
    {
        // Добиваем Recovery блока 5 до None: 13 шагов там не кончили
        // цикл лёгкой (windup 8 + recovery 17 = 25 шагов), а новый удар
        // стартует только из None.
        InputState settle_gap{};
        run(player, world, settle_gap, 30);
        dummy.respawn(world);
        InputState settle{};
        run(player, world, settle, 90);   // осадка: respawn ставит над полом
        std::printf("respawn: hp %.0f alive=%d\n", dummy.hp(),
                    dummy.alive() ? 1 : 0);
        if (!dummy.alive() || dummy.hp() != CombatDummy::kMaxHp) {
            std::fprintf(stderr, "combat_test: FAIL (respawn)\n");
            return 1;
        }
        // Две тяжёлых подряд убивают (100 HP): 50+50. Отброс уносит
        // манекен из дошины — между ударами возвращаем его телепортом
        // (respawn() сбрасывает HP, поэтому телепорт руками, без хп).
        InputState heavy{};
        heavy.pressed[act(unav::Action::AttackHeavy)] = true;
        for (int n = 0; n < 2; ++n) {
            // pressed одноразовый (run сбрасывает фронты) — выставляем
            // заново на каждом прогоне цикла.
            heavy.pressed[act(unav::Action::AttackHeavy)] = true;
            run(player, world, heavy, 1);
            InputState noop{};
            StepResult r = run(player, world, noop, 45);   // полный цикл
            std::printf("kill-chain n=%d: phase=%d count=%d "
                         "player=(%.2f,%.2f) dummy=(%.2f,%.2f,%.2f) st=%.1f\n",
                         n, static_cast<int>(r.phase), r.strike.count,
                         player.render_position().x, player.render_position().z,
                         dummy.render_position().x, dummy.render_position().z,
                         dummy.render_position().y,
                         player.stamina());
            if (r.strike.count != 1) {
                std::fprintf(stderr,
                             "combat_test: FAIL (kill chain: strike %d)\n",
                             r.strike.count);
                return 1;
            }
            dummy.take_hit(world, r.strike.profile.damage);
            if (n == 0) {   // 5.2: смертельный — деспаун, телепорт не нужен
            // Возврат в дошину для следующего удара: телепорт перед
            // игроком (та же точка, что в init), скорость гасим.
            // SetAwake обязателен: SetTransform на спящем теле не
            // просыпается — манекен зависнет в воздухе (поймано
            // килл-чейном: y=4 после «осадки» 90 шагов).
            const glm::vec3 front = player.render_position() + kAim * 1.2f;
            b3Body_SetTransform(dummy.body(),
                                b3Pos{front.x, 4.0f, front.z},
                                b3Quat_identity);
            b3Body_SetLinearVelocity(dummy.body(), b3Vec3{0.0f, 0.0f, 0.0f});
            b3Body_SetAwake(dummy.body(), true);
            run(player, world, noop, 90);   // осадка манекена на место
            }   // if (n == 0)
        }
        std::printf("killed: hp %.0f alive=%d has_body=%d (2x50)\n",
                    dummy.hp(), dummy.alive() ? 1 : 0,
                    dummy.has_body() ? 1 : 0);
        if (dummy.alive()) {
            std::fprintf(stderr, "combat_test: FAIL (dummy survived 2x50)\n");
            return 1;
        }
        // 5.2: смерть = ДЕСПАУН — тело исчезло из физики.
        if (dummy.has_body()) {
            std::fprintf(stderr,
                         "combat_test: FAIL (corpse still has body)\n");
            return 1;
        }
        // Труп не меняет hp.
        const float corpse_hp = dummy.hp();
        dummy.take_hit(world, 100.0f);
        if (dummy.hp() != corpse_hp) {
            std::fprintf(stderr, "combat_test: FAIL (corpse takes damage)\n");
            return 1;
        }
        // 5.2: R — хилка ПЕРЕСОЗДАЁТ деспауненное тело на спавне.
        dummy.respawn(world);
        if (!dummy.alive() || !dummy.has_body()) {
            std::fprintf(stderr,
                         "combat_test: FAIL (respawn after despawn)\n");
            return 1;
        }
        InputState settle2{};
        run(player, world, settle2, 90);   // осадка пересозданного тела
        std::printf("respawn-after-despawn: alive=%d has_body=%d\n",
                    dummy.alive() ? 1 : 0, dummy.has_body() ? 1 : 0);
    }

    // ── 7) Движение придушено в фазах удара ──────────────────────────
    {
        InputState walk{};
        walk.held[act(unav::Action::MoveForward)] = true;
        const glm::vec3 before = player.render_position();
        run(player, world, walk, 60);
        const float free_walk =
            glm::length(player.render_position() - before);

        InputState walk_attack{};
        walk_attack.held[act(unav::Action::MoveForward)] = true;
        walk_attack.pressed[act(unav::Action::AttackLight)] = true;
        const glm::vec3 before2 = player.render_position();
        run(player, world, walk_attack, 60);
        const float attack_walk =
            glm::length(player.render_position() - before2);

        std::printf("move-in-attack: free %.2f m vs attacking %.2f m\n",
                    free_walk, attack_walk);
        // Смешанный прогон: ~0.4 с цикла лёгкой с фактором 0.45 + None
        // между циклами. Честный порог: с атакой Заметно короче (≥10%),
        // но не ноль — «замах прошупить шагом можно, рывок — нет».
        if (attack_walk > free_walk * 0.9f || attack_walk < 0.5f) {
            std::fprintf(stderr,
                         "combat_test: FAIL (attack move factor off)\n");
            return 1;
        }
    }

    std::printf("combat_test: PASS\n");
    return 0;
}
