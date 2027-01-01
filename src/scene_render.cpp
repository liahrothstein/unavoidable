// Этап 1→7.2: реализация сценического рендера. Ключевые решения:
//
// 1. Один VBO на куб: 24 вершины (4 на грань, свои нормали/UV), 36 индексов.
//    Земля — динамический квад по габариту зоны; шейдер и лейаут общие.
// 2. MVP в шейдер передаём тремя отдельными матрицами (u_mvp, u_model):
//    нормали для света считаем в world-space через u_model.
// 3. Туман — экспоненциальный по ГОРИЗОНТАЛЬНОЙ дистанции от центра
//    взгляда (не от глаза: орто-глаз в 50 м — иначе весь кадр тонет).
// 4. Дома этапа 3 — те же боксы, что и герой: модельная матрица
//    translate * rotateY * scale(2*half). Нормали осевые — R*S их не
//    ломает (после normalize направление верное).
// 5. Diablo-скрытие: у стен есть facing; игрок внутри дома (флаг из
//    Zone::update_visibility, зона знает позицию игрока каждый шаг) →
//    стены South/East (камера с юго-востока) и крыша НЕ рисуются.
//    Физика при этом видит всё — скрытие чисто рендерное.
// 6. Этап 6: скелеты врагов/манекены и кости-дропы рисуются тем ЖЕ
//    путём, что и пропы (draw_model_at: GLB + yaw + y_offset на пол);
//    HP-полоски — мировые боксы над головой. Сет на кадр — set_*.
// 7. Этап 7: unlit-программа (u_color-квады в ортокамере окна) — оверлей
//    инвентаря И HUD-полоски HP/стамины.
// 8. Этап 7.2: спрайт-программа (текстура+альфа) — 2D-иконки предметов
//    лута в оверлее инвентаря; ХП-полоска над скелетом — и при НАВЕДЕНИИ
//    курсора (ранее — только у раненого).
// 9. Этап 7.5: герой — GLB-модель hero_body (set_hero + draw_model_at,
// scale vec3 для присед-сплющивания); нет ассета — бокс этапа 1.

#include "scene_render.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "stb_image.h"   // этап 7.2: PNG иконок лута (STB_IMAGE_IMPLEMENTATION — в glb_mesh.cpp)

#include "zone.h"

namespace unav {

namespace {

// GL_* литералы: glcorearb.h включён через gl_loader.h, значения совпадают.

// Этап 7.3: кость-дроп — череп ~30 см на полу. skull01 спаном ~1.9 м
// (меряно по bounds ассета), scale 0.16 — фикс ревью-6 «череп огромный»,
// потерянный в merge 7.1 (дроп рисовался в полный рост модели).
constexpr float kDropScale = 0.16f;

// Этап 7.3: 2D ХП-бар врага — СТИЛЬ HUD героя: те же цвета (фон/красное
// заполнение), геометрия меньше под голову (у героя HP-полоса 260×16).
// Якорь — НАД головой: модели врагов спаном ~1.98 м рисуются от центра
// капсулы (draw_model_at, y_offset = −bounds_min.y), верх модели =
// pos.y + 1.98; запас ~0.15 м держит полоску над черепом, не на нём
// (первая версия 1.25 клала полоску ПРОВЕРХ черепа — поймано VLM-чеком).
constexpr float kSkullBarW = 64.0f;
constexpr float kSkullBarH = 8.0f;
constexpr float kSkullBarAnchorY = 2.15f;
constexpr glm::vec3 kSkullBarBg(0.12f, 0.08f, 0.07f);     // = фон HUD героя
constexpr glm::vec3 kSkullBarFill(0.55f, 0.13f, 0.10f);  // = HP героя

// Этап 7.4: тосты подбора. Плашка: фон — цвет HUD героя, слева цветовая
// ПОЛУСКА предмета (подпись без текста — конвенция оверлея 7.1), иконка
// 40×40 (спрайт 7.2), внизу бар стака — как в оверлее (тёплый песок).
// Правый ВЕРХНИЙ угол: лево занято панелью инвентаря, левый низ — HUD.
constexpr float kToastW = 240.0f;
constexpr float kToastH = 56.0f;
constexpr float kToastGap = 8.0f;    // между плашками
constexpr float kToastRight = 28.0f;  // отступ от правого края окна
constexpr float kToastTop = 28.0f;    // отступ от верхнего края окна
constexpr float kToastStrip = 6.0f;    // цветовая полоска предмета
constexpr float kToastBarX = 62.0f;   // бар стака: за иконкой
constexpr float kToastBarW = 166.0f;  // 240 − 62 − 12 (правый инсет)
constexpr glm::vec3 kToastBg(0.12f, 0.08f, 0.07f);       // = фон HUD героя
constexpr glm::vec3 kToastBarBg(0.12f, 0.11f, 0.10f);    // = бар оверлея
constexpr glm::vec3 kToastBarFill(0.78f, 0.70f, 0.52f);  // тёплый песок

// Направление света: низкое «усталое» солнце из-за кадра — тёмный тон игры.
// Нормализуется в шейдере.
constexpr glm::vec3 kLightDir = glm::vec3(0.35f, 0.75f, 0.55f);
constexpr glm::vec3 kLightColor = glm::vec3(0.95f, 0.88f, 0.78f);
// Туман = фон «выжженного леса».
constexpr glm::vec3 kFogColor = glm::vec3(0.07f, 0.06f, 0.05f);
// Плотность тумана — по горизонтальной дистанции от центра взгляда.
constexpr float kFogDensity = 0.025f;

// Этап 7: unlit-шейдер UI-оверлея — только позиция и цвет (никакого света
// и тумана: инвентарь должен читаться поверх сцены). Вершинный вход —
// тот же a_pos, что у куба (атрибуты 1/2 включены, но программой не
// читаются — это валидно в core profile).
const char* kUiVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 a_pos;
uniform mat4 u_mvp;
void main() {
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

const char* kUiFragSrc = R"GLSL(#version 330 core
uniform vec3 u_color;
uniform float u_alpha = 1.0;  // этап 7.4: fade тостов; default — прежние
                              // непрозрачные квады (HUD/оверлей/ХП-бары)
out vec4 frag_color;
void main() {
    frag_color = vec4(u_color, u_alpha);
}
)GLSL";

// Этап 7.2: спрайт-шейдер — квад с текстурой и АЛЬФОЙ (2D-иконки лута
// в оверлее). UV прямые: PNG из stb_image не переворачиваем (первая
// строка картинки = v=0 = верх экрана — вершины квада под y-вниз окна).
const char* kSpriteVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 2) in vec2 a_uv;
uniform mat4 u_mvp;
out vec2 v_uv;
void main() {
    v_uv = a_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

const char* kSpriteFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec4 u_tint;
out vec4 frag_color;
void main() {
    frag_color = texture(u_tex, v_uv) * u_tint;
}
)GLSL";

// Квад спрайта: pos(3)+uv(2), центр в origin (модель translate+scale).
const float kSpriteVerts[] = {
    // x      y      z     u    v
    -0.5f, -0.5f, 0.0f,  0.0f, 0.0f,   // левый-верх экрана
     0.5f, -0.5f, 0.0f,  1.0f, 0.0f,   // правый-верх
     0.5f,  0.5f, 0.0f,  1.0f, 1.0f,   // правый-низ
    -0.5f,  0.5f, 0.0f,  0.0f, 1.0f,   // левый-низ
};
const unsigned kSpriteIndices[] = {0, 1, 2, 0, 2, 3};

// Палитра оверлея: панель чуть светлее тумана, ячейки читаются на ней,
// заблокированная сумка — темнее всего.
constexpr glm::vec3 kUiPanelBg = glm::vec3(0.10f, 0.09f, 0.08f);
constexpr glm::vec3 kUiCellEmpty = glm::vec3(0.17f, 0.16f, 0.14f);
constexpr glm::vec3 kUiCellHover = glm::vec3(0.24f, 0.23f, 0.21f);
constexpr glm::vec3 kUiCellLocked = glm::vec3(0.05f, 0.05f, 0.045f);

const char* kVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;

uniform mat4 u_mvp;     // proj * view * model (порядок glm, столбцы)
uniform mat4 u_model;

out vec3 v_world_pos;
out vec3 v_normal;
out vec2 v_uv;

void main() {
    vec4 wp = u_model * vec4(a_pos, 1.0);
    v_world_pos = wp.xyz;
    v_normal = mat3(u_model) * a_normal;
    v_uv = a_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

const char* kFragSrc = R"GLSL(#version 330 core
in vec3 v_world_pos;
in vec3 v_normal;
in vec2 v_uv;

uniform sampler2D u_albedo;
uniform vec3 u_light_dir;    // К ПОСВЕЩЁННОЙ точке (от света к поверхности)
uniform vec3 u_light_color;
uniform vec3 u_camera_pos;
uniform vec3 u_fog_color;
uniform float u_fog_density;
uniform vec3 u_fog_center;   // центр взгляда: туман от него, не от глаза
uniform vec3 u_tint = vec3(1.0);  // покраска albedo (куб ≠ земля ≠ стены)

out vec4 frag_color;

void main() {
    vec3 albedo = texture(u_albedo, v_uv).rgb * u_tint;

    // Half-lambert: мягкая подсветка теневых сторон без полного чернения —
    // тёмная игра должна читаться, а не превращаться в силуэты.
    vec3 n = normalize(v_normal);
    vec3 l = normalize(u_light_dir);
    float nl = dot(n, l);
    float lambert = nl * 0.5 + 0.5;          // [0..1], wrap-around
    float shade = 0.35 + 0.65 * lambert;      // ambient floor 0.35

    vec3 lit = albedo * u_light_color * shade;

    // Экспоненциальный туман по ГОРИЗОНТАЛЬНОЙ дистанции от центра взгляда.
    vec2 to_frag = v_world_pos.xz - u_fog_center.xz;
    float dist = length(to_frag);
    float fog = 1.0 - exp(-dist * u_fog_density);
    vec3 color = mix(lit, u_fog_color, clamp(fog, 0.0, 1.0));

    frag_color = vec4(color, 1.0);
}
)GLSL";

// Куб с центром в origin, ребро 1. Вершинные данные: pos(3) normal(3) uv(2).
// 24 вершины — по 4 на грань; UV [0..1] на грань (клетка сетки на каждой).
const float kBoxVerts[] = {
    // +X
    0.5f, -0.5f, -0.5f,  1.0f, 0.0f, 0.0f,  0.0f, 0.0f,
    0.5f,  0.5f, -0.5f,  1.0f, 0.0f, 0.0f,  0.0f, 1.0f,
    0.5f,  0.5f,  0.5f,  1.0f, 0.0f, 0.0f,  1.0f, 1.0f,
    0.5f, -0.5f,  0.5f,  1.0f, 0.0f, 0.0f,  1.0f, 0.0f,
    // -X
    -0.5f, -0.5f,  0.5f, -1.0f, 0.0f, 0.0f,  0.0f, 0.0f,
    -0.5f,  0.5f,  0.5f, -1.0f, 0.0f, 0.0f,  0.0f, 1.0f,
    -0.5f,  0.5f, -0.5f, -1.0f, 0.0f, 0.0f,  1.0f, 1.0f,
    -0.5f, -0.5f, -0.5f, -1.0f, 0.0f, 0.0f,  1.0f, 0.0f,
    // +Y
    -0.5f,  0.5f, -0.5f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f,
    -0.5f,  0.5f,  0.5f,  0.0f, 1.0f, 0.0f,  0.0f, 1.0f,
     0.5f,  0.5f,  0.5f,  0.0f, 1.0f, 0.0f,  1.0f, 1.0f,
     0.5f,  0.5f, -0.5f,  0.0f, 1.0f, 0.0f,  1.0f, 0.0f,
    // -Y
    -0.5f, -0.5f,  0.5f,  0.0f, -1.0f, 0.0f,  0.0f, 0.0f,
    -0.5f, -0.5f, -0.5f,  0.0f, -1.0f, 0.0f,  0.0f, 1.0f,
     0.5f, -0.5f, -0.5f,  0.0f, -1.0f, 0.0f,  1.0f, 1.0f,
     0.5f, -0.5f,  0.5f,  0.0f, -1.0f, 0.0f,  1.0f, 0.0f,
    // +Z
    -0.5f, -0.5f,  0.5f,  0.0f, 0.0f, 1.0f,  0.0f, 0.0f,
     0.5f, -0.5f,  0.5f,  0.0f, 0.0f, 1.0f,  0.0f, 1.0f,
     0.5f,  0.5f,  0.5f,  0.0f, 0.0f, 1.0f,  1.0f, 1.0f,
    -0.5f,  0.5f,  0.5f,  0.0f, 0.0f, 1.0f,  1.0f, 0.0f,
    // -Z
     0.5f, -0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  0.0f, 0.0f,
    -0.5f, -0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  0.0f, 1.0f,
    -0.5f,  0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  1.0f, 1.0f,
     0.5f,  0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  1.0f, 0.0f,
};

const unsigned kBoxIndices[] = {
    0,  1,  2,   0,  2,  3,     // +X
    4,  5,  6,   4,  6,  7,     // -X
    8,  9,  10,  8,  10, 11,    // +Y
    12, 13, 14,  12, 14, 15,    // -Y
    16, 17, 18,  16, 18, 19,   // +Z
    20, 21, 22,  20, 22, 23,   // -Z
};

}  // namespace

// ── Этап 7: геометрия оверлея (общая с хит-тестом App) ─────────────────────

void InvUiGeom::panel_rect(float* x, float* y, float* w, float* h) {
    *x = margin_x - pad;
    *y = margin_y - pad;
    *w = (hands_x + cell + pad) - *x;
    *h = (margin_y + grid_h + pad) - *y;
}

bool inv_slot_rect(const SlotRef& s, float* x, float* y, float* w, float* h) {
    *w = InvUiGeom::cell;
    *h = InvUiGeom::cell;
    switch (s.area) {
        case InvArea::Grid: {
            if (s.index < 0 || s.index >= kInvGridSlots) {
                return false;
            }
            const int cx = s.index % kInvGridW;
            const int cy = s.index / kInvGridW;
            *x = InvUiGeom::margin_x + cx * (InvUiGeom::cell + InvUiGeom::gap);
            *y = InvUiGeom::margin_y + cy * (InvUiGeom::cell + InvUiGeom::gap);
            return true;
        }
        case InvArea::Hands: {
            if (s.index < 0 || s.index >= kInvHandSlots) {
                return false;
            }
            *x = InvUiGeom::hands_x;
            *y = InvUiGeom::margin_y + s.index * (InvUiGeom::cell + InvUiGeom::gap);
            return true;
        }
        case InvArea::Bag: {
            // Сумка — третьим рядом колонки (под обеими руками): рисуется
            // «замком» до крафта сумки, но геометрия есть всегда.
            *x = InvUiGeom::hands_x;
            *y = InvUiGeom::margin_y +
                 kInvHandSlots * (InvUiGeom::cell + InvUiGeom::gap);
            return true;
        }
    }
    return false;
}

bool inv_slot_at(float mx, float my, const Inventory& inv, SlotRef* out) {
    const auto inside = [&](const SlotRef& s) -> bool {
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
        if (!inv_slot_rect(s, &x, &y, &w, &h)) {
            return false;
        }
        return mx >= x && mx < x + w && my >= y && my < y + h;
    };
    // Сумка до крафта «не существует» — и для мыши тоже.
    if (inv.bag_unlocked() && inside(SlotRef{InvArea::Bag, 0})) {
        *out = SlotRef{InvArea::Bag, 0};
        return true;
    }
    for (int h = 0; h < kInvHandSlots; ++h) {
        if (inside(SlotRef{InvArea::Hands, h})) {
            *out = SlotRef{InvArea::Hands, h};
            return true;
        }
    }
    for (int i = 0; i < kInvGridSlots; ++i) {
        if (inside(SlotRef{InvArea::Grid, i})) {
            *out = SlotRef{InvArea::Grid, i};
            return true;
        }
    }
    return false;
}

// ── Этап 7.2: выбор скелета под курсором ────────────────────────────────

int pick_hovered_skeleton(const glm::mat4& proj_view, float mouse_x,
                          float mouse_y, int win_w, int win_h,
                          const glm::vec3* positions, int count,
                          float radius_px) {
    if (win_w <= 0 || win_h <= 0 || count <= 0 || radius_px <= 0.0f ||
        positions == nullptr) {
        return -1;
    }
    int best = -1;
    float best_d2 = radius_px * radius_px;
    for (int i = 0; i < count; ++i) {
        // Грудь скелета (центр капсулы + 0.9): середина силуэта в кадре.
        const glm::vec4 clip = proj_view * glm::vec4(
            positions[i].x, positions[i].y + 0.9f, positions[i].z, 1.0f);
        if (clip.w == 0.0f) {
            continue;
        }
        const glm::vec2 ndc(clip.x / clip.w, clip.y / clip.w);
        if (std::fabs(ndc.x) > 1.05f || std::fabs(ndc.y) > 1.05f) {
            continue;   // центр за экраном — «под курсором» не бывает
        }
        // NDC → пиксели окна: y переворачиваем (GL — снизу-вверх, окно —
        // сверху-вниз, как mouse_x/mouse_y из Input).
        const float sx = (ndc.x * 0.5f + 0.5f) * static_cast<float>(win_w);
        const float sy = (0.5f - ndc.y * 0.5f) * static_cast<float>(win_h);
        const float dx = sx - mouse_x;
        const float dy = sy - mouse_y;
        const float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

// ── Этап 7.7: ховер по ВСЕМУ ТЕЛУ скелета ──────────────────────────────

int pick_hovered_skeleton_body(const glm::mat4& proj_view, float mouse_x,
                               float mouse_y, int win_w, int win_h,
                               const glm::vec3* feet, const float* heights,
                               int count, float radius_px) {
    if (win_w <= 0 || win_h <= 0 || count <= 0 || radius_px <= 0.0f ||
        feet == nullptr) {
        return -1;
    }
    int best = -1;
    float best_d2 = radius_px * radius_px;
    for (int i = 0; i < count; ++i) {
        // Отрезок тела в мире: ноги → макушка (heights — рост модели;
        // фолбэк при null — капсула 1.7).
        const float h = heights != nullptr ? glm::max(heights[i], 0.05f) : 1.7f;
        const glm::vec4 clip_a = proj_view * glm::vec4(
            feet[i].x, feet[i].y, feet[i].z, 1.0f);
        const glm::vec4 clip_b = proj_view * glm::vec4(
            feet[i].x, feet[i].y + h, feet[i].z, 1.0f);
        if (clip_a.w == 0.0f || clip_b.w == 0.0f) {
            continue;
        }
        const glm::vec2 ndc_a(clip_a.x / clip_a.w, clip_a.y / clip_a.w);
        const glm::vec2 ndc_b(clip_b.x / clip_b.w, clip_b.y / clip_b.w);
        // Обе точки за ОДНИМ краем экрана — тела не видно; торс,
        // выглядывающий из-за края, остаётся наводимым.
        if ((ndc_a.x > 1.05f && ndc_b.x > 1.05f) ||
            (ndc_a.x < -1.05f && ndc_b.x < -1.05f) ||
            (ndc_a.y > 1.05f && ndc_b.y > 1.05f) ||
            (ndc_a.y < -1.05f && ndc_b.y < -1.05f)) {
            continue;
        }
        // NDC → пиксели окна: y переворачиваем (GL — снизу-вверх, окно —
        // сверху-вниз), как в pick_hovered_skeleton.
        const float ax = (ndc_a.x * 0.5f + 0.5f) * static_cast<float>(win_w);
        const float ay = (0.5f - ndc_a.y * 0.5f) * static_cast<float>(win_h);
        const float bx = (ndc_b.x * 0.5f + 0.5f) * static_cast<float>(win_w);
        const float by = (0.5f - ndc_b.y * 0.5f) * static_cast<float>(win_h);
        // Дистанция курсора до ОТРЕЗКА тела (px): проекция точки на
        // отрезок, кламп на концы — курсор НАД головой/ПОД ногами всё
        // ещё в радиусе, между ними — по ближайшей точке оси.
        const glm::vec2 ab(bx - ax, by - ay);
        const glm::vec2 am(mouse_x - ax, mouse_y - ay);
        float d2 = 1e30f;
        const float len2 = glm::dot(ab, ab);
        if (len2 < 1e-6f) {
            d2 = glm::dot(am, am);   // вырожденный рост — тело-точка
        } else {
            const float t = glm::clamp(glm::dot(am, ab) / len2, 0.0f, 1.0f);
            const float dx = ax + ab.x * t - mouse_x;
            const float dy = ay + ab.y * t - mouse_y;
            d2 = dx * dx + dy * dy;
        }
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

// ── Этап 7: UI-программа оверлея ────────────────────────────────────────

bool SceneRender::init_ui_program() {
    unsigned vs = compile_shader(GL_VERTEX_SHADER, kUiVertSrc);
    if (vs == 0) return false;
    unsigned fs = compile_shader(GL_FRAGMENT_SHADER, kUiFragSrc);
    if (fs == 0) {
        gl::DeleteShader(vs);
        return false;
    }
    ui_program_ = gl::CreateProgram();
    gl::AttachShader(ui_program_, vs);
    gl::AttachShader(ui_program_, fs);
    gl::LinkProgram(ui_program_);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);
    int status = 0;
    gl::GetProgramiv(ui_program_, GL_LINK_STATUS, &status);
    if (status == 0) {
        char log[1024];
        gl::GetProgramInfoLog(ui_program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "unavoidable: ui program link error:\n%s\n", log);
        return false;
    }
    u_ui_mvp_ = gl::GetUniformLocation(ui_program_, "u_mvp");
    u_ui_color_ = gl::GetUniformLocation(ui_program_, "u_color");
    u_ui_alpha_ = gl::GetUniformLocation(ui_program_, "u_alpha");
    return true;
}

void SceneRender::draw_ui_quad(const glm::mat4& proj, float x, float y,
                               float w, float h, const glm::vec3& color) {
    // Куб VAO центр-ориентирован: квад = translate(центр) × scale(w, h, 1).
    glm::mat4 model = glm::translate(
        glm::mat4(1.0f), glm::vec3(x + w * 0.5f, y + h * 0.5f, 0.0f));
    model = glm::scale(model, glm::vec3(w, h, 1.0f));
    const glm::mat4 mvp = proj * model;
    gl::UniformMatrix4fv(u_ui_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    gl::Uniform3f(u_ui_color_, color.x, color.y, color.z);
    gl::BindVertexArray(vao_);
    gl::DrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
}

void SceneRender::draw_ui_quad_alpha(const glm::mat4& proj, float x, float y,
                                     float w, float h, const glm::vec3& color,
                                     float alpha) {
    // Этап 7.4: квад с альфой — тосты тают. u_alpha восстанавливаем в 1.0
    // ПОСЛЕ КАЖДОГО вызова: uniform персистит в программе, забытый 0.3
    // сделал бы полупрозрачными HUD/оверлей (draw_ui_quad его не ставит).
    if (u_ui_alpha_ >= 0) {
        gl::Uniform1f(u_ui_alpha_, alpha);
    }
    draw_ui_quad(proj, x, y, w, h, color);
    if (u_ui_alpha_ >= 0) {
        gl::Uniform1f(u_ui_alpha_, 1.0f);
    }
}

// ── Этап 7.2: спрайт-программа и 2D-иконки лута ──────────────────────────

bool SceneRender::init_sprite_program() {
    unsigned vs = compile_shader(GL_VERTEX_SHADER, kSpriteVertSrc);
    if (vs == 0) return false;
    unsigned fs = compile_shader(GL_FRAGMENT_SHADER, kSpriteFragSrc);
    if (fs == 0) {
        gl::DeleteShader(vs);
        return false;
    }
    sprite_program_ = gl::CreateProgram();
    gl::AttachShader(sprite_program_, vs);
    gl::AttachShader(sprite_program_, fs);
    gl::LinkProgram(sprite_program_);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);
    int status = 0;
    gl::GetProgramiv(sprite_program_, GL_LINK_STATUS, &status);
    if (status == 0) {
        char log[1024];
        gl::GetProgramInfoLog(sprite_program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "unavoidable: sprite program link error:\n%s\n", log);
        return false;
    }
    u_sprite_mvp_ = gl::GetUniformLocation(sprite_program_, "u_mvp");
    u_sprite_tint_ = gl::GetUniformLocation(sprite_program_, "u_tint");
    u_sprite_tex_ = gl::GetUniformLocation(sprite_program_, "u_tex");

    // VAO квада спрайта: pos(3)+uv(2), stride 5 float (лейаут независим
    // от куба — у квада свои вершины с нужной ориентацией UV).
    gl::GenVertexArrays(1, &sprite_vao_);
    gl::GenBuffers(1, &sprite_vbo_);
    gl::GenBuffers(1, &sprite_ebo_);
    gl::BindVertexArray(sprite_vao_);
    gl::BindBuffer(GL_ARRAY_BUFFER, sprite_vbo_);
    gl::BufferData(GL_ARRAY_BUFFER, sizeof(kSpriteVerts), kSpriteVerts,
                   GL_STATIC_DRAW);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, sprite_ebo_);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kSpriteIndices),
                   kSpriteIndices, GL_STATIC_DRAW);
    gl::VertexAttribPointer(0, 3, GL_FLOAT, 0, 5 * sizeof(float),
                            reinterpret_cast<const void*>(0));
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(2, 2, GL_FLOAT, 0, 5 * sizeof(float),
                            reinterpret_cast<const void*>(3 * sizeof(float)));
    gl::EnableVertexAttribArray(2);
    gl::BindVertexArray(0);

    // Сэмплер всегда на юните 0 — текстуры биндятся перед вызовом.
    gl::UseProgram(sprite_program_);
    gl::Uniform1i(u_sprite_tex_, 0);
    gl::UseProgram(0);
    return true;
}

void SceneRender::draw_ui_sprite(const glm::mat4& proj, float x, float y,
                                 float w, float h, unsigned tex,
                                 const glm::vec4& tint) {
    if (tex == 0) {
        return;   // иконки нет: вызывающий рисует цветовой фолбэк
    }
    glm::mat4 model = glm::translate(
        glm::mat4(1.0f), glm::vec3(x + w * 0.5f, y + h * 0.5f, 0.0f));
    model = glm::scale(model, glm::vec3(w, h, 1.0f));
    const glm::mat4 mvp = proj * model;
    gl::UseProgram(sprite_program_);
    // Спрайт с альфой: blending — только на время квада, остальной оверлей —
    // непрозрачные unlit-квады этапа 7 (после вызова program сбрасываем,
    // вызывающий включает свою обратно).
    gl::Enable(GL_BLEND);
    gl::BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl::UniformMatrix4fv(u_sprite_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    gl::Uniform4f(u_sprite_tint_, tint.x, tint.y, tint.z, tint.w);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::BindTexture(GL_TEXTURE_2D, tex);
    gl::BindVertexArray(sprite_vao_);
    gl::DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
    gl::BindTexture(GL_TEXTURE_2D, 0);
    gl::Disable(GL_BLEND);
    gl::UseProgram(0);
}

bool SceneRender::init_item_icons(const std::filesystem::path& assets_root) {
    const std::filesystem::path dir = assets_root / "icons";
    const int total = static_cast<int>(ItemId::Count) - 1;   // без None
    int loaded = 0;
    for (int i = 1; i <= total; ++i) {
        const ItemDef& def = item_def(static_cast<ItemId>(i));
        if (def.icon == nullptr || def.icon[0] == '\0') {
            continue;
        }
        const std::filesystem::path path = dir / def.icon;
        int w = 0, h = 0, comp = 0;
        unsigned char* data = stbi_load(path.string().c_str(), &w, &h, &comp, 4);
        if (data == nullptr) {
            std::fprintf(stderr, "unavoidable: иконка не загрузилась: %s "
                                "(цветовой фолбэк)\n", path.string().c_str());
            continue;
        }
        unsigned tex = 0;
        gl::GenTextures(1, &tex);
        gl::BindTexture(GL_TEXTURE_2D, tex);
        gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA,
                       GL_UNSIGNED_BYTE, data);
        gl::GenerateMipmap(GL_TEXTURE_2D);   // ячейка 68px < текстура 128px
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                          GL_LINEAR_MIPMAP_LINEAR);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::BindTexture(GL_TEXTURE_2D, 0);
        stbi_image_free(data);
        icon_tex_[i] = tex;
        ++loaded;
    }
    std::printf("unavoidable: иконки предметов %d/%d\n", loaded, total);
    return true;   // иконки НЕ критичны: нет файла — цветовой фолбэк
}

unsigned SceneRender::item_icon(ItemId id) const {
    const int i = static_cast<int>(id);
    if (i <= 0 || i >= static_cast<int>(ItemId::Count)) {
        return 0;
    }
    return icon_tex_[i];
}

void SceneRender::draw_inventory_overlay(const Inventory& inv,
                                         const ItemStack& cursor,
                                         float mouse_x, float mouse_y,
                                         std::size_t win_w, std::size_t win_h) {
    if (win_w == 0 || win_h == 0) {
        return;
    }
    // Ортокамера окна с y ВНИЗ: glm::ortho(0, w, h, 0) — переворачивает ось,
    // координаты квадов совпадают с экранными (origin левый-верх).
    const glm::mat4 proj = glm::ortho(0.0f, static_cast<float>(win_w),
                                      static_cast<float>(win_h), 0.0f);

    // Этап 7.2: инвентарь — 2D. Предмет в ячейке — PNG-иконка каталога
    // (спрайт со сглаженной альфой) + бар заполнения стака внизу ячейки
    // (текст количества — этап 9). Нет файла иконки — цветовой фолбэк
    // этапа 7. Порядок: фоны/рамки (unlit) → иконки (sprite+blend) →
    // бары (unlit): каждый вызов draw_ui_sprite сам включает/гасит blend.

    // ── Проход 1: панель, фоны ячеек, рамки-ховеры, цветовые фолбэки ────
    gl::UseProgram(ui_program_);
    gl::Disable(GL_DEPTH_TEST);   // оверлей всегда поверх сцены

    float px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
    InvUiGeom::panel_rect(&px, &py, &pw, &ph);
    draw_ui_quad(proj, px, py, pw, ph, kUiPanelBg);

    const auto draw_slot = [&](const SlotRef& s) {
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
        if (!inv_slot_rect(s, &x, &y, &w, &h)) {
            return;
        }
        const bool hover = mouse_x >= x && mouse_x < x + w &&
                           mouse_y >= y && mouse_y < y + h;
        glm::vec3 color = kUiCellEmpty;
        if (s.area == InvArea::Bag && !inv.bag_unlocked()) {
            color = kUiCellLocked;
        } else if (inv.slot_exists(s) && inv.slot(s).valid() &&
                   item_icon(inv.slot(s).item) == 0) {
            // Фолбэк без ассета: цвет каталога, стаки «полнее» = светлее
            // (визуальный синоним количества — как в этапе 7).
            const ItemStack& st = inv.slot(s);
            const ItemDef& def = item_def(st.item);
            const float fill = 0.55f + 0.45f * static_cast<float>(st.count) /
                                      static_cast<float>(def.max_stack);
            color = def.color * fill;
        } else if (hover) {
            color = kUiCellHover;
        }
        draw_ui_quad(proj, x, y, w, h, color);
        // Рамка-подсветка ячейки под курсором.
        if (hover) {
            const float t = 6.0f;   // толщина рамки
            draw_ui_quad(proj, x, y, w, t, kUiCellHover);
            draw_ui_quad(proj, x, y + h - t, w, t, kUiCellHover);
            draw_ui_quad(proj, x, y, t, h, kUiCellHover);
            draw_ui_quad(proj, x + w - t, y, t, h, kUiCellHover);
        }
    };
    for (int i = 0; i < kInvGridSlots; ++i) {
        draw_slot(SlotRef{InvArea::Grid, i});
    }
    for (int h = 0; h < kInvHandSlots; ++h) {
        draw_slot(SlotRef{InvArea::Hands, h});
    }
    draw_slot(SlotRef{InvArea::Bag, 0});   // до крафта — тёмная «замок»

    // ── Проход 2: 2D-иконки предметов в ячейках ─────────────────────────
    const auto draw_item_icon = [&](const SlotRef& s) {
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
        if (!inv_slot_rect(s, &x, &y, &w, &h)) {
            return;
        }
        const ItemStack& st = inv.slot(s);
        if (st.valid()) {
            draw_ui_sprite(proj, x + 6.0f, y + 6.0f, w - 12.0f, h - 12.0f,
                           item_icon(st.item), glm::vec4(1.0f));
        }
    };
    for (int i = 0; i < kInvGridSlots; ++i) {
        draw_item_icon(SlotRef{InvArea::Grid, i});
    }
    for (int h = 0; h < kInvHandSlots; ++h) {
        draw_item_icon(SlotRef{InvArea::Hands, h});
    }
    draw_item_icon(SlotRef{InvArea::Bag, 0});

    // Стак «в руке мыши» — иконка у курсора, поверх всех ячеек (иконка,
    // либо цветовой фолбэк этапа 7).
    if (cursor.valid()) {
        const unsigned tex = item_icon(cursor.item);
        if (tex != 0) {
            draw_ui_sprite(proj, mouse_x - InvUiGeom::cell * 0.5f,
                           mouse_y - InvUiGeom::cell * 0.5f,
                           InvUiGeom::cell, InvUiGeom::cell, tex,
                           glm::vec4(1.0f));
        } else {
            gl::UseProgram(ui_program_);
            const glm::vec3 c = item_def(cursor.item).color;
            draw_ui_quad(proj, mouse_x - InvUiGeom::cell * 0.5f,
                         mouse_y - InvUiGeom::cell * 0.5f,
                         InvUiGeom::cell, InvUiGeom::cell, c);
        }
    }

    // ── Проход 3: бары заполнения стаков (unlit) ─────────────────────────
    gl::UseProgram(ui_program_);
    const glm::vec3 kBarBg(0.12f, 0.11f, 0.10f);
    const glm::vec3 kBarFill(0.78f, 0.70f, 0.52f);   // тёплый песок
    const auto draw_stack_bar = [&](float x, float y, float w, float h,
                                    const ItemStack& st) {
        if (!st.valid()) {
            return;
        }
        const ItemDef& def = item_def(st.item);
        if (def.max_stack <= 1) {
            return;   // оружие/книга не стакаются — бар не нужен
        }
        const float frac = glm::clamp(
            static_cast<float>(st.count) / static_cast<float>(def.max_stack),
            0.0f, 1.0f);
        draw_ui_quad(proj, x, y, w, h, kBarBg);
        draw_ui_quad(proj, x, y, w * frac, h, kBarFill);
    };
    const auto slot_bar = [&](const SlotRef& s) {
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
        if (!inv_slot_rect(s, &x, &y, &w, &h)) {
            return;
        }
        draw_stack_bar(x + 6.0f, y + h - 11.0f, w - 12.0f, 5.0f, inv.slot(s));
    };
    for (int i = 0; i < kInvGridSlots; ++i) {
        slot_bar(SlotRef{InvArea::Grid, i});
    }
    for (int h = 0; h < kInvHandSlots; ++h) {
        slot_bar(SlotRef{InvArea::Hands, h});
    }
    slot_bar(SlotRef{InvArea::Bag, 0});
    if (cursor.valid()) {
        draw_stack_bar(mouse_x - 22.0f, mouse_y + 34.0f, 44.0f, 4.0f, cursor);
    }

    gl::Enable(GL_DEPTH_TEST);
    gl::UseProgram(0);
}

void SceneRender::draw_hud(float hp01, float hp_max01, float stamina01,
                           float stamina_max01, bool exhausted,
                           std::size_t win_w, std::size_t win_h) {
    // Этап 4+6: две полоски в левом нижнем углу (HP — над стаминой).
    // Тот же unlit-квад, что и у оверлея инвентаря: без шрифтов (текст —
    // этап 9), цвет = семантика (красное HP, жёлтая стамина, красная
    // фаза «выдохся» — бак был в ноль, медленный реген).
    // Этап 7.8 (GDD v2.0 §4.2): дебаффы смертей режут МАКСИМУМЫ. Обе
    // шкалы рисуются в номинальном масштабе (ширина = базовый кап), но
    // хвост [max01..1] — «недоступное» место — красится ПЕПЛОМ ПРОКЛЯТИЯ
    // (холодный лиловый: тёплому фону/красному/жёлтому не родня — читается
    // как «отрезано», а не «пусто»). Пустой фон остаётся только между
    // текущим значением и эффективным капом. Дебаффов нет (max01 = 1) —
    // хвост нулевой, вид неотличим от прежнего.
    if (win_w == 0 || win_h == 0) {
        return;
    }
    const glm::mat4 proj = glm::ortho(0.0f, static_cast<float>(win_w),
                                      static_cast<float>(win_h), 0.0f);
    gl::UseProgram(ui_program_);
    gl::Disable(GL_DEPTH_TEST);

    const glm::vec3 kBg(0.12f, 0.08f, 0.07f);
    // «Недоступно из-за проклятия»: пепельный лиловый (подсветка — юзер
    // просил именно ПОДСВЕТИТЬ недоступную часть, не затемнить).
    const glm::vec3 kLocked(0.48f, 0.32f, 0.55f);
    const float x = 28.0f;

    // HP: широкая полоса, заполнение — от левого края, доля hp01.
    constexpr float kHpW = 260.0f;
    constexpr float kHpH = 16.0f;
    const float y_hp = static_cast<float>(win_h) - 48.0f;
    draw_ui_quad(proj, x, y_hp, kHpW, kHpH, kBg);
    draw_ui_quad(proj, x, y_hp, kHpW * glm::clamp(hp01, 0.0f, 1.0f), kHpH,
                 glm::vec3(0.55f, 0.13f, 0.10f));
    {
        // Хвост недоступного: [кап с дебаффом .. номинал].
        const float lock_x = x + kHpW * glm::clamp(hp_max01, 0.0f, 1.0f);
        const float lock_w = x + kHpW - lock_x;
        if (lock_w > 0.5f) {
            draw_ui_quad(proj, lock_x, y_hp, lock_w, kHpH, kLocked);
        }
    }

    // Стамина: под HP (ближе к краю), ýже.
    constexpr float kStW = 220.0f;
    constexpr float kStH = 12.0f;
    const float y_st = y_hp + kHpH + 8.0f;
    draw_ui_quad(proj, x, y_st, kStW, kStH, kBg);
    const glm::vec3 st_color = exhausted ? glm::vec3(0.70f, 0.20f, 0.15f)
                                         : glm::vec3(0.85f, 0.70f, 0.28f);
    draw_ui_quad(proj, x, y_st, kStW * glm::clamp(stamina01, 0.0f, 1.0f), kStH,
                 st_color);
    {
        const float lock_x = x + kStW * glm::clamp(stamina_max01, 0.0f, 1.0f);
        const float lock_w = x + kStW - lock_x;
        if (lock_w > 0.5f) {
            draw_ui_quad(proj, lock_x, y_st, lock_w, kStH, kLocked);
        }
    }

    gl::Enable(GL_DEPTH_TEST);
    gl::UseProgram(0);
}

unsigned SceneRender::compile_shader(unsigned type, const char* src) {
    unsigned shader = gl::CreateShader(type);
    gl::ShaderSource(shader, 1, &src, nullptr);
    gl::CompileShader(shader);
    int status = 0;
    gl::GetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == 0) {
        char log[1024];
        gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "unavoidable: shader compile error:\n%s\n", log);
        gl::DeleteShader(shader);
        return 0;
    }
    return shader;
}

unsigned SceneRender::make_grid_texture() {
    // 64×64 RGBA, клетка = вся текстура (UV [0..1] на метр). Линии по краям —
    // «угольный» серый на приглушённом тёмном фоне; центр слегка светлее,
    // чтобы клетка читалась как плитка, а не как рамка.
    const int kDim = 64;
    std::vector<unsigned char> px(static_cast<std::size_t>(kDim) * kDim * 4);
    for (int y = 0; y < kDim; ++y) {
        for (int x = 0; x < kDim; ++x) {
            const bool line = (x == 0 || y == 0);
            const std::size_t i = (static_cast<std::size_t>(y) * kDim + x) * 4;
            if (line) {
                px[i + 0] = 96;   px[i + 1] = 88;   px[i + 2] = 80;   px[i + 3] = 255;
            } else {
                // Лёгкий градиент от центра клетки — плитка выжженной земли.
                const float cx = (x - kDim / 2.0f) / (kDim / 2.0f);
                const float cy = (y - kDim / 2.0f) / (kDim / 2.0f);
                const float d = std::sqrt(cx * cx + cy * cy) * 0.35f;
                const unsigned char v = static_cast<unsigned char>(52 - d * 18);
                px[i + 0] = v + 8;  px[i + 1] = v + 5;  px[i + 2] = v;  px[i + 3] = 255;
            }
        }
    }

    unsigned tex = 0;
    gl::GenTextures(1, &tex);
    gl::BindTexture(GL_TEXTURE_2D, tex);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kDim, kDim, 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, px.data());
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl::BindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

bool SceneRender::init(float aspect, const std::filesystem::path& assets_root,
                       const Zone* zone) {
    unsigned vs = compile_shader(GL_VERTEX_SHADER, kVertSrc);
    if (vs == 0) return false;
    unsigned fs = compile_shader(GL_FRAGMENT_SHADER, kFragSrc);
    if (fs == 0) {
        gl::DeleteShader(vs);
        return false;
    }
    program_ = gl::CreateProgram();
    gl::AttachShader(program_, vs);
    gl::AttachShader(program_, fs);
    gl::LinkProgram(program_);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);
    int status = 0;
    gl::GetProgramiv(program_, GL_LINK_STATUS, &status);
    if (status == 0) {
        char log[1024];
        gl::GetProgramInfoLog(program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "unavoidable: program link error:\n%s\n", log);
        return false;
    }

    u_mvp_ = gl::GetUniformLocation(program_, "u_mvp");
    u_model_ = gl::GetUniformLocation(program_, "u_model");
    u_light_dir_ = gl::GetUniformLocation(program_, "u_light_dir");
    u_light_color_ = gl::GetUniformLocation(program_, "u_light_color");
    u_camera_pos_ = gl::GetUniformLocation(program_, "u_camera_pos");
    u_fog_center_ = gl::GetUniformLocation(program_, "u_fog_center");
    u_tint_ = gl::GetUniformLocation(program_, "u_tint");
    u_fog_color_ = gl::GetUniformLocation(program_, "u_fog_color");
    u_fog_density_ = gl::GetUniformLocation(program_, "u_fog_density");

    // Этап 7: unlit-программа оверлея инвентаря (сцена уже без неё не
    // целостна: инвентарь — часть контрольной точки этапа).
    if (!init_ui_program()) {
        return false;
    }

    // Этап 7.2: спрайт-программа и 2D-иконки лута из assets/icons.
    // Спрайт обязателен (оверлей 2D — контрольная точка этапа), иконки —
    // нет: нет файлов — ячейки рисуются цветами этапа 7.
    if (!init_sprite_program()) {
        return false;
    }
    init_item_icons(assets_root);

    // Кэш uniform'ов шейдера один раз: константные свет и туман зададим тут.
    gl::UseProgram(program_);
    gl::Uniform3f(u_light_dir_, kLightDir.x, kLightDir.y, kLightDir.z);
    gl::Uniform3f(u_light_color_, kLightColor.x, kLightColor.y, kLightColor.z);
    gl::Uniform3f(u_fog_color_, kFogColor.x, kFogColor.y, kFogColor.z);
    gl::Uniform1f(u_fog_density_, kFogDensity);
    const int albedo_loc = gl::GetUniformLocation(program_, "u_albedo");
    gl::Uniform1i(albedo_loc, 0);
    gl::UseProgram(0);

    // VAO/VBO/EBO куба — общий лейаут pos(3f) normal(3f) uv(2f), stride 32.
    gl::GenVertexArrays(1, &vao_);
    gl::GenBuffers(1, &vbo_);
    gl::GenBuffers(1, &ebo_);
    gl::BindVertexArray(vao_);
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo_);
    gl::BufferData(GL_ARRAY_BUFFER, sizeof(kBoxVerts), kBoxVerts, GL_STATIC_DRAW);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kBoxIndices), kBoxIndices,
                   GL_STATIC_DRAW);
    gl::VertexAttribPointer(0, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(0));
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(1, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(3 * sizeof(float)));
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(2, 2, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(6 * sizeof(float)));
    gl::EnableVertexAttribArray(2);
    gl::BindVertexArray(0);

    // Земля: квад по габариту зоны (этап 3: поляна теперь из JSON).
    // Y = -0.001, чтобы не драться со стенами за одну плоскость.
    // UV [0..2*half] — каждая клетка сетки = 1 м.
    const float half = zone != nullptr ? zone->ground_half() : 30.0f;
    const float uv = half * 2.0f;
    const float ground_verts[] = {
        -half, -0.001f,  half,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f,
         half, -0.001f,  half,  0.0f, 1.0f, 0.0f,  uv,   0.0f,
         half, -0.001f, -half,  0.0f, 1.0f, 0.0f,  uv,   uv,
        -half, -0.001f, -half,  0.0f, 1.0f, 0.0f,  0.0f, uv,
    };
    const unsigned ground_indices[] = {0, 1, 2, 0, 2, 3};
    gl::GenVertexArrays(1, &ground_vao_);
    gl::GenBuffers(1, &ground_vbo_);
    gl::GenBuffers(1, &ground_ebo_);
    gl::BindVertexArray(ground_vao_);
    gl::BindBuffer(GL_ARRAY_BUFFER, ground_vbo_);
    gl::BufferData(GL_ARRAY_BUFFER, sizeof(ground_verts), ground_verts,
                   GL_STATIC_DRAW);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ground_ebo_);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(ground_indices), ground_indices,
                   GL_STATIC_DRAW);
    gl::VertexAttribPointer(0, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(0));
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(1, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(3 * sizeof(float)));
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(2, 2, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(6 * sizeof(float)));
    gl::EnableVertexAttribArray(2);
    gl::BindVertexArray(0);

    grid_tex_ = make_grid_texture();

    // Этап 3: пропы и лут из зоны (асфальт этапа 2 с его хардкод-таблицей
    // больше не нужен — расстановка живёт в zone_village.json).
    if (zone != nullptr) {
        load_zone_props(*zone, assets_root);
    }

    // Этап 6: модель кости-дропа (skull01). Не критична: файла нет —
    // дроп рисуется боксом-заглушкой в draw_model_at.
    drop_model_ = mesh_pool_.load_prefab(assets_root, "skull01");

    // Depth-тест обязателен: дома/герой/земля в одном кадре.
    gl::Enable(GL_DEPTH_TEST);
    gl::DepthFunc(GL_LESS);

    assets_root_ = assets_root;   // 3.2.2: kit_model грузит лениво позже

    camera_.init(aspect, glm::vec3(0.0f, 0.0f, 0.0f));
    std::printf("unavoidable: scene render ready (program=%u, grid_tex=%u)\n",
                program_, grid_tex_);
    return true;
}

void SceneRender::shutdown() {
    mesh_pool_.shutdown();
    if (grid_tex_ != 0) {
        gl::DeleteTextures(1, &grid_tex_);
        grid_tex_ = 0;
    }
    // Буферы и VAO живут до контекста; при выходе контекст умирает — здесь
    // чистим по-джентльменски, но ошибки не проверяем.
    if (ground_vao_ != 0) {
        gl::DeleteVertexArrays(1, &ground_vao_);
        gl::DeleteBuffers(1, &ground_vbo_);
        gl::DeleteBuffers(1, &ground_ebo_);
        ground_vao_ = ground_vbo_ = ground_ebo_ = 0;
    }
    if (vao_ != 0) {
        gl::DeleteVertexArrays(1, &vao_);
        gl::DeleteBuffers(1, &vbo_);
        gl::DeleteBuffers(1, &ebo_);
        vao_ = vbo_ = ebo_ = 0;
    }
    if (program_ != 0) {
        gl::DeleteProgram(program_);
        program_ = 0;
    }
    if (ui_program_ != 0) {
        gl::DeleteProgram(ui_program_);
        ui_program_ = 0;
    }
    // Этап 7.2: спрайт-конвейер иконок.
    if (sprite_vao_ != 0) {
        gl::DeleteVertexArrays(1, &sprite_vao_);
        gl::DeleteBuffers(1, &sprite_vbo_);
        gl::DeleteBuffers(1, &sprite_ebo_);
        sprite_vao_ = sprite_vbo_ = sprite_ebo_ = 0;
    }
    if (sprite_program_ != 0) {
        gl::DeleteProgram(sprite_program_);
        sprite_program_ = 0;
    }
    for (unsigned& t : icon_tex_) {
        if (t != 0) {
            gl::DeleteTextures(1, &t);
            t = 0;
        }
    }
}

void SceneRender::resize(std::size_t width, std::size_t height) {
    if (width == 0 || height == 0) {
        return;  // свёрнуто
    }
    gl::Viewport(0, 0, static_cast<int>(width), static_cast<int>(height));
    camera_.set_aspect(static_cast<float>(width) / static_cast<float>(height));
}

// ── Этап 3: пропы и лут из зоны ─────────────────────────────────────────────

bool SceneRender::load_zone_props(const Zone& zone,
                                  const std::filesystem::path& assets_root) {
    std::size_t loaded = 0;
    std::size_t wanted = 0;
    // Пропы и точки лута — один список отрисовки (лут визуально тот же GLB;
    // интерактив и роллы — LootRun этапа 7, рендер про них не знает).
    std::vector<ZoneProp> all;
    all.reserve(zone.props().size() + zone.loot().size());
    for (const ZoneProp& p : zone.props()) {
        all.push_back(p);
    }
    for (const LootPoint& p : zone.loot()) {
        all.push_back(ZoneProp{p.prefab, p.pos, p.yaw});
    }

    for (const ZoneProp& zp : all) {
        ++wanted;
        const GlbModel* model = mesh_pool_.load_prefab(assets_root, zp.prefab);
        if (model == nullptr) {
            continue;   // сообщение уже напечатал MeshPool
        }
        Prop prop;
        prop.model = model;
        prop.position = zp.pos;
        prop.yaw = zp.yaw;
        prop.scale = zp.scale;   // gdd2 §2.4: per-instance масштаб
        // Модели конвейера origin-центрированы (min_y ≈ −H/2): ставим на пол.
        prop.y_offset = -model->bounds_min.y;
        props_.push_back(prop);
        ++loaded;
    }
    std::printf("unavoidable: %zu/%zu zone props loaded\n", loaded, wanted);
    return loaded > 0;
}

void SceneRender::draw_props() {
    if (props_.empty()) {
        return;
    }
    for (const Prop& prop : props_) {
        // Этап 7.6: yaw пропа — ГРАДУСЫ из zone JSON: конвертация здесь,
        // на границе данных (draw_model_at с 7.6 принимает радианы).
        draw_model_at(prop.model, prop.position, glm::radians(prop.yaw),
                      glm::vec3(0.8f, 0.75f, 0.7f), glm::vec3(prop.scale));
    }
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
}

// ── Этап 6/7.1: скелеты, дропы, подсветка лута, HP-полоски ─────────────────

void SceneRender::set_skeletons(const Skeleton* skeletons, const float* hp01,
                                const bool* alive, int count,
                                int hovered_index) {
    skeletons_.clear();
    skeletons_.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        SkeletonSlot s;
        s.model = skeletons[i].model;
        s.position = skeletons[i].position;
        s.yaw = skeletons[i].yaw;
        s.hp01 = hp01[i];
        s.alive = alive[i];
        s.hovered = (i == hovered_index);   // этап 7.2: курсор на скелете
        skeletons_.push_back(s);
    }
}

void SceneRender::set_hero(const HeroVisual& hero) {
    // Этап 7.5: App пушит состояние героя на кадр (как set_skeletons —
    // рендер без своего состояния, только читает).
    hero_ = hero;
}

void SceneRender::set_drops(const glm::vec3* positions, int count) {
    drops_.assign(positions, positions + count);
}

void SceneRender::set_loot_hint(const glm::vec3* pos) {
    loot_hint_set_ = pos != nullptr;
    if (pos != nullptr) {
        loot_hint_ = *pos;
    }
}

void SceneRender::draw_model_at(const GlbModel* model, const glm::vec3& pos,
                                float yaw, const glm::vec3& fallback_tint,
                                const glm::vec3& scale,
                                const glm::vec3& texture_tint) {
    // Ассета нет — бокс-заглушка (силуэт капсулы): сцена читается и без
    // GLB, враг «на месте» хотя бы тенью/полоской.
    if (model == nullptr || model->parts.empty()) {
        glm::mat4 box = glm::translate(glm::mat4(1.0f), pos);
        box = glm::scale(box, glm::vec3(0.7f, 1.7f, 0.7f) * scale);
        draw_box_tinted(box, fallback_tint);
        return;
    }
    glm::mat4 mat = glm::translate(glm::mat4(1.0f), pos);
    // Этап 7.6: yaw — РАДИАНЫ (atan2-математика вызывающих: facing игрока,
    // врагов к цели/движению). Прежний glm::radians(yaw) превращал радианы
    // ВТОРОЙ раз (поворот ~1° вместо ~90°): модель почти не вращалась
    // («перс не смотрит на курсор»). Пропы зоны приходят в ГРАДУСАХ (JSON) —
    // конвертация у их вызова ниже, контракт один для всех живых сущностей.
    mat = glm::rotate(mat, yaw, glm::vec3(0, 1, 0));
    if (scale.x != 1.0f || scale.y != 1.0f || scale.z != 1.0f) {
        // Этап 7.5: scale — vec3 (герой: присед-сплющивание по Y;
        // пропы/дропы/скелеты — uniform, поведение прежнее).
        mat = glm::scale(mat, scale);   // gdd2 §2.4: per-instance
    }
    // y_offset ставит origin-центрированную модель на пол: translate по Y
    // ПОСЛЕ rotate/scale — поворот вокруг центра пол не поднимает.
    mat = glm::translate(mat, glm::vec3(0.0f, -model->bounds_min.y, 0.0f));
    const glm::mat4 mvp = camera_.projection() * camera_.view() * mat;
    gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(mat));
    for (const GlbModelPart& part : model->parts) {
        if (part.texture != 0) {
            gl::BindTexture(GL_TEXTURE_2D, part.texture);
            // Этап 7.3: texture_tint — множитель альбедо текстурованной
            // модели (для «сигнальных» поверхностей: кость-дроп); по
            // умолчанию 1 — прежнее поведение пропов/скелетов.
            gl::Uniform3f(u_tint_, texture_tint.x, texture_tint.y,
                          texture_tint.z);
        } else {
            gl::BindTexture(GL_TEXTURE_2D, grid_tex_);
            // baseColorFactor как тинт: без текстуры albedo = белый 1×1
            // был бы невыносимо ярким.
            gl::Uniform3f(u_tint_, part.base_color[0], part.base_color[1],
                          part.base_color[2]);
        }
        gl::BindVertexArray(part.vao);
        gl::DrawElements(GL_TRIANGLES, static_cast<int>(part.index_count),
                         GL_UNSIGNED_INT, nullptr);
        gl::BindVertexArray(0);
    }
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
}

// ── Кит зданий (3.2.2): GLB-модули вместо боксов ───────────────────────────

// Ленивый кэш префабов кита (bld_*): грузим через MeshPool один раз.
const GlbModel* SceneRender::kit_model(const std::string& prefab) {
    auto it = kit_models_.find(prefab);
    if (it != kit_models_.end()) {
        return it->second;   // может быть nullptr — «не грузится»
    }
    const GlbModel* m = mesh_pool_.load_prefab(assets_root_, prefab);
    kit_models_[prefab] = m;
    return m;
}

// Отрисовка одного GLB-модуля кита на позиции ZoneProp: translate →
// rotate(yaw) → scale → Y-подъём (модели origin-центрированы, пол меша
// ниже origin на |bounds_min.y| — стабы имеют пол на −0.72 ед.).
// Метод класса: нужны camera_/uniform-кэш.
void SceneRender::draw_kit_module(const GlbModel* model, const ZoneProp& p) {
    glm::mat4 model_m = glm::translate(glm::mat4(1.0f), p.pos);
    model_m = glm::rotate(model_m, glm::radians(p.yaw), glm::vec3(0, 1, 0));
    model_m = glm::scale(model_m, glm::vec3(p.scale));
    model_m = glm::translate(model_m, glm::vec3(0.0f, -model->bounds_min.y, 0.0f));
    const glm::mat4 mvp = camera_.projection() * camera_.view() * model_m;
    gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(model_m));
    for (const GlbModelPart& part : model->parts) {
        if (part.texture != 0) {
            gl::BindTexture(GL_TEXTURE_2D, part.texture);
            gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
        } else {
            gl::BindTexture(GL_TEXTURE_2D, grid_tex_);
            gl::Uniform3f(u_tint_, part.base_color[0], part.base_color[1],
                          part.base_color[2]);
        }
        gl::BindVertexArray(part.vao);
        gl::DrawElements(GL_TRIANGLES, static_cast<int>(part.index_count),
                         GL_UNSIGNED_INT, nullptr);
        gl::BindVertexArray(0);
    }
}

void SceneRender::draw_house_kit(const ZoneHouse& house) {
    for (const ZoneProp& p : house.kit_props) {
        // Скрытый модуль (hidden_kit от occlusion): вместо полного меша —
        // СТАБ нижней части стены (bld_wall_stub_*), та же позиция/поворот.
        // Стабы крыши/углов не рисуем: крыше стаб не нужен (сверху),
        // угловые столбы малы и почти никогда не перекрывают героя.
        if (p.hidden_kit) {
            if (p.prefab == "bld_roof_flat" || p.prefab == "bld_corner") {
                continue;
            }
            // Стаб двери — на дверной модуль (проём читается в интерьере);
            // окно внизу — глухая стена, как и plain.
            const char* use_name = p.prefab == "bld_wall_door"
                ? "bld_wall_stub_door" : "bld_wall_stub_plain";
            const GlbModel* stub = kit_model(use_name);
            if (stub != nullptr) {
                draw_kit_module(stub, p);
            } else {
                // Фолбэк: тёмный бокс-стаб 0.5 м (как 3.1).
                glm::mat4 model = glm::translate(glm::mat4(1.0f),
                    glm::vec3(p.pos.x, kStubHeight / 2.0f, p.pos.z));
                model = glm::rotate(model, glm::radians(p.yaw), glm::vec3(0, 1, 0));
                model = glm::scale(model, glm::vec3(
                    1.99f * p.scale, kStubHeight, 0.3f * p.scale));
                draw_box_tinted(model, glm::vec3(0.16f, 0.14f, 0.12f));
            }
            continue;
        }
        const GlbModel* m = kit_model(p.prefab);
        if (m != nullptr) {
            draw_kit_module(m, p);
        }
    }
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
}

// Бокс одной стены (фолбэк без кита): скрытая → тёмный стаб 0.5 м,
// крыша скрыта целиком; обычная — бокс с тинтом цвета стены/крыши.
void SceneRender::draw_wall_box(const ZoneWall& wall, const glm::vec3& wall_tint,
                                const glm::vec3& roof_tint) {
    if (wall.hidden) {
        if (wall.is_roof) {
            return;
        }
        glm::mat4 model = glm::translate(glm::mat4(1.0f),
            glm::vec3(wall.center.x, kStubHeight / 2.0f, wall.center.z));
        model = glm::rotate(model, glm::radians(wall.yaw), glm::vec3(0, 1, 0));
        model = glm::scale(model,
            glm::vec3(wall.half.x * 2.0f, kStubHeight,
                      wall.half.z * 2.0f));
        draw_box_tinted(model, wall_tint);
        return;
    }
    glm::mat4 model = glm::translate(glm::mat4(1.0f), wall.center);
    model = glm::rotate(model, glm::radians(wall.yaw), glm::vec3(0, 1, 0));
    model = glm::scale(model, wall.half * 2.0f);
    draw_box_tinted(model, wall.is_roof ? roof_tint : wall_tint);
}

void SceneRender::draw_skeleton_hp(std::size_t win_w, std::size_t win_h) {
    // Этап 7.3 (запрос юзера: «хп бар врагов должен быть такой же как у
    // игрока»): прежние МИРОВЫЕ боксы над головой шли через lit-шейдер с
    // сеткой-альбедо — полоска выглядела чужеродной на фоне чистых 2D
// полосок героя. Теперь — тот же путь (ui_program_, unlit-квад, те же
// цвета, заполнение от левого края), якорь проецируется в экран. Пройти
// может и скелет ЗА стеной (полоска рисуется поверх) — как и в 7.2,
// MVP-допущение; лечится рейкастом видимости в 8+.
    if (win_w == 0 || win_h == 0 || skeletons_.empty()) {
        return;
    }
    const glm::mat4 pv = camera_.projection() * camera_.view();
    const glm::mat4 proj = glm::ortho(0.0f, static_cast<float>(win_w),
                                      static_cast<float>(win_h), 0.0f);
    gl::UseProgram(ui_program_);
    gl::Disable(GL_DEPTH_TEST);
    for (const SkeletonSlot& s : skeletons_) {
        // Видимость — правило 7.2: наведённый курсором всегда (даже
        // здоровый), раненый и без наведения (состояние боя важнее
        // чистоты кадра).
        if (!s.alive || !(s.hovered || s.hp01 < 0.999f)) {
            continue;
        }
        const glm::vec4 clip = pv * glm::vec4(
            s.position.x, s.position.y + kSkullBarAnchorY, s.position.z, 1.0f);
        if (clip.w == 0.0f) {
            continue;
        }
        const glm::vec2 ndc(clip.x / clip.w, clip.y / clip.w);
        if (std::fabs(ndc.x) > 1.0f || std::fabs(ndc.y) > 1.0f) {
            continue;   // якорь за экраном — полоску не вешаем
        }
        // NDC → пиксели окна, y переворачиваем (GL снизу-вверх, окно —
        // сверху-вниз; как в pick_hovered_skeleton).
        const float sx = (ndc.x * 0.5f + 0.5f) * static_cast<float>(win_w);
        const float sy = (0.5f - ndc.y * 0.5f) * static_cast<float>(win_h);
        const float hp = glm::clamp(s.hp01, 0.0f, 1.0f);
        draw_ui_quad(proj, sx - kSkullBarW * 0.5f, sy, kSkullBarW, kSkullBarH,
                     kSkullBarBg);
        if (hp > 0.0f) {
            draw_ui_quad(proj, sx - kSkullBarW * 0.5f, sy, kSkullBarW * hp,
                         kSkullBarH, kSkullBarFill);
        }
    }
    gl::Enable(GL_DEPTH_TEST);
    gl::UseProgram(0);
}

// ── Этап 7.4: тосты подбора ─────────────────────────────────────────────

void SceneRender::draw_pickup_toasts(const PickupFeed& feed,
                                     std::size_t win_w, std::size_t win_h) {
    // Плашки в ПРАВОМ ВЕРХНЕМ углу (лево — панель инвентаря, левый низ —
    // HUD героя), стопкой вниз: СЛОТ 0 — новейший тост (самое видное место).
    // Слои кадра: сцена → HUD → тосты → инвентарь-оверлей (модальная
    // панель поверх всего — вызывается App'ом до draw_inventory_overlay).
    if (win_w == 0 || win_h == 0 || feed.size() == 0) {
        return;
    }
    const glm::mat4 proj = glm::ortho(0.0f, static_cast<float>(win_w),
                                      static_cast<float>(win_h), 0.0f);
    gl::UseProgram(ui_program_);
    gl::Disable(GL_DEPTH_TEST);
    // Полупрозрачные квады: blending на весь проход. draw_ui_sprite гасит
    // его на время иконки (7.2) — после спрайта включаем обратно.
    gl::Enable(GL_BLEND);
    gl::BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float x0 = static_cast<float>(win_w) - kToastRight - kToastW;

    // Проход 1: фоны, цветовые полоски, бары стаков (unlit-квады с альфой).
    for (int slot = 0; slot < feed.size(); ++slot) {
        // Новейший — в КОНЦЕ ленты (push_back), рисуем его верхним слотом.
        const PickupToast& t = feed.at(feed.size() - 1 - slot);
        const float a = PickupFeed::alpha_for(t.age);
        if (a <= 0.0f) {
            continue;   // родился только что (fade-in с нуля) — пропускаем
        }
        const float y = kToastTop + slot * (kToastH + kToastGap);
        const ItemDef& def = item_def(t.item);
        draw_ui_quad_alpha(proj, x0, y, kToastW, kToastH, kToastBg, a);
        draw_ui_quad_alpha(proj, x0, y, kToastStrip, kToastH, def.color, a);
        // Бар стака — «сколько набрано» без текста (конвенция оверлея);
        // оружие/книга (max_stack 1) без бара, как в инвентаре.
        if (def.max_stack > 1) {
            const float frac = glm::clamp(
                static_cast<float>(t.count) / static_cast<float>(def.max_stack),
                0.0f, 1.0f);
            draw_ui_quad_alpha(proj, x0 + kToastBarX, y + kToastH - 14.0f,
                               kToastBarW, 6.0f, kToastBarBg, a);
            draw_ui_quad_alpha(proj, x0 + kToastBarX, y + kToastH - 14.0f,
                               kToastBarW * frac, 6.0f, kToastBarFill, a);
        }
    }

    // Проход 2: иконки предметов (спрайт 7.2; нет файла — цветовой фолбэк
    // этапа 7). Альфа тоста — в RGBA-тинте спрайта.
    for (int slot = 0; slot < feed.size(); ++slot) {
        const PickupToast& t = feed.at(feed.size() - 1 - slot);
        const float a = PickupFeed::alpha_for(t.age);
        if (a <= 0.0f) {
            continue;
        }
        const float y = kToastTop + slot * (kToastH + kToastGap);
        const ItemDef& def = item_def(t.item);
        const unsigned tex = item_icon(t.item);
        if (tex != 0) {
            draw_ui_sprite(proj, x0 + 14.0f, y + 8.0f, 40.0f, 40.0f, tex,
                           glm::vec4(1.0f, 1.0f, 1.0f, a));
            // Спрайт погасил blending и программу — возвращаем для
            // следующих quad-ов прохода (как в оверлее инвентаря).
            gl::Enable(GL_BLEND);
            gl::BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            gl::UseProgram(ui_program_);
        } else {
            draw_ui_quad_alpha(proj, x0 + 14.0f, y + 8.0f, 40.0f, 40.0f,
                               def.color, a);
        }
    }

    gl::Disable(GL_BLEND);
    gl::Enable(GL_DEPTH_TEST);
    gl::UseProgram(0);
}

// ── Этап 3.1: дома — боксы стен/крыш, скрытие по перекрытию ────────────────

void SceneRender::draw_zone_houses(const Zone& zone) {
    for (const ZoneHouse& house : zone.houses()) {
        for (const ZoneWall& wall : house.walls) {
            // Diablo-скрытие по перекрытию (ревью 3.1): стена между
            // камерой и героем перекрывает героя → вместо стены СТАБ
            // высотой kStubHeight — периметр здания читается, интерьер
            // и герой видны. Крыша при перекрытии не рисуется вовсе
            // (стаб крыши не имеет смысла: она сверху). Физика НЕ
            // меняется: коллизии/рейкасты видят все стены (план §5.2).
            if (wall.hidden) {
                if (wall.is_roof) {
                    continue;
                }
                // Стаб: тот же бокс, прижатый к полу, рост kStubHeight.
                glm::mat4 model = glm::translate(glm::mat4(1.0f),
                    glm::vec3(wall.center.x, kStubHeight / 2.0f,
                              wall.center.z));
                model = glm::rotate(model, glm::radians(wall.yaw),
                                    glm::vec3(0, 1, 0));
                model = glm::scale(model,
                    glm::vec3(wall.half.x * 2.0f, kStubHeight,
                              wall.half.z * 2.0f));
                draw_box_tinted(model, house.wall_color);
                continue;
            }
            // Куб (полуразмер 0.5) → габариты стены через scale.
            glm::mat4 model = glm::translate(glm::mat4(1.0f), wall.center);
            model = glm::rotate(model, glm::radians(wall.yaw), glm::vec3(0, 1, 0));
            model = glm::scale(model, wall.half * 2.0f);
            const glm::vec3& tint = wall.is_roof ? house.roof_color
                                                 : house.wall_color;
            draw_box_tinted(model, tint);
        }
    }
}

// ── Кадр ────────────────────────────────────────────────────────────────────

void SceneRender::draw_ground() {
    gl::BindVertexArray(ground_vao_);
    gl::DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
}

void SceneRender::draw_box_tinted(const glm::mat4& model, const glm::vec3& tint) {
    const glm::mat4 mvp = camera_.projection() * camera_.view() * model;
    gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(model));
    gl::Uniform3f(u_tint_, tint.x, tint.y, tint.z);
    // Герой и стены красятся СЕТКОЙ (плановая текстура этапа 1): после
    // draw_props активна текстура последнего пропа — без явного бинда
    // герой наследовал бы чужой albedo (поймано пиксель-чеком этапа 3:
    // тинт героя давал чужие (255,152,90) вместо «ржавого» по сетке).
    gl::BindTexture(GL_TEXTURE_2D, grid_tex_);
    gl::BindVertexArray(vao_);
    gl::DrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);   // сброс для следующей геометрии
}

void SceneRender::draw(const glm::mat4& hero_matrix, const Zone* zone) {
    // Фон = цвет тумана: сцена растворяется в «выжженный лес» бесшовно.
    gl::ClearColor(kFogColor.x, kFogColor.y, kFogColor.z, 1.0f);
    gl::Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    gl::UseProgram(program_);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::BindTexture(GL_TEXTURE_2D, grid_tex_);

    gl::Uniform3f(u_camera_pos_, camera_.eye().x, camera_.eye().y, camera_.eye().z);
    const glm::vec3& tgt = camera_.target();
    gl::Uniform3f(u_fog_center_, tgt.x, tgt.y, tgt.z);

    // Земля: identity-модель. GLM столбцовый: MVP = proj * view * model.
    const glm::mat4 identity(1.0f);
    const glm::mat4 ground_mvp = camera_.projection() * camera_.view() * identity;
    gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(ground_mvp));
    gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(identity));
    draw_ground();

    // Дома (этап 3) до пропов: пропы могут стоять вплотную к стенам.
    // 3.2.2: кит-модули GLB (draw_house_kit) ЗАМЕНЯЮТ процедурные боксы
    // draw_zone_houses; боксы — фолбэк, если мешы кита не грузятся.
    if (zone != nullptr) {
        const bool kit_ok = zone->houses().empty() ||
            zone->houses()[0].kit_props.empty() ||
            kit_model("bld_wall_plain") != nullptr;
        if (kit_ok) {
            for (const ZoneHouse& house : zone->houses()) {
                if (!house.kit_props.empty()) {
                    draw_house_kit(house);
                } else {
                    for (const ZoneWall& wall : house.walls) {
                        draw_wall_box(wall, house.wall_color, house.roof_color);
                    }
                }
            }
        } else {
            draw_zone_houses(*zone);
        }
    }

    // Пропы/лут зоны, затем герой (рисуем после — поверх в depth-порядке).
    draw_props();

    // Дропы-кости (этап 6 → 7.3): череп ~30 см НА полу. Фикс ревью-6,
    // потерянный в merge 7.1: тогда кость рисовалась scale 1.0 по центру
    // капсулы — «череп огромный». DepthMask(false): изо-луч к нижним
    // вершинам «зарывается» под плоскость земли и depth-тест вырезает
    // ВЕСЬ меш (диагноз ревью-6, CI-дифф с --kill-enemies) — кость
    // рисуется поверх, заметность трофея важнее строгой глубины. Тинт 1.45
    // (не 1.0 и не 2.0): при 1.0 кость тонет в тёмных плитках, при 2.0
    // пересвет — глазницы/текстура вымываются в белое пятно (оба пойманы
    // VLM-чеком кадров --kill-enemies); 1.45 — бледная кость с деталью.
    gl::DepthMask(GL_FALSE);
    gl::Disable(GL_DEPTH_TEST);
    for (const glm::vec3& p : drops_) {
        draw_model_at(drop_model_, glm::vec3(p.x, 0.0f, p.z), 0.0f,
                      glm::vec3(1.45f, 1.40f, 1.20f), glm::vec3(kDropScale),
                      glm::vec3(1.45f, 1.40f, 1.20f));
    }
    gl::Enable(GL_DEPTH_TEST);
    gl::DepthMask(GL_TRUE);

    // Подсветка ближайшей обыскиваемой точки лута (этап 7.1): яркая
    // «тарелка» на полу — «что E сейчас обыщет», без текста (HUD-9).
    // Тинт > 1: lit-шейдер умножает его на сетку-альбедо (~0.2) и свет —
    // «обычная» яркость 1.0 утонула бы в полу (замер пиксель-чеком).
    if (loot_hint_set_) {
        glm::mat4 plate = glm::translate(glm::mat4(1.0f),
            glm::vec3(loot_hint_.x, 0.02f, loot_hint_.z));
        plate = glm::scale(plate, glm::vec3(1.35f, 0.04f, 1.35f));
        draw_box_tinted(plate, glm::vec3(4.6f, 3.7f, 1.2f));
    }

    // Скелеты-враги/манекены (этап 6): после пропов, поверх в depth-порядке.
    // Этап 7.3: ХП-полоски — отдельным 2D-проходом ПОСЛЕ draw() (App зовёт
    // draw_skeleton_hp) — тем же стилем, что HUD героя, а не мировыми
    // боксами под lit-шейдером; правило видимости то же, что в 7.2
    // (наведённый — всегда, раненый — и без наведения).
    for (const SkeletonSlot& s : skeletons_) {
        draw_model_at(s.model, s.position, s.yaw, glm::vec3(0.8f, 0.75f, 0.7f));
    }

    // Герой (этап 7.5): модель hero_body — поворот к прицелу, bob, присед.
    // Нет ассета — прежний бокс-силуэт капсулы с ржаво-каменным тинтом
    // (наследие куба этапа 1); фолбэк и модель — один путь в draw_model_at.
    // Этап 7.6: scale — vec3 из HeroVisual (подгон ЛЮБОЙ модели героя под
    // капсулу: fit по росту + присед-сплющивание), yaw — радианы.
    if (hero_.model != nullptr && !hero_.model->parts.empty()) {
        draw_model_at(hero_.model, hero_.position, hero_.yaw,
                      glm::vec3(1.6f, 0.9f, 0.6f), hero_.scale);
    } else {
        draw_box_tinted(hero_matrix, glm::vec3(1.6f, 0.9f, 0.6f));
    }

    gl::BindTexture(GL_TEXTURE_2D, 0);
    gl::UseProgram(0);
}

}  // namespace unav
