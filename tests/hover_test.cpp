// Этап 7.2, тест выбора скелета под курсором (pick_hovered_skeleton из
// scene_render). Математика чистая (proj_view на вход, GL не нужен) —
// headless, как zone_test/loot_test. Критерии PASS:
//   1) курсор на «груди» скелета (позиция в пикселях) → этот скелет;
//   2) курсор далеко (за радиусом) → -1; ровно на границе радиуса → -1;
//   3) из двух скелетов выбирается БЛИЖАЙШИЙ к курсору;
//   4) Y-переворот: мир +Y — ВВЕРХ экрана (screen_y меньше у того, кто
//      выше); курсор под скелетом — не ховер;
//   5) скелет с центром за экраном (|NDC| > 1.05) не выбирается и не
//      ломит индексы: выбор остаётся за видимым;
//   6) вырожденные входы (count=0, окно 0, радиус <= 0) → -1.
//
// 7.2.1 (Windows): все массивы glm::vec3 объявляются с ЯВНОЙ границей и
// '=' (`glm::vec3 pos[1] = {...}`). Форма с опущенной границей и прямой
// brace-инициализацией (`glm::vec3 pos[]{...}`) — валидный C++11, GCC
// принимает, но парсер MSVC 14.5x спотыкается: путает её со structured
// binding (C2760 «непредвиденный ]» + C3694) — ловится только сборкой
// на Windows. Больше в проекте так НЕ писать (см. devlog 7.2.1).

#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/glm.hpp>

#include "scene_render.h"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  ok: %s\n", what);
    } else {
        std::printf("  FAIL: %s\n", what);
        ++g_failures;
    }
}

constexpr int kW = 1600;
constexpr int kH = 900;

const glm::mat4 kProj = glm::ortho(-10.0f, 10.0f, -10.0f, 10.0f);
const glm::mat4 kView(1.0f);

}  // namespace

int main() {
    std::printf("hover_test: pick_hovered_skeleton\n");
    const glm::mat4 pv = kProj * kView;

    // ── 1) курсор на груди скелета ─────────────────────────────────────
    {
        // (0,0,0): грудь (0, 0.9, 0) → px 800, py 450−45·0.9 = 409.5
        const glm::vec3 pos[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, kW, kH, pos, 1,
                                         60.0f) == 0,
              "курсор на груди — скелет выбран");
        check(unav::pick_hovered_skeleton(pv, 800.0f, 409.0f, kW, kH, pos, 1,
                                         60.0f) == 0,
              "курсор на груди (другая строка) — скелет выбран");
    }

    // ── 2) мимо/граница радиуса ────────────────────────────────────────
    {
        const glm::vec3 pos[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 100.0f, 100.0f, kW, kH, pos, 1,
                                         60.0f) == -1,
              "курсор далеко — никого");
        // px = 800+80·x → скелет в (5,0,0) на px 1200: 1200−59 внутри,
        // 1200+61 снаружи радиуса 60
        const glm::vec3 far_pos[1] = {glm::vec3(5.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 1200.0f + 59.0f, 409.0f, kW,
                                         kH, far_pos, 1, 60.0f) == 0,
              "внутри радиуса (59px из 60) — выбран");
        check(unav::pick_hovered_skeleton(pv, 1200.0f + 61.0f, 409.0f, kW,
                                         kH, far_pos, 1, 60.0f) == -1,
              "за радиусом (61px из 60) — никого");
    }

    // ── 3) ближайший из двух ───────────────────────────────────────────
    {
        // A (0,0,0) → px 800; B (5,0,0) → px 1200; курсор 1100: |dA|=300,
        // |dB|=100 → B (индекс 1)
        const glm::vec3 pos[2] = {glm::vec3(0.0f, 0.0f, 0.0f),
                                  glm::vec3(5.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 1100.0f, 410.0f, kW, kH, pos, 2,
                                         300.0f) == 1,
              "из двух скелетов выбран ближайший");
        check(unav::pick_hovered_skeleton(pv, 900.0f, 410.0f, kW, kH, pos, 2,
                                         300.0f) == 0,
              "курсор ближе к первому — первый");
    }

    // ── 4) Y-переворот: мир вверх = экран вверх ────────────────────────
    {
        // (0,3,0): грудь 3.9 → py = 450−45·3.9 = 274.5 (ВЫШЕ центра 409.5)
        const glm::vec3 hi[1] = {glm::vec3(0.0f, 3.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 800.0f, 275.0f, kW, kH, hi, 1,
                                         60.0f) == 0,
              "мир +Y спроектировался ВВЕРХ экрана (y окна меньше)");
        check(unav::pick_hovered_skeleton(pv, 800.0f, 625.0f, kW, kH, hi, 1,
                                         60.0f) == -1,
              "курсор НИЖЕ скелета (не на зеркальной позиции) — никого");
    }

    // ── 5) центр за экраном не мешает видимым ──────────────────────────
    {
        // D (11,0,0): NDC.x = 1.1 > 1.05 — вне экрана; A (0,0,0) видим
        const glm::vec3 pos[2] = {glm::vec3(11.0f, 0.0f, 0.0f),
                                  glm::vec3(0.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, kW, kH, pos, 2,
                                         60.0f) == 1,
              "заэкранный скелет пропущен, выбор — за видимым (индекс 1)");
        const glm::vec3 only[1] = {glm::vec3(11.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, kW, kH, only, 1,
                                         60.0f) == -1,
              "единственный скелет за экраном — никого");
    }

    // ── 6) вырожденные входы ────────────────────────────────────────────
    {
        const glm::vec3 pos[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, kW, kH, pos, 0,
                                         60.0f) == -1,
              "count=0 — никого");
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, 0, kH, pos, 1,
                                         60.0f) == -1,
              "окно 0×0 — никого");
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, kW, kH, pos, 1,
                                         0.0f) == -1,
              "радиус 0 — никого");
        check(unav::pick_hovered_skeleton(pv, 800.0f, 410.0f, kW, kH, nullptr,
                                         1, 60.0f) == -1,
              "positions=nullptr — никого");
    }

    if (g_failures == 0) {
        std::printf("hover_test: PASS\n");
    } else {
        std::printf("hover_test: %d FAIL\n", g_failures);
    }
    return g_failures == 0 ? 0 : 1;
}
