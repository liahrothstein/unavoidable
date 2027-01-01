// Этап 2.2, тест движения: игрок-капсула управляется синтетическим вводом —
// окно не нужно. Закрепляет «ощущение» из PlayerTuning и правила мира
// Diablo-типа, чтобы правки физики/ввода не молча ломали геймплей.
// Критерии PASS:
//   1) camera-relative WASD: базис камеры повёрнут (fwd ≠ −Z) — W уводит
//      вдоль fwd, D — вдоль right; мировые оси больше не при делах;
//   2) спринт быстрее ходьбы (дистанция за 1 с больше на ≥30%);
//   2a) стамина (этап 4): 6 с беспрерывного спринта → скорость падает
//       к ходьбе (бак 100, дрён 20/с); 6 с покоя → спринт снова
//       работает (гистерезис 10/25 не мигает); присед без движения
//       восстанавливает стамину;
//   3) присед: рост падает 1.7 → 1.1 м, скорость ниже ходьбы; под низким
//      потолком встать нельзя, при отступе — встаёт (can_stand через
//      overlap); без потолка — встаёт сразу;
//   4) невидимая стена: разгон в край пола — XZ-позиция не покидает
//      пределы пола (Diablo-правило: упасть с обрыва нельзя);
//   5) без ввода игрок стоит на месте (скорость XZ < 0.05 м/с);
//   6) этап 7.5 — модель героя: facing_yaw к ПРИЦЕЛУ (+X → π/2, −Z → π;
//      вырожденный aim держит прошлый yaw, не NaN), bob походки
//      осциллирует и НЕ выше амплитуды тюнинга, на покое затухает в ~0.
//
// Ввод синтетический: InputState заполняем руками, SDL-событий нет —
// Player::fixed_update читает только held/pressed и базис камеры, этого
// достаточно. Базис камеры в тесте задаём явно (как Camera при азимуте
// 45°: fwd = (−√2/2, 0, −√2/2), right = (√2/2, 0, −√2/2)) — Player
// принимает его параметром и не знает про класс Camera.

#include <algorithm>   // std::min/std::max: MSVC не тянет их из <cmath>
                     // (C2039 — как в player.cpp winfix); gcc/clang безразличен
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "input.h"
#include "physics_world.h"
#include "player.h"

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr int kSubSteps = 4;

constexpr std::size_t act(unav::Action a) { return static_cast<std::size_t>(a); }

// Базис камеры для теста: азимут 45°, как в игре (Camera при kAzimuth=45°).
// fwd — «вверх экрана», right — «вправо экрана» (знаки сверены с
// Camera::forward_xz/right_xz: fwd = normalize(target − eye), right =
// cross(fwd, up)).
const glm::vec3 kCamFwd{-std::sqrt(0.5f), 0.0f, -std::sqrt(0.5f)};
const glm::vec3 kCamRight{std::sqrt(0.5f), 0.0f, -std::sqrt(0.5f)};

// Прогон: num_steps фиксированных шагов с данным состоянием ввода.
// pressed сбрасываем после первого шага (как Input::end_frame в App).
void run(unav::Player& player, unav::PhysicsWorld& world,
         unav::InputState& in, int num_steps, double* out_y = nullptr,
         double* out_dist = nullptr) {
    const double start_z = player.render_position().z;
    for (int step = 0; step < num_steps; ++step) {
        player.fixed_update(in, world, kCamFwd, kCamRight, kCamFwd, kDt);
        world.step(kDt, kSubSteps);
        for (std::size_t a = 0; a < static_cast<std::size_t>(unav::Action::Count); ++a) {
            in.pressed[a] = false;   // фронты живут один шаг, как end_frame
        }
    }
    if (out_y != nullptr) *out_y = player.render_position().y;
    if (out_dist != nullptr) *out_dist = player.render_position().z - start_z;
}

}  // namespace

int main() {
    using unav::InputState;
    using unav::PhysicsWorld;
    using unav::Player;

    // Мир как в игре: пол + невидимые стены по периметру (полуразмер 60).
    PhysicsWorld world;
    world.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
    constexpr float kEdge = 60.0f;          // край пола
    constexpr float kWallHalf = 0.5f;
    constexpr float kWallH = 4.0f;
    const float wall_cy = -0.5f + kWallH / 2.0f;
    const float wall_len = kEdge + kWallHalf;
    world.create_static_box(0.0f, wall_cy, -(kEdge + kWallHalf), wall_len, kWallH / 2.0f, kWallHalf);
    world.create_static_box(0.0f, wall_cy, +(kEdge + kWallHalf), wall_len, kWallH / 2.0f, kWallHalf);
    world.create_static_box(-(kEdge + kWallHalf), wall_cy, 0.0f, kWallHalf, kWallH / 2.0f, wall_len);
    world.create_static_box(+(kEdge + kWallHalf), wall_cy, 0.0f, kWallHalf, kWallH / 2.0f, wall_len);

    Player player;
    if (!player.init(world, glm::vec3(0.0f, 4.0f, 0.0f))) {
        std::fprintf(stderr, "player_move_test: player init failed\n");
        return 1;
    }

    // Осадка после спавна: 90 шагов (1.5 с) — падение с 4 м и успокоение.
    InputState idle{};
    run(player, world, idle, 90);
    const double y_landed = player.render_position().y;
    std::printf("landed: y=%.4f (expect ~%.2f)\n",
                y_landed,
                static_cast<double>(player.tuning().stand_half_height +
                                    player.tuning().radius));
    if (!player.grounded()) {
        std::fprintf(stderr, "player_move_test: FAIL (not grounded after spawn)\n");
        return 1;
    }

    // Плита низкого потолка (для 3d): ставится СРАЗУ после осадки —
    // позиция игрока в этот момент фиксирована (спавн-центр + осадка
    // на месте). С 4.2.2 спринт после середины снова доступен, и
    // накопленный пробег тестов 4a-4c увёл бы игрока далеко от точки,
    // где старый код ставил плиту «в 3 м вправо» — плита оказывалась
    // не на пути, присед-проход ломался. В 3d игрок телепортом
    // возвращается к плите (как тест стены к краю пола).
    const glm::vec3 settle_pos = player.render_position();
    const glm::vec3 slab_c = settle_pos + kCamRight * 3.0f;
    world.create_static_box(slab_c.x, 1.4f + 0.25f, slab_c.z, 2.0f, 0.25f, 2.0f);

    // 0) Покой: без ввода игрок стоит (пол не утаскивает).
    run(player, world, idle, 60);
    const glm::vec3 still = player.render_position();
    if (std::fabs(still.x) > 0.05 || std::fabs(still.z) > 0.05) {
        std::fprintf(stderr, "player_move_test: FAIL (drifts without input: x=%.3f z=%.3f)\n",
                     still.x, still.z);
        return 1;
    }

    // 1) Camera-relative ходьба: W двигает вдоль kCamFwd, не мировой −Z.
    // При азимуте 45°: W даёт (x,z) → (−d, −d)/√2… меряем компоненты.
    InputState walk{};
    walk.held[act(unav::Action::MoveForward)] = true;
    const glm::vec3 before = player.render_position();
    run(player, world, walk, 60);
    const glm::vec3 after = player.render_position();
    const glm::vec3 moved = after - before;
    const float fwd_dot = glm::dot(glm::normalize(moved), kCamFwd);
    std::printf("walk fwd: moved=(%.3f, %.3f), |moved|=%.3f, dot(fwd)=%.3f\n",
                moved.x, moved.z, glm::length(moved), fwd_dot);
    if (glm::length(moved) < 3.5f) {
        std::fprintf(stderr, "player_move_test: FAIL (walk too slow: %.3f m/s)\n",
                     glm::length(moved));
        return 1;
    }
    if (fwd_dot < 0.99f) {
        std::fprintf(stderr, "player_move_test: FAIL (W not camera-relative: dot=%.3f)\n",
                     fwd_dot);
        return 1;
    }

    // 1b) D — вдоль right; проверка, что A/D не перепутаны.
    InputState strafe{};
    strafe.held[act(unav::Action::MoveRight)] = true;
    const glm::vec3 s_before = player.render_position();
    run(player, world, strafe, 60);
    const glm::vec3 s_moved = player.render_position() - s_before;
    const float right_dot = glm::dot(glm::normalize(s_moved), kCamRight);
    std::printf("strafe right: moved=(%.3f, %.3f), dot(right)=%.3f\n",
                s_moved.x, s_moved.z, right_dot);
    if (glm::length(s_moved) < 3.5f || right_dot < 0.99f) {
        std::fprintf(stderr, "player_move_test: FAIL (D not along camera right: dot=%.3f)\n",
                     right_dot);
        return 1;
    }

    // 2) Спринт: с того же места — дистанция за 1 с больше ходьбы на ≥30%.
    // Меряем заново от текущей точки: телепорт не нужен.
    InputState walk2{};
    walk2.held[act(unav::Action::MoveForward)] = true;
    const glm::vec3 w2_before = player.render_position();
    run(player, world, walk2, 60);
    const float walk_dist = glm::length(player.render_position() - w2_before);

    InputState sprint{};
    sprint.held[act(unav::Action::MoveForward)] = true;
    sprint.held[act(unav::Action::Sprint)] = true;
    const glm::vec3 sp_before = player.render_position();
    run(player, world, sprint, 60);
    const float sprint_dist = glm::length(player.render_position() - sp_before);
    std::printf("sprint: %.3f m vs walk %.3f m (expect ≥ +30%%)\n",
                sprint_dist, walk_dist);
    if (sprint_dist < walk_dist * 1.3f) {
        std::fprintf(stderr, "player_move_test: FAIL (sprint not faster)\n");
        return 1;
    }

    // 4a) Стамина (этап 4.2): 6 с беспрерывного спринта высаживает бак
    // В НОЛЬ (дрейн 20/с × 5 с = 100), латчится exhausted, скорость
    // падает к ходьбе. Шапка дистанции: 5 с бега + 1 с ходьбы + разгон.
    {
        const float walk_speed = player.tuning().walk_speed;
        const float sprint_speed = player.tuning().sprint_speed;
        const glm::vec3 drain_before = player.render_position();
        run(player, world, sprint, 360);   // 6 с при 60 Гц
        const float dist6 = glm::length(player.render_position() - drain_before);
        const float cap = 5.0f * sprint_speed + walk_speed + 2.0f;
        std::printf("stamina-drain: %.3f m in 6s (cap %.2f, walk-only %.2f, "
                    "stamina %.1f)\n",
                    dist6, cap, 6.0f * walk_speed, player.stamina());
        if (dist6 > cap) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (stamina never drains: %.3f > %.2f)\n",
                         dist6, cap);
            return 1;
        }
        // Бак высажен до нуля + флаг exhausted: 6-я секунда — медленный
        // реген 5/с ⇒ стамина ~5, не «в любой точке цикла», как было
        // с гистерезисом (тогда 4a не проверял флаг вовсе).
        if (player.stamina() > 10.0f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (stamina not drained to ~0: %.1f)\n",
                         player.stamina());
            return 1;
        }
        if (!player.exhausted()) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (exhausted not latched at 0)\n");
            return 1;
        }
    }

    // 4b) Выдохся → медленный реген: 2 с покоя дают ~10 стамины
    // (5/с exhausted-реген, НЕ 15/с обычного). Проверяем фактом:
    // после 2 с стамина < 25 — обычный реген дал бы 30.
    {
        const float before_rest = player.stamina();
        run(player, world, idle, 120);   // 2 с покоя
        const float gained = player.stamina() - before_rest;
        std::printf("stamina-exhausted-regen: +%.1f in 2s idle "
                    "(expect ~10 slow, not ~30 normal)\n",
                    gained);
        if (gained > 15.0f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (exhausted regen too fast: "
                         "+%.1f > 15)\n",
                         gained);
            return 1;
        }
        if (!player.exhausted()) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (exhausted cleared before mid)\n");
            return 1;
        }
    }

    // 4b2) Кейс юзера (4.2.2): «красная до примерно середины, потом
    // опять жёлтая и можно бегать снова». Красная фаза живёт ДО
    // stamina_resume (50%): дозреваем покоем до снятия флага, стамина
    // обязана быть ~50 (не «в любой точке»), и СРАЗУ после снятия
    // зажатый Shift+W = СПРИНТ (дистанция спринтовая, стамина дрейнит).
    {
        // Медленный реген 5/с: ~16 → 50 ≈ 7 с, идём шагами до снятия.
        int mid_steps = 0;
        while (player.exhausted() && mid_steps < 600) {
            run(player, world, idle, 60);   // по 1 с
            mid_steps += 60;
        }
        const float mid = player.stamina();
        const float mid01 = mid / player.tuning().stamina_max;
        std::printf("stamina-mid-cross: %.1f (%.0f%% of max) after %d idle "
                    "steps, exhausted=%d\n",
                    mid, mid01 * 100.0f, mid_steps, player.exhausted() ? 1 : 0);
        if (player.exhausted()) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (red phase never ends at mid)\n");
            return 1;
        }
        // Снятие ровно на середине: 45..55% — не раньше и не «у полного».
        if (mid01 < 0.45f || mid01 > 0.55f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (cleared at %.0f%%, not ~50)\n",
                         mid01 * 100.0f);
            return 1;
        }
        // Сразу с середины: Shift+W 1 с = СПРИНТ (не ходьба).
        const glm::vec3 mid_before = player.render_position();
        run(player, world, sprint, 60);
        const float mid_dist =
            glm::length(player.render_position() - mid_before);
        const float walk1 = player.tuning().walk_speed;
        const float sprint1 = player.tuning().sprint_speed;
        std::printf("stamina-mid-sprint: %.3f m in 1s (walk %.2f, sprint %.2f, "
                    "stamina %.1f -> %.1f)\n",
                    mid_dist, walk1, sprint1,
                    mid, player.stamina());
        // Спринт: ближе к спринтовой, чем к ходьбе.
        if (mid_dist <= (walk1 + sprint1) * 0.5f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (still walking after mid-clear: "
                         "%.3f m)\n",
                         mid_dist);
            return 1;
        }
        // Дрейн пошёл: с ~50 за 1 с −20 ⇒ ~30 (реген не мог дать падение).
        if (player.stamina() > mid - 10.0f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (no sprint drain from mid: "
                         "%.1f -> %.1f)\n",
                         mid, player.stamina());
            return 1;
        }
    }

    // 4c) Второй цикл честен: с ~30 (после спринта 4b2) добираем покоем
    // до ПОЛНОГО бака (после середины — обычный 15/с), флаг не стоит;
    // 3 с спринта из полного бака — спринтовая дистанция.
    {
        int full_steps = 0;
        while (player.stamina() < player.tuning().stamina_max - 0.5f
               && full_steps < 1200) {
            run(player, world, idle, 60);
            full_steps += 60;
        }
        std::printf("stamina-full-recover: %.1f after %d idle steps "
                    "(exhausted=%d)\n",
                    player.stamina(), full_steps, player.exhausted() ? 1 : 0);
        if (player.exhausted()
            || player.stamina() < player.tuning().stamina_max - 0.5f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (never reaches full tank)\n");
            return 1;
        }
        const glm::vec3 hy_before = player.render_position();
        run(player, world, sprint, 180);   // 3 с Shift+W из полного бака
        const float hy_dist = glm::length(player.render_position() - hy_before);
        std::printf("stamina-recovered-sprint: 3s sprint: %.3f m "
                    "(stamina now %.1f)\n",
                    hy_dist, player.stamina());
        if (hy_dist < 3.0f * player.tuning().walk_speed) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (sprint not re-enabled: %.3f m)\n",
                         hy_dist);
            return 1;
        }
    }

    // 4d) Частичная трата → ОБЫЧНЫЙ реген (юкзер: «если не до конца —
    // такая, какая сейчас»): после 3-секундного спринта 4c бак ~40;
    // 1 с покоя возвращает +15 (не +5). Exhausted-флаг не ставился.
    {
        // Спринт 3 с из полного бака: −60 ⇒ ~40, exhausted = false.
        if (player.exhausted()) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (unexpected exhausted after "
                         "partial sprint)\n");
            return 1;
        }
        const float before_rest = player.stamina();
        run(player, world, idle, 60);   // 1 с покоя
        const float gained = player.stamina() - before_rest;
        std::printf("stamina-normal-regen: +%.1f in 1s idle "
                    "(expect ~15, not ~5)\n",
                    gained);
        if (gained < 10.0f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (normal regen too slow: "
                         "+%.1f < 10)\n",
                         gained);
            return 1;
        }
    }

    // 4e) Присед-стелс отдыхает: 4 с Ctrl-приседа (стоя на месте) —
    // стамина растёт (реген покоя).
    {
        const float before_rest = player.stamina();
        InputState sit_rest{};
        sit_rest.held[act(unav::Action::Crouch)] = true;
        run(player, world, sit_rest, 240);
        std::printf("stamina-crouch-rest: %.1f -> %.1f\n",
                    before_rest, player.stamina());
        if (player.stamina() <= before_rest) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (crouch does not rest)\n");
            return 1;
        }
    }

    // 3) Присед — hold: Ctrl удерживается = сидим (первый шаг сажает).
    InputState crouch{};
    crouch.held[act(unav::Action::Crouch)] = true;
    run(player, world, crouch, 2);
    if (!player.crouching()) {
        std::fprintf(stderr, "player_move_test: FAIL (crouch did not engage)\n");
        return 1;
    }
    const float stand_h = 2.0f * (player.tuning().stand_half_height + player.tuning().radius);
    const float crouch_h = 2.0f * (player.tuning().crouch_half_height + player.tuning().radius);
    std::printf("crouch: height %.2f → %.2f, y_center=%.4f (legs stay: expect ~%.4f)\n",
                stand_h, crouch_h, player.render_position().y,
                player.tuning().crouch_half_height + player.tuning().radius);
    if (crouch_h >= stand_h) {
        std::fprintf(stderr, "player_move_test: FAIL (crouch does not shrink)\n");
        return 1;
    }
    // Ноги на полу: центр капсулы ≈ crouch_half + radius (0.55).
    if (std::fabs(player.render_position().y - (crouch_h / 2.0f)) > 0.05f) {
        std::fprintf(stderr, "player_move_test: FAIL (crouch lifted legs: y=%.4f)\n",
                     player.render_position().y);
        return 1;
    }

    // 3b) Скорость в приседе: ниже ходьбы (стелс-шаг).
    InputState crouch_walk{};
    crouch_walk.held[act(unav::Action::Crouch)] = true;
    crouch_walk.held[act(unav::Action::MoveForward)] = true;
    const glm::vec3 cw_before = player.render_position();
    run(player, world, crouch_walk, 60);
    const float crouch_dist = glm::length(player.render_position() - cw_before);
    std::printf("crouch-walk: %.3f m in 1s (expect < walk %.3f)\n", crouch_dist, walk_dist);
    if (crouch_dist > walk_dist) {
        std::fprintf(stderr, "player_move_test: FAIL (crouch not slower)\n");
        return 1;
    }

    // 3c) Отпустили Ctrl на открытом месте — встаёт.
    InputState stand_up{};
    stand_up.held[act(unav::Action::Crouch)] = false;
    run(player, world, stand_up, 2);
    if (player.crouching()) {
        std::fprintf(stderr, "player_move_test: FAIL (did not stand up in the open)\n");
        return 1;
    }

    // 3d) Низкий потолок (плита поставлена после осадки, см. выше):
    // присед (рост 1.1) проходит под ней, стоя (1.7) — нет. Отпустили
    // Ctrl под плитой — сидим дальше (can_stand = false); отошли вбок
    // без Ctrl — встали автоматически (can_stand ретраится каждый шаг).
    // Плита ставилась на пути, а не над головой стоящего: иначе Box3D
    // вытолкнет тело из начального пересечения непредсказуемым образом.
    {
        // Телепорт к плите (как тест стены к краю): пробег 4a-4c
        // сместил игрока, а плита стоит у спавн-точки. Встаём в 3 м
        // слева от плиты, идём вправо присед-шагом под неё.
        b3Body_SetTransform(player.body(),
                            b3Pos{slab_c.x - kCamRight.x * 3.0f,
                                  player.render_position().y,
                                  slab_c.z - kCamRight.z * 3.0f},
                            b3Quat_identity);
        InputState sit{};
        sit.held[act(unav::Action::Crouch)] = true;
        sit.held[act(unav::Action::MoveRight)] = true;
        run(player, world, sit, 90);
        if (!player.crouching()) {
            std::fprintf(stderr, "player_move_test: FAIL (cannot crouch under ceiling)\n");
            return 1;
        }
        // Отпустили Ctrl ПОД плитой, стоим — потолок мешает, сидим.
        InputState release{};
        release.held[act(unav::Action::Crouch)] = false;
        run(player, world, release, 10);
        if (!player.crouching()) {
            std::fprintf(stderr, "player_move_test: FAIL (stood up through ceiling!)\n");
            return 1;
        }
        // Идём вправо без Ctrl: под плитой система держит присед, за плитой
        // can_stand = true → авто-вставание в движении.
        InputState away{};
        away.held[act(unav::Action::MoveRight)] = true;
        run(player, world, away, 180);   // 3 с: хватит выйти из-под плиты
        if (player.crouching()) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (cannot stand after leaving ceiling)\n");
            return 1;
        }
        std::printf("crouch/ceiling: blocked under slab, auto-stand after step-away OK\n");
    }

    // 4) Невидимая стена: спринт в край пола ~90 шагов (спавн в центре,
    // до края 60 м; 90 шагов спринта ~10.5 м — не хватает; разгоняем
    // телепортом ближе к краю и спринтим прямо в стену).
    {
        const glm::vec3 pos = player.render_position();
        // Телепорт на 3 м от северного края (z = −60), спринт в стену.
        b3Body_SetTransform(player.body(), b3Pos{pos.x, pos.y, -(kEdge - 3.0f)},
                            b3Quat_identity);
        InputState into_wall{};
        into_wall.held[act(unav::Action::MoveForward)] = true;   // fwd ≈ −Z
        into_wall.held[act(unav::Action::Sprint)] = true;
        run(player, world, into_wall, 180);   // 3 с спринта: 60+ м запаса
        const glm::vec3 after_wall = player.render_position();
        std::printf("wall: z after charge=%.3f (floor edge=%.1f, no fall)\n",
                    after_wall.z, -kEdge);
        if (after_wall.z < -(kEdge + 0.35f)) {   // радиус капсулы — уже «за краем»
            std::fprintf(stderr,
                         "player_move_test: FAIL (fell off the floor: z=%.3f)\n",
                         after_wall.z);
            return 1;
        }
        if (after_wall.y < 0.5f) {   // центр капсулы стоя ~0.85; упал — ~0
            std::fprintf(stderr,
                         "player_move_test: FAIL (fell below floor: y=%.3f)\n",
                         after_wall.y);
            return 1;
        }
    }

    // 6) Этап 7.5: «куда смотрит» + bob — рендер-состояние героя.
    // Телепорт в центр (пробег тестов 4–5 увёл к северной стене — там
    // скорость упирается в периметр и bob-фаза не набирается).
    {
        b3Body_SetTransform(player.body(),
                            b3Pos{0.0f, player.render_position().y, 0.0f},
                            b3Quat_identity);
        InputState idle_aim{};

        // 6a) прицел +X: yaw = atan2(1,0) = π/2 (модель лицом +Z).
        player.fixed_update(idle_aim, world, kCamFwd, kCamRight,
                             glm::vec3(1.0f, 0.0f, 0.0f), kDt);
        world.step(kDt, kSubSteps);
        const float yaw_px = player.facing_yaw();
        std::printf("facing +X: yaw=%.4f (expect %.4f)\n",
                    yaw_px, 3.14159265f / 2.0f);
        if (std::fabs(yaw_px - 3.14159265f / 2.0f) > 1e-3f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (facing +X: %.4f != pi/2)\n",
                         yaw_px);
            return 1;
        }

        // 6b) прицел −Z («север» экрана): yaw = atan2(0,−1) = π.
        player.fixed_update(idle_aim, world, kCamFwd, kCamRight,
                             glm::vec3(0.0f, 0.0f, -1.0f), kDt);
        world.step(kDt, kSubSteps);
        const float yaw_north = player.facing_yaw();
        std::printf("facing -Z: yaw=%.4f (expect %.4f)\n",
                    yaw_north, 3.14159265f);
        if (std::fabs(yaw_north - 3.14159265f) > 1e-3f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (facing -Z: %.4f != pi)\n",
                         yaw_north);
            return 1;
        }

        // 6c) вырожденный прицел (0,0,0): держит прошлый yaw, не NaN.
        const float yaw_kept_before = player.facing_yaw();
        player.fixed_update(idle_aim, world, kCamFwd, kCamRight,
                             glm::vec3(0.0f), kDt);
        world.step(kDt, kSubSteps);
        const float yaw_kept = player.facing_yaw();
        std::printf("facing degenerate: %.4f -> %.4f (kept, no NaN)\n",
                    yaw_kept_before, yaw_kept);
        if (std::isnan(yaw_kept) || std::fabs(yaw_kept - yaw_kept_before) > 1e-6f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (degenerate aim: %.4f -> %.4f)\n",
                         yaw_kept_before, yaw_kept);
            return 1;
        }

        // 6d) ходьба 1 с (aim вперёд): bob осциллирует (разбег ≥ половины
        // амплитуды) и никогда не выходит за амплитуду тюнинга (кап).
        InputState walk_aim{};
        walk_aim.held[act(unav::Action::MoveForward)] = true;
        float bob_min = 0.0f, bob_max = 0.0f;
        for (int step = 0; step < 60; ++step) {
            player.fixed_update(walk_aim, world, kCamFwd, kCamRight,
                                kCamFwd, kDt);
            world.step(kDt, kSubSteps);
            const float bob = player.bob_offset();
            bob_min = std::min(bob_min, bob);
            bob_max = std::max(bob_max, bob);
        }
        const float amp = player.tuning().bob_amplitude;
        std::printf("bob walk: [%.4f, %.4f] (amp %.4f)\n",
                    bob_min, bob_max, amp);
        if (bob_max - bob_min < amp * 0.5f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (bob does not oscillate: "
                         "spread %.4f < %.4f)\n",
                         bob_max - bob_min, amp * 0.5f);
            return 1;
        }
        if (bob_min < -amp - 1e-4f || bob_max > amp + 1e-4f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (bob exceeds amplitude: "
                         "[%.4f, %.4f] vs %.4f)\n",
                         bob_min, bob_max, amp);
            return 1;
        }

        // 6e) покой 1.5 с: амплитуда ушла — bob ≈ 0 (качание не «от секунд»,
        // фаза стоит вместе с героем).
        for (int step = 0; step < 90; ++step) {
            player.fixed_update(idle_aim, world, kCamFwd, kCamRight,
                                kCamFwd, kDt);
            world.step(kDt, kSubSteps);
        }
        const float bob_rest = player.bob_offset();
        std::printf("bob rest: %.5f (expect ~0)\n", bob_rest);
        if (std::fabs(bob_rest) > 0.001f) {
            std::fprintf(stderr,
                         "player_move_test: FAIL (bob does not settle: %.5f)\n",
                         bob_rest);
            return 1;
        }
    }

    std::printf("player_move_test: PASS\n");
    return 0;
}
