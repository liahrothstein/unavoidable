// Этап 7.7, тест дебаффов смертей (PlayerDebuffs + интеграция vitals
// игрока). Логика чистая — headless, как toast_test/hover_test; блок
// Player — с физическим миром, как player_move_test (капсула на полу).
// Критерии PASS:
//   1) множители от числа смертей: 0 смертей → все 1; линейный стак
//      (−15% HP-капа, −10% стамины-капа, −15% регена за смерть);
//   2) ПОЛЫ: HP-кап не падает ниже 25%, стамина/реген — ниже 40%
//      (счётчик смертей растёт и дальше — эффект упирается в пол,
//      «закидать врага телами» дорого, но героя не выключает);
//   3) clear() (сон/NPC по GDD §4.3) — счётчик и множители в ноль;
//   4) Player::set_vitals: эффективный кап стамины; спринт жжёт бак
//      ДО НОВОГО нуля (выдох), реген идёт × множитель дебаффов,
//      выдох гаснет на половине ЭФФЕКТИВНОГО капа, бак капится
//      эффективным капом (не номиналом тюнинга).

#include <algorithm>   // std::min/std::max: MSVC не тянет их из <cmath>
                     // (C2039 — winfix как в player_move_test)
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "debuffs.h"
#include "input.h"
#include "physics_world.h"
#include "player.h"

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr int kSubSteps = 4;

int g_failures = 0;

void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  ok: %s\n", what);
    } else {
        std::printf("  FAIL: %s\n", what);
        ++g_failures;
    }
}

bool near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

}  // namespace

int main() {
    using namespace unav;
    using unav::InputState;
    using unav::PhysicsWorld;
    using unav::Player;
    std::printf("debuff_test: PlayerDebuffs + vitals\n");

    // ── 1) Множители по смертям ─────────────────────────────────────────
    {
        PlayerDebuffs d;
        check(d.deaths() == 0 && near(d.hp_max_mul(), 1.0f) &&
                  near(d.stamina_max_mul(), 1.0f) &&
                  near(d.stamina_regen_mul(), 1.0f),
              "0 смертей: множители 1 (базовые капы)");

        // Ожидания: HP-кап 1-.15n, стамина 1-.10n, реген 1-.15n.
        const float hp_exp[10] = {1.0f, 0.85f, 0.70f, 0.55f, 0.40f, 0.25f,
                                  0.25f, 0.25f, 0.25f, 0.25f};
        const float st_exp[10] = {1.0f, 0.90f, 0.80f, 0.70f, 0.60f, 0.50f,
                                  0.40f, 0.40f, 0.40f, 0.40f};
        const float rg_exp[10] = {1.0f, 0.85f, 0.70f, 0.55f, 0.40f, 0.40f,
                                  0.40f, 0.40f, 0.40f, 0.40f};
        bool stack_ok = true;
        for (int n = 1; n <= 9; ++n) {
            d.on_death();
            if (d.deaths() != n || !near(d.hp_max_mul(), hp_exp[n]) ||
                !near(d.stamina_max_mul(), st_exp[n]) ||
                !near(d.stamina_regen_mul(), rg_exp[n])) {
                std::printf("    смерть %d: hp %.3f (ожидал %.3f), st %.3f "
                            "(ожидал %.3f), regen %.3f (ожидал %.3f)\n",
                            n, d.hp_max_mul(), hp_exp[n],
                            d.stamina_max_mul(), st_exp[n],
                            d.stamina_regen_mul(), rg_exp[n]);
                stack_ok = false;
            }
        }
        check(stack_ok, "стак 1..9: −15% HP/реген, −10% стамины за смерть");
        check(near(d.hp_max_mul(), 0.25f) && near(d.stamina_max_mul(), 0.40f) &&
                  near(d.stamina_regen_mul(), 0.40f),
              "полы: HP 25%, стамина/реген 40% (дальше счётчик растёт, эффект нет)");
    }

    // ── 2) clear(): сон/NPC снимает проклятие ───────────────────────────
    {
        PlayerDebuffs d;
        for (int i = 0; i < 4; ++i) {
            d.on_death();
        }
        d.clear();
        check(d.deaths() == 0 && near(d.hp_max_mul(), 1.0f) &&
                  near(d.stamina_max_mul(), 1.0f) &&
                  near(d.stamina_regen_mul(), 1.0f),
              "clear() после 4 смертей: счётчик и множители в ноль");
    }

    // ── 3) Player: эффективные капы vitals (интеграция) ─────────────────
    {
        // Мир как в player_move_test: пол + периметр (упасть нельзя).
        PhysicsWorld world;
        world.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        Player player;
        if (!player.init(world, glm::vec3(0.0f, 4.0f, 0.0f))) {
            std::fprintf(stderr, "debuff_test: player init failed\n");
            return 1;
        }
        check(near(player.stamina_max(), player.tuning().stamina_max),
              "init: эффективный кап = номинал тюнинга (смертей нет)");

        // «Две смерти»: HP-кап 70, стамина-кап 80, реген ×0.70.
        const float st_cap = player.tuning().stamina_max * 0.80f;
        player.set_vitals(st_cap, 0.70f);
        check(near(player.stamina_max(), st_cap) &&
                  near(player.stamina(), st_cap),
              "set_vitals: кап 80, бак восстановлен до нового капа");

        // Спринт жжёт бак ДО НУЛЯ (дрейн от смертей не зависит) → выдох.
        // Стоп по ФЛАГУ (шаг перехода через ноль ставит бак ровно в 0):
        // лишние шаги спринта после нуля уже РЕГЕНЯТ (Sprint отпущен не
        // был бы в игре — а в тесте шагать дальше нельзя).
        InputState sprint{};
        sprint.held[static_cast<std::size_t>(Action::Sprint)] = true;
        sprint.held[static_cast<std::size_t>(Action::MoveForward)] = true;
        int drain_steps = 0;
        while (!player.exhausted() && drain_steps < 60 * 10) {
            player.fixed_update(sprint, world, glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(1.0f, 0.0f, 0.0f),
                                glm::vec3(0.0f, 0.0f, -1.0f), kDt);
            ++drain_steps;
        }
        std::printf("    дрейн: %d шагов (%.2f с при 20/с)\n",
                    drain_steps, drain_steps * kDt);
        check(player.exhausted() && near(player.stamina(), 0.0f, 1e-3f),
              "спринт высадил урезанный бак в ноль → выдох");

        // Реген в фазе выдоха × 0.70: 5/с * 0.7 = 3.5/с; за 2 с ≈ +7.
        InputState idle{};
        for (int step = 0; step < 120; ++step) {
            player.fixed_update(idle, world, glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(1.0f, 0.0f, 0.0f),
                                glm::vec3(0.0f, 0.0f, -1.0f), kDt);
        }
        check(player.exhausted() && near(player.stamina(), 7.0f, 0.1f),
              "реген выдоха ×0.70 (~3.5/с), фаза ещё держится");

        // Выдох гаснет на половине ЭФФЕКТИВНОГО капа (40 из 80):
        // добираем фазой выдоха до 40, обычным регеном (15×0.7=10.5/с)
        // до капа. 80-7 = 73: 33 с × 3.5/с ≈ 40, дальше 4 с × 10.5/с.
        for (int step = 0; step < 60 * 40; ++step) {
            player.fixed_update(idle, world, glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(1.0f, 0.0f, 0.0f),
                                glm::vec3(0.0f, 0.0f, -1.0f), kDt);
            if (!player.exhausted()) {
                std::printf("    выдох снят на стамине %.1f (полкапа %.1f)\n",
                            player.stamina(), st_cap * 0.5f);
                break;
            }
        }
        check(!player.exhausted(),
              "выдох снят на половине ЭФФЕКТИВНОГО капа");
        for (int step = 0; step < 60 * 8; ++step) {
            player.fixed_update(idle, world, glm::vec3(0.0f, 0.0f, -1.0f),
                                glm::vec3(1.0f, 0.0f, 0.0f),
                                glm::vec3(0.0f, 0.0f, -1.0f), kDt);
        }
        check(near(player.stamina(), st_cap, 0.01f),
              "бак капится эффективным капом (не номиналом)");

        // Ужесточение капа при живом баке: 40 > новый кап 30 → зажим.
        // (Путь смерти: App зовёт set_vitals → GDD «снижение максимального
        // и текущего» — текущий не может висеть выше капа.)
        player.set_vitals(30.0f, 1.0f);   // refill-семантика см. player.h
        check(near(player.stamina(), 30.0f) && near(player.stamina_max(), 30.0f),
              "пересчёт капа вниз: бак по новому капу");
    }

    if (g_failures == 0) {
        std::printf("debuff_test: PASS\n");
        return 0;
    }
    std::printf("debuff_test: %d FAIL\n", g_failures);
    return 1;
}
