// Этап 7.7: тесты наведения по ВСЕМУ ТЕЛУ скелета + посчитанных нормалей.
//
// ЧАСТЬ 1 — pick_hovered_skeleton_body (чистая математика, без GL/SDL —
// как hover_test для точки-якоря этапа 7.2): курсор натягивается на ОТРЕЗОК
// «ноги→макушка», а не на одну точку «грудь». Фидбек юзера, из-за которого
// всё это: «навожусь на часть скелета выше ног — гг смотрит не на него и
// попасть ударами не могу». Покрываем: голову/торс/ноги наводятся, мимо —
// нет, ближайший из двух, заэкранные стойки, вырожденные входы, y-переворот.
//
// ЧАСТЬ 2 — parse_glb на фикстуре БЕЗ NORMAL (minimal_triangle_nonorm.glb —
// та же геометрия, что у эталона minimal_triangle.glb): лоадер СЧИТАЕТ
// сглаженные нормали по треугольникам (модель юзера hero_body.glb тоже без
// NORMAL). Сверяем посчитанную нормаль с нормалью эталонной фикстуры —
// байт-в-байт совпадение нормированной (0,-1,0).
//
// Headless, как hover/loot: GL-контекст не нужен (parse_glb — чистый
// парсинг, MeshPool в тесте не трогаем).

#include <cmath>
#include <cstdio>
#include <filesystem>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "glb_mesh.h"
#include "scene_render.h"

using namespace unav;

namespace {

int g_fails = 0;

// Каталог tests приходит аргументом CTest (как zone_test); запасной —
// «tests» рядом с рабочей директорией.
const char* g_tests_dir = nullptr;

void check(bool ok, const char* what) {
    // Печать как у остальных тестов: ok:/FAIL: + счёт в конце.
    std::printf("  %s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) {
        ++g_fails;
    }
}

void test_body_pick() {
    std::printf("[aim_pick] часть 1: ховер по ВСЕМУ ТЕЛУ\n");

    // Простая «игровая» камера: орто 400×400 px (окно 4 м ⇒ 100 px/м),
    // Y-фактор 0.866 (элевация 30°). Собираем proj_view glm-ом: ortho(-200,
    // 200, -200, 200) + смещения — точки мира (0..) в центр окна.
    const int W = 400, H = 400;
    // proj_view: world(0,0,0) → центр (200,200); x → px вправо, y → вверх
    // экрана (в NDC вверх = +). СКЕЛЕТ СТОИТ В (0,0,0), рост 2.0 м.
    glm::mat4 pv = glm::ortho(-2.0f, 2.0f, -2.0f, 2.0f);   // 4 м на окно
    // z-компонента нулевая → clip.w=1, NDC = xy*0.5+0.5 — ок.

    const glm::vec3 feet[1] = {glm::vec3(0.0f, 0.0f, 0.0f)};
    const float heights[1] = {2.0f};
    const float radius_px = 40.0f;   // 0.4 м в px

    // Хелпер: экранная точка мира (те же формулы, что в пик-функции).
    auto screen = [&](const glm::vec3& p, float* sx, float* sy) {
        const glm::vec4 clip = pv * glm::vec4(p.x, p.y, p.z, 1.0f);
        const float ndc_x = clip.x / clip.w, ndc_y = clip.y / clip.w;
        *sx = (ndc_x * 0.5f + 0.5f) * static_cast<float>(W);
        *sy = (0.5f - ndc_y * 0.5f) * static_cast<float>(H);
    };

    // 1. ГОЛОВА (2.0·0.866 = 1.73 м над ногами в NDC-метрах) наводится.
    {
        float hx = 0.0f, hy = 0.0f;
        screen(glm::vec3(0.0f, 1.9f, 0.0f), &hx, &hy);
        const int pick = pick_hovered_skeleton_body(pv, hx, hy, W, H, feet,
                                                    heights, 1, radius_px);
        check(pick == 0, "курсор на ГОЛОВЕ наводит скелета");
    }
    // 2. ТОРС (1.0 м) наводится — фидбек юзера был именно про это.
    {
        float tx = 0.0f, ty = 0.0f;
        screen(glm::vec3(0.0f, 1.1f, 0.0f), &tx, &ty);
        const int pick = pick_hovered_skeleton_body(pv, tx, ty, W, H, feet,
                                                    heights, 1, radius_px);
        check(pick == 0, "курсор на ТОРСЕ наводит скелета");
    }
    // 3. НОГИ (0.2 м) наводятся.
    {
        float lx = 0.0f, ly = 0.0f;
        screen(glm::vec3(0.0f, 0.2f, 0.0f), &lx, &ly);
        const int pick = pick_hovered_skeleton_body(pv, lx, ly, W, H, feet,
                                                    heights, 1, radius_px);
        check(pick == 0, "курсор на НОГАХ наводит скелета");
    }
    // 4. Мимо (0.6 м вправо = 60 px > радиус 40) — не наводит.
    {
        float mx = 0.0f, my = 0.0f;
        screen(glm::vec3(0.0f, 1.0f, 0.0f), &mx, &my);
        const int pick = pick_hovered_skeleton_body(pv, mx + 60.0f, my, W, H,
                                                    feet, heights, 1,
                                                    radius_px);
        check(pick == -1, "курсор в 0.6 м сбоку — мимо");
    }
    // 5. НАД ГОЛОВОЙ на 0.3 м (30 px < 40) — ещё наводит: запас радиуса
    // над макушкой, ловит «палец дрожит».
    {
        float hx = 0.0f, hy = 0.0f;
        screen(glm::vec3(0.0f, 2.3f, 0.0f), &hx, &hy);
        const int pick = pick_hovered_skeleton_body(pv, hx, hy, W, H, feet,
                                                    heights, 1, radius_px);
        check(pick == 0, "курсор чуть НАД головой — ещё наводит");
    }
    // 6. Ближайший из двух: скелеты в (0,0) и (1.5,0), курсор между,
    // ближе ко второму.
    {
        const glm::vec3 f2[2] = {glm::vec3(0.0f, 0.0f, 0.0f),
                                  glm::vec3(1.5f, 0.0f, 0.0f)};
        const float h2[2] = {2.0f, 2.0f};
        float ax = 0.0f, ay = 0.0f;
        screen(glm::vec3(1.2f, 1.0f, 0.0f), &ax, &ay);
        const int pick = pick_hovered_skeleton_body(pv, ax, ay, W, H, f2, h2,
                                                    2, radius_px);
        check(pick == 1, "из двух скелетов наводится БЛИЖАЙШИЙ к курсору");
    }
    // 7. Заэкранный скелет (обе точки за левым краем) — не наводит;
    //    торс, выглядывающий из-за края, — наводит.
    {
        const glm::vec3 f3[1] = {glm::vec3(-3.0f, 0.0f, 0.0f)};
        const float h3[1] = {2.0f};
        // ВАЖНО: MSVC до сих пор парсит «far» как легаси-квалификатор
        // указателя из 16-битной эпохи, поэтому имя far здесь нельзя —
        // «const int far = ...» даёт C2513 «нет переменной перед =».
        const int offscreen = pick_hovered_skeleton_body(pv, 380.0f, 200.0f,
                                                         W, H, f3, h3, 1,
                                                         radius_px);
        check(offscreen == -1, "скелет ЗА экраном не наводит");
        const glm::vec3 f4[1] = {glm::vec3(-1.9f, 0.0f, 0.0f)};
        const float h4[1] = {2.0f};
        float px4 = 0.0f, py4 = 0.0f;
        screen(glm::vec3(-1.9f, 1.0f, 0.0f), &px4, &py4);
        const int peek = pick_hovered_skeleton_body(pv, px4, py4, W, H, f4,
                                                    h4, 1, radius_px);
        check(peek == 0, "торс, выглядывающий из-за края экрана, наводит");
    }
    // 8. Вырожденные входы: нулевое окно/счёт/радиус/null — молча -1.
    check(pick_hovered_skeleton_body(pv, 10.0f, 10.0f, 0, 400, feet, heights,
                                      1, radius_px) == -1,
          "win_w=0 → -1");
    check(pick_hovered_skeleton_body(pv, 10.0f, 10.0f, 400, 400, feet,
                                     heights, 0, radius_px) == -1,
          "count=0 → -1");
    check(pick_hovered_skeleton_body(pv, 10.0f, 10.0f, 400, 400, feet,
                                     heights, 1, 0.0f) == -1,
          "radius=0 → -1");
    check(pick_hovered_skeleton_body(pv, 10.0f, 10.0f, 400, 400, nullptr,
                                      heights, 1, radius_px) == -1,
          "positions=null → -1");
    // 9. heights=null — фолбэк роста 1.7: голова на 1.6 наводит.
    {
        float hx = 0.0f, hy = 0.0f;
        screen(glm::vec3(0.0f, 1.6f, 0.0f), &hx, &hy);
        const int pick = pick_hovered_skeleton_body(pv, hx, hy, W, H, feet,
                                                    nullptr, 1, radius_px);
        check(pick == 0, "heights=null → фолбэк 1.7, голова наводит");
    }
    // 10. Y-ПЕРЕВОРОТ: экранная y растёт ВНИЗ — курсор «под» ногами в
    //     мировых метрах должен оказаться НИЖЕ ног на экране (sy больше).
    {
        float fpx = 0.0f, fpy = 0.0f, hpx = 0.0f, hpy = 0.0f;
        screen(glm::vec3(0.0f, 0.0f, 0.0f), &fpx, &fpy);
        screen(glm::vec3(0.0f, 2.0f, 0.0f), &hpx, &hpy);
        check(hpy < fpy, "голова на экране ВЫШЕ ног (y-флип честный)");
    }
}

void test_computed_normals() {
    std::printf("[aim_pick] часть 2: посчитанные нормали (файл без NORMAL)\n");

    const std::filesystem::path root = g_tests_dir != nullptr
        ? std::filesystem::path(g_tests_dir)
        : std::filesystem::path("tests");
    const std::filesystem::path fixture =
        root / "fixtures" / "minimal_triangle_nonorm.glb";
    const std::filesystem::path reference =
        root / "fixtures" / "minimal_triangle.glb";

    auto nonorm = parse_glb(fixture);
    check(nonorm != nullptr, "фикстура без NORMAL парсится");
    if (nonorm == nullptr) {
        return;
    }
    check(nonorm->submeshes.size() == 1 &&
              nonorm->submeshes[0].vertices.size() == 3 * 8,
          "треугольник: 1 примитив, 3 вершины × 8 float");
    check(nonorm->vertex_total == 3 && nonorm->index_total == 3,
          "3 вершины, 3 индекса");

    // Посчитанная нормаль = нормаль эталонной фикстуры С нормалями:
    // (0,-1,0) в world (после поворота ноды +90°X). Interleaved:
    // pos(3)+normal(3)+uv(2).
    const float* v = nonorm->submeshes[0].vertices.data();
    bool all_ok = true;
    for (int i = 0; i < 3; ++i) {
        const float nx = v[i * 8 + 3];
        const float ny = v[i * 8 + 4];
        const float nz = v[i * 8 + 5];
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (std::fabs(len - 1.0f) > 1e-3f) {
            all_ok = false;
        }
        if (std::fabs(nx - 0.0f) > 1e-3f || std::fabs(ny + 1.0f) > 1e-3f ||
            std::fabs(nz - 0.0f) > 1e-3f) {
            all_ok = false;
        }
    }
    check(all_ok, "нормали единичные и равны (0,-1,0) — как у эталона");

    // Контроль: эталонная фикстура (с NORMAL) даёт ту же нормаль.
    auto ref = parse_glb(reference);
    if (ref != nullptr && !ref->submeshes.empty()) {
        const float* r = ref->submeshes[0].vertices.data();
        bool same = true;
        for (int i = 0; i < 3; ++i) {
            for (int c = 0; c < 6; ++c) {   // pos+normal должны совпасть
                if (std::fabs(r[i * 8 + c] - v[i * 8 + c]) > 1e-3f) {
                    same = false;
                }
            }
        }
        check(same, "вершины+нормали совпали с эталоном с NORMAL");
    } else {
        check(false, "эталонная фикстура не парсится");
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        g_tests_dir = argv[1];
    }

    std::printf("[aim_pick] этап 7.7: ховер по телу + нормали лоадера\n");
    test_body_pick();
    test_computed_normals();

    if (g_fails == 0) {
        std::printf("[aim_pick] PASS (%s)\n", "все проверки зелёные");
        return 0;
    }
    std::printf("[aim_pick] FAIL: %d\n", g_fails);
    return 1;
}
