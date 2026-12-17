// Этап 2.2, тест движения: игрок-капсула управляется синтетическим вводом —
// окно не нужно. Закрепляет «ощущение» из PlayerTuning и правила мира
// Diablo-типа, чтобы правки физики/ввода не молча ломали геймплей.
// Критерии PASS:
//   1) camera-relative WASD: базис камеры повёрнут (fwd ≠ −Z) — W уводит
//      вдоль fwd, D — вдоль right; мировые оси больше не при делах;
//   2) спринт быстрее ходьбы (дистанция за 1 с больше на ≥30%);
//   3) присед: рост падает 1.7 → 1.1 м, скорость ниже ходьбы; под низким
//      потолком встать нельзя, при отступе — встаёт (can_stand через
//      overlap); без потолка — встаёт сразу;
//   4) невидимая стена: разгон в край пола — XZ-позиция не покидает
//      пределы пола (Diablo-правило: упасть с обрыва нельзя);
//   5) без ввода игрок стоит на месте (скорость XZ < 0.05 м/с).
//
// Ввод синтетический: InputState заполняем руками, SDL-событий нет —
// Player::fixed_update читает только held/pressed и базис камеры, этого
// достаточно. Базис камеры в тесте задаём явно (как Camera при азимуте
// 45°: fwd = (−√2/2, 0, −√2/2), right = (√2/2, 0, −√2/2)) — Player
// принимает его параметром и не знает про класс Camera.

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
        player.fixed_update(in, world, kCamFwd, kCamRight, kDt);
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

    // 3d) Низкий потолок НА ПУТИ игрока: плита (низ на 1.4 м) в 3 м вправо —
    // присед (рост 1.1) проходит под ней, стоя (1.7) — нет. Отпустили Ctrl
    // под плитой — сидим дальше (can_stand = false); отошли вбок без Ctrl —
    // встали автоматически (can_stand ретраится каждый шаг). Плита ставится
    // на пути, а не над головой стоящего: иначе Box3D вытолкнет тело из
    // начального пересечения непредсказуемым образом.
    {
        const glm::vec3 pos = player.render_position();
        const glm::vec3 slab_c = pos + kCamRight * 3.0f;
        world.create_static_box(slab_c.x, 1.4f + 0.25f, slab_c.z, 2.0f, 0.25f, 2.0f);

        // Сесть и дойти до плиты присед-шагом (~1.5 с × 2.2 м/с ≈ 3.3 м).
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

    std::printf("player_move_test: PASS\n");
    return 0;
}
