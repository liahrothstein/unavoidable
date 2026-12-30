// Этап 1→3: реализация сценического рендера. Ключевые решения:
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

#include "scene_render.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "zone.h"

namespace unav {

namespace {

// GL_* литералы: glcorearb.h включён через gl_loader.h, значения совпадают.

// Направление света: низкое «усталое» солнце из-за кадра — тёмный тон игры.
// Нормализуется в шейдере.
constexpr glm::vec3 kLightDir = glm::vec3(0.35f, 0.75f, 0.55f);
constexpr glm::vec3 kLightColor = glm::vec3(0.95f, 0.88f, 0.78f);
// Туман = фон «выжженного леса».
constexpr glm::vec3 kFogColor = glm::vec3(0.07f, 0.06f, 0.05f);
// Плотность тумана — по горизонтальной дистанции от центра взгляда.
constexpr float kFogDensity = 0.025f;

// HUD этапа 4 — шкала стамины. Flat-шейдер: NDC-квад, цвет — uniform;
// ни света, ни тумана — HUD читается всегда, это UI, не мир.
const char* kHudVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 a_pos;    // NDC [0..1]-квад масштабирует u_model

uniform mat3x2 u_model;                // xy-смещение + масштаб

void main() {
    gl_Position = vec4(u_model * vec3(a_pos, 1.0), 0.0, 1.0);
}
)GLSL";
const char* kHudFragSrc = R"GLSL(#version 330 core
uniform vec3 u_color;

out vec4 frag_color;

void main() {
    frag_color = vec4(u_color, 1.0);
}
)GLSL";
// Геометрия HUD-квада: pos2D [0..1]², 4 вершины + треугольники (0,1,2, 2,1,3).
constexpr float kHudQuadVerts[] = {
    0.0f, 0.0f,
    1.0f, 0.0f,
    0.0f, 1.0f,
    1.0f, 1.0f,
};
constexpr unsigned kHudQuadIndices[] = {0, 1, 2, 2, 1, 3};
// Размеры полоски стамины в долях окна (ширина×высота). Тонкая плашка
// в левом нижнем углу — как в Diablo-клонах: не перекрывает героя
// (герой в центре), не мешает обзору.
constexpr float kStaminaBarW = 0.22f;
constexpr float kStaminaBarH = 0.018f;
constexpr float kStaminaMarginX = 0.012f;
constexpr float kStaminaMarginY = 0.024f;
// Цвета: янтарная заливка «дыхания», тёмный фон-подложка; при
// погашенном спринте заливка краснеет — игрок видит состояние
// гистерезиса, не только уровень.
constexpr glm::vec3 kStaminaFill(0.85f, 0.62f, 0.25f);
constexpr glm::vec3 kStaminaFillLocked(0.75f, 0.22f, 0.14f);
constexpr glm::vec3 kStaminaBack(0.10f, 0.09f, 0.08f);
// Полоски HP скелетов (5.1): тёмно-красная заливка на почти-чёрной
// подложке — читается на светлом полу и тёмном лесу, не спорит с
// янтарной стаминой игрока.
constexpr glm::vec3 kHpFill(0.62f, 0.16f, 0.10f);
constexpr glm::vec3 kHpBack(0.05f, 0.05f, 0.05f);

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

    // HUD этапа 4: flat-программа + VAO квада (pos2D, stride 8).
    // Отдельный проход, а не u_tint в lit-шейдере: HUD — это UI, его
    // не красят ни свет, ни туман, ни сетка-текстура.
    {
        const unsigned hud_vs = compile_shader(GL_VERTEX_SHADER, kHudVertSrc);
        const unsigned hud_fs =
            hud_vs != 0 ? compile_shader(GL_FRAGMENT_SHADER, kHudFragSrc) : 0;
        if (hud_vs != 0 && hud_fs != 0) {
            hud_program_ = gl::CreateProgram();
            gl::AttachShader(hud_program_, hud_vs);
            gl::AttachShader(hud_program_, hud_fs);
            gl::LinkProgram(hud_program_);
            u_hud_model_loc_ = gl::GetUniformLocation(hud_program_, "u_model");
            u_hud_color_ = gl::GetUniformLocation(hud_program_, "u_color");
        }
        if (hud_vs != 0) gl::DeleteShader(hud_vs);
        if (hud_fs != 0) gl::DeleteShader(hud_fs);
        int hud_status = 0;
        gl::GetProgramiv(hud_program_, GL_LINK_STATUS, &hud_status);
        if (hud_status == 0) {
            char log[1024];
            gl::GetProgramInfoLog(hud_program_, sizeof(log), nullptr, log);
            std::fprintf(stderr, "unavoidable: HUD program link error:\n%s\n", log);
            hud_program_ = 0;   // сцена живёт без HUD-полоски
        } else {
            gl::GenVertexArrays(1, &hud_vao_);
            gl::GenBuffers(1, &hud_vbo_);
            gl::GenBuffers(1, &hud_ebo_);
            gl::BindVertexArray(hud_vao_);
            gl::BindBuffer(GL_ARRAY_BUFFER, hud_vbo_);
            gl::BufferData(GL_ARRAY_BUFFER, sizeof(kHudQuadVerts), kHudQuadVerts,
                           GL_STATIC_DRAW);
            gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, hud_ebo_);
            gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kHudQuadIndices),
                           kHudQuadIndices, GL_STATIC_DRAW);
            gl::VertexAttribPointer(0, 2, GL_FLOAT, 0, 2 * sizeof(float),
                                    reinterpret_cast<const void*>(0));
            gl::EnableVertexAttribArray(0);
            gl::BindVertexArray(0);
        }
    }

    // Этап 3: пропы и лут из зоны (асфальт этапа 2 с его хардкод-таблицей
    // больше не нужен — расстановка живёт в zone_village.json).
    assets_root_ = assets_root;
    if (zone != nullptr) {
        load_zone_props(*zone, assets_root);
    }

    // Depth-тест обязателен: дома/герой/земля в одном кадре.
    gl::Enable(GL_DEPTH_TEST);
    gl::DepthFunc(GL_LESS);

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
    // HUD этапа 4: тот же джентльменский клинап.
    if (hud_vao_ != 0) {
        gl::DeleteVertexArrays(1, &hud_vao_);
        gl::DeleteBuffers(1, &hud_vbo_);
        gl::DeleteBuffers(1, &hud_ebo_);
        hud_vao_ = hud_vbo_ = hud_ebo_ = 0;
    }
    if (hud_program_ != 0) {
        gl::DeleteProgram(hud_program_);
        hud_program_ = 0;
    }
    if (program_ != 0) {
        gl::DeleteProgram(program_);
        program_ = 0;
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
    // Пропы и лут — один список отрисовки (лут визуально тот же GLB;
    // интерактивные точки лута появятся на этапе 7).
    std::vector<ZoneProp> all;
    all.reserve(zone.props().size() + zone.loot().size());
    for (const ZoneProp& p : zone.props()) {
        all.push_back(p);
    }
    for (const ZoneProp& p : zone.loot()) {
        all.push_back(p);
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
        glm::mat4 model = glm::translate(glm::mat4(1.0f), prop.position);
        model = glm::rotate(model, glm::radians(prop.yaw), glm::vec3(0, 1, 0));
        // y_offset ставит origin-центрированную модель на пол: translate по Y
        // ПОСЛЕ rotate — поворот вокруг своего центра не поднимает пол.
        model = glm::translate(model, glm::vec3(0.0f, prop.y_offset, 0.0f));
        const glm::mat4 mvp = camera_.projection() * camera_.view() * model;
        gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
        gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(model));
        for (const GlbModelPart& part : prop.model->parts) {
            if (part.texture != 0) {
                gl::BindTexture(GL_TEXTURE_2D, part.texture);
                gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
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
    }
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
}

// ── Этап 3.1: дома — боксы стен/крыш, скрытие по перекрытию ────────────────

void SceneRender::draw_zone_houses(const Zone& zone) {
    for (const ZoneHouse& house : zone.houses()) {
        for (const ZoneWall& wall : house.walls) {
            draw_wall_box(wall, house.wall_color, house.roof_color);
        }
    }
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
// Метод класса: нужен camera_/uniform-кэш.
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
                draw_box_tinted(model, house.wall_color);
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

// Этап 5.1: скелеты-манекены. Сет App кладёт список на кадр (позиции из
// физики, yaw — лицом к игроку), draw() рисует их после пропов, до героя.
// Боксы-этап-5 рисовались ДО draw() — glClear затирал (юзер: «нету
// манекенов»); теперь честно внутри кадра. HP-массивы копируются сюда же
// для полосок.
void SceneRender::set_skeletons(const Skeleton* skels, const float* hp01,
                                const bool* alive, int count,
                                const glm::vec3& focus) {
    skeletons_.clear();
    hp_positions_.clear();
    hp_values01_.clear();
    hp_alive_.clear();
    hp_focus_ = focus;
    for (int i = 0; i < count; ++i) {
        skeletons_.push_back(skels[i]);
        hp_positions_.push_back(skels[i].position);
        hp_values01_.push_back(hp01 != nullptr ? hp01[i] : 1.0f);
        hp_alive_.push_back(alive != nullptr ? (alive[i] ? 1 : 0) : 1);
    }
}

void SceneRender::draw_skeletons() {
    for (const Skeleton& s : skeletons_) {
        if (s.model == nullptr) {
            continue;   // модель не загрузилась — рисуем ничего
        }
        glm::mat4 model = glm::translate(glm::mat4(1.0f), s.position);
        model = glm::rotate(model, glm::radians(s.yaw), glm::vec3(0.0f, 1.0f, 0.0f));
        // Модели конвейера origin-центрированы: ставим на пол (низ
        // капсулы = position.y − 0.85; модель поднята на bounds_min).
        model = glm::translate(model, glm::vec3(0.0f, -s.model->bounds_min.y - 0.85f, 0.0f));
        const glm::mat4 mvp = camera_.projection() * camera_.view() * model;
        gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
        gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(model));
        for (const GlbModelPart& part : s.model->parts) {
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
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
}

// Мир → NDC: view*proj (столбцовый GLM: proj * view * vec). Ортокамера —
// w=1, деления нет; за дальней плоскостью NDC-поза бессмысленна, но
// полоски у нас в кадре (скелеты у спавна).
glm::vec3 SceneRender::world_to_ndc(const glm::vec3& world) const {
    const glm::vec4 clip = camera_.projection() * camera_.view()
                            * glm::vec4(world, 1.0f);
    return glm::vec3(clip.x, clip.y, clip.z);
}

// Полоски HP над скелетами: тёмная подложка + красная заливка доли.
// Размер — в ДОЛЯХ ЭКРАНА (как стамина): на 1600×900 полоска 0.04 ширины
// = 64 px — читается на изометрии, не мешает обзору.
// Этап 6 (ревью: «полоска хп только при наведении курсора»): рисуем
// ТОЛЬКО скелета в kFocusRadius от точки пола под курсором — всех сразу
// не пестрим; NaN в Y фокуса (мышь вне пола) = ни одной полоски.
void SceneRender::draw_health_bars(const glm::vec3* world_pos, const float* hp01,
                                    const bool* alive, int count) {
    if (count <= 0 || world_pos == nullptr || hp01 == nullptr) {
        return;
    }
    const bool focus_valid =
        !std::isnan(hp_focus_.y) && !std::isinf(hp_focus_.y);
    if (!focus_valid) {
        return;   // курсор вне пола — полосок нет
    }
    gl::UseProgram(hud_program_);
    const glm::vec2 bar_size(0.040f, 0.007f);   // ~64×12 px на 1600×900
    for (int i = 0; i < count; ++i) {
        // Наведение: расстояние XZ от курсора до скелета ≤ радиуса.
        const glm::vec2 to_skel(world_pos[i].x - hp_focus_.x,
                                world_pos[i].z - hp_focus_.z);
        if (glm::length(to_skel) > kFocusRadius) {
            continue;   // не под курсором — полоски нет
        }
        // Над головой: центр тела + рост (1.7 м) + зазор.
        const glm::vec3 head = world_pos[i] + glm::vec3(0.0f, 1.95f, 0.0f);
        const glm::vec3 ndc = world_to_ndc(head);
        if (ndc.x < -1.2f || ndc.x > 1.2f || ndc.y < -1.2f || ndc.y > 1.2f) {
            continue;   // скелет за краем экрана
        }
        // NDC → оконные доли [0..1] (draw_hud_quad ждёт их).
        const float cx = 0.5f * ndc.x + 0.5f;
        const float cy = 0.5f * ndc.y + 0.5f;
        const glm::vec2 corner(cx - bar_size.x * 0.5f, cy);
        // Подложка видна всегда (труп = «пустая» полоска).
        draw_hud_quad(corner, bar_size, kHpBack);
        const bool dead = alive != nullptr && !alive[i];
        if (!dead && hp01[i] > 0.0f) {
            draw_hud_quad(corner, glm::vec2(bar_size.x * hp01[i], bar_size.y),
                          kHpFill);
        }
    }
    gl::UseProgram(0);
}

void SceneRender::draw(const glm::mat4& hero_matrix, const Zone* zone,
                       float stamina01, bool exhausted, float hero_hp01) {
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

    // Пропы/лут зоны, затем скелеты-манекены и герой (после пропов —
    // поверх в depth-порядке).
    draw_props();
    draw_skeletons();
    // Этап 6: транзиентные пропы кадра (дроп-кости) — после скелетов.
    draw_transient_props();

    // Герой: ржаво-каменный тинт (наследие куба этапа 1).
    draw_box_tinted(hero_matrix, glm::vec3(1.6f, 0.9f, 0.6f));

    gl::BindTexture(GL_TEXTURE_2D, 0);
    gl::UseProgram(0);

    // HUD поверх сцены (этап 4): отключаем depth-write, чтобы полоска
    // не дралась с миром за z, и рисуем после всей сцены. Отдельный
    // glClear НЕ нужен — сцена уже нарисована, HUD только поверх.
    // 5.1: сюда же полоски HP скелетов — мир→NDC, тот же flat-шейдер.
    if (hud_program_ != 0) {
        gl::Disable(GL_DEPTH_TEST);
        draw_health_bars(hp_positions_.data(), hp_values01_.data(),
                         reinterpret_cast<const bool*>(hp_alive_.data()),
                         static_cast<int>(hp_positions_.size()));
        draw_stamina_bar(stamina01, exhausted);
        // Этап 6: HP игрока над стаминой — урон врагов виден (ревью
        // юзера: «где хп бар?»). Тот же flat-пасс, ниже после стамины.
        draw_hero_hp_bar(hero_hp01);
        gl::Enable(GL_DEPTH_TEST);
    }
}

void SceneRender::draw_hud_quad(const glm::vec2& corner, const glm::vec2& size,
                                const glm::vec3& color) {
    // NDC-квад. Аргументы — в «оконных» долях [0..1] от левого-НИЖНЕГО
    // угла (так удобнее думать про UI), здесь переводим в NDC [-1..1]:
    // x_ndc = 2*x - 1 (лево = -1), y_ndc = 2*y - 1 (низ = -1).
    // GLM mat3x2 = 3 столбца × 2 строки; конструктор заполняет ПО
    // СТОЛБЦАМ: col0=(sx,0), col1=(0,sy), col2=(tx,ty), и
    // mat*vec3(a,1) = (sx*a.x + tx, sy*a.y + ty). Поймано пиксель-
    // чеком: в первой версии квад был в [0..1] и полоска висела
    // в центре экрана (x>0 = правая половина NDC).
    const glm::vec2 ndc_corner(2.0f * corner.x - 1.0f,
                               2.0f * corner.y - 1.0f);
    const glm::vec2 ndc_size(2.0f * size.x, 2.0f * size.y);
    const glm::mat3x2 model(ndc_size.x, 0.0f,
                            0.0f, ndc_size.y,
                            ndc_corner.x, ndc_corner.y);
    gl::UniformMatrix3x2fv(u_hud_model_loc_, 1, GL_FALSE, glm::value_ptr(model));
    gl::Uniform3f(u_hud_color_, color.x, color.y, color.z);
    gl::BindVertexArray(hud_vao_);
    gl::DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
}

void SceneRender::draw_stamina_bar(float stamina01, bool exhausted) {
    // Flat-программу биндим здесь (а не в draw_hud_quad): один бинд на
    // полоску, три квада — юниформы и VAO уже адресованы ей. Сцена
    // оставила UseProgram(0) — без явного бинда юниформы ушли бы в
    // никуда (поймано пиксель-чеком: полоска отсутствовала).
    gl::UseProgram(hud_program_);

    // Полный кадр: тёмная подложка-« рамка» чуть больше заливки, чтобы
    // уровень читался и на тёмном фоне леса.
    const glm::vec2 bar_size(kStaminaBarW, kStaminaBarH);
    const glm::vec2 bar_corner(kStaminaMarginX, kStaminaMarginY);

    draw_hud_quad(bar_corner, bar_size, kStaminaBack);

    // Заливка: доля бака. Цвет — «дыхание» (янтарный) в норме, красный
    // в фазе «выдохся» (бак был в ноль; 4.2.2 — до СЕРЕДИНЫ шкалы,
    // с середины снова янтарная и спринт доступен) — игрок без цифр
    // видит, ЧТО происходит: бежит/выдохся/отдышится вот здесь.
    const float fill_w = kStaminaBarW * stamina01;
    const glm::vec3 fill = exhausted ? kStaminaFillLocked : kStaminaFill;
    if (fill_w > 0.0f) {
        draw_hud_quad(bar_corner, glm::vec2(fill_w, kStaminaBarH), fill);
    }
    // 4.2: насечка-порог убрана — гистерезиса min_sprint/min_resume
    // больше нет; красная заливка вместо насечки сообщает «выдохся».
}

void SceneRender::draw_hero_hp_bar(float hp01) {
    // Этап 6 (ревью юзера: «где хп бар?»): здоровье игрока — полоска
    // НАД стаминой (левый нижний угол): тёмная подложка + тёмно-красная
    // заливка доли. Заливка тускнеет к низу HP (0.35 доли — «на
    // пределе»): игрок видит и сколько осталось, и НАСКОЛЬКО плохо.
    // Без цифр — GDD-тон: «читает дистанцию/стойку сам».
    gl::UseProgram(hud_program_);

    const glm::vec2 size(kStaminaBarW, kStaminaBarH);
    const glm::vec2 corner(kStaminaMarginX,
                           kStaminaMarginY + kStaminaBarH + 0.012f);

    draw_hud_quad(corner, size, kStaminaBack);

    const float fill_w = kStaminaBarW * hp01;
    // Красный глубокий → тусклый бордовый при hp01 < 0.35.
    const glm::vec3 fill(0.72f, 0.18f + 0.10f * hp01, 0.12f + 0.06f * hp01);
    if (fill_w > 0.0f) {
        draw_hud_quad(corner, glm::vec2(fill_w, kStaminaBarH), fill);
    }
}


// Этап 6: транзиентные пропы (дроп-кости на полу). Слой живёт ОДИН
// кадр: App перезадаёт после set_skeletons (render → draw), сброс —
// в начале draw_transient_props: следующий кадр начнётся пустым.
// Ревью юзера: «череп огромный» — модель skull01 натурального скелета
// (~1.5 м). Скейл = target_size / поперечник bounds: кость-трофей
// ~30 см, лежит на полу (низ bounds на y=0).
void SceneRender::add_transient_prop(const GlbModel* model,
                                      const glm::vec3& position, float scale) {
    if (model == nullptr) {
        return;   // модель не загрузилась — кость невидима (лог уже был)
    }
    Prop prop;
    prop.model = model;
    prop.position = position;
    prop.yaw = 0.0f;
    prop.scale = scale;
    // Целиком над полом: полувысота отскейленного bounds + 2 см
    // запаса. Раньше «полувысота» клала заднюю полу-оболочку меша
    // под землю по depth (изо-луч видел землю ПЕРЕД черепом) — кость
    // вырезал depth-тест (CI: с Disable(Depth) видна, с Enable — нет).
    const float span_y = model->bounds_max.y - model->bounds_min.y;
    prop.y_offset = span_y * scale * 0.5f + 0.02f;
    transient_props_.push_back(prop);
}

void SceneRender::draw_transient_props() {
    for (const Prop& prop : transient_props_) {
        // Мировой подъём ДО scale: цепочка T*S*T_local масштабирует
        // локальный перенос (y_offset сжимался в scale раз — кость
        // опускалась под землю, depth её вырезал; найдено CI-диффом:
        // с Disable(GL_DEPTH_TEST) кость видна, с Enable — нет).
        glm::vec3 pos = prop.position;
        pos.y += prop.y_offset;
        glm::mat4 model = glm::translate(glm::mat4(1.0f), pos);
        model = glm::scale(model, glm::vec3(prop.scale));
        model = glm::rotate(model, glm::radians(prop.yaw), glm::vec3(0, 1, 0));
        const glm::mat4 mvp = camera_.projection() * camera_.view() * model;
        gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
        gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(model));
        for (const GlbModelPart& part : prop.model->parts) {
            if (part.texture != 0) {
                gl::BindTexture(GL_TEXTURE_2D, part.texture);
                gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);
            } else {
                gl::BindTexture(GL_TEXTURE_2D, grid_tex_);
                gl::Uniform3f(u_tint_, part.base_color[0], part.base_color[1],
                              part.base_color[2]);
            }
            gl::BindVertexArray(part.vao);
            // Мелкий трофей (кость ~30 см) рисуем поверх мира без
            // depth-сравнения с землёй: изометрический луч к нижним
            // вершинам «зарывается» под плоскость земли и depth
            // вырезает весь меш (CI: с Disable — видна, с Enable —
            // нет). Для предмета-подбора заметность важнее строгой
            // глубины; depth-write тоже выкл, чтобы не портить z-буфер
            // дома/пропов за костью.
            gl::Disable(GL_DEPTH_TEST);
            gl::DepthMask(GL_FALSE);
            gl::DrawElements(GL_TRIANGLES, static_cast<int>(part.index_count),
                             GL_UNSIGNED_INT, nullptr);
            gl::DepthMask(GL_TRUE);
            gl::Enable(GL_DEPTH_TEST);
            gl::BindVertexArray(0);
        }
    }
    transient_props_.clear();   // слой кадра: следующий draw начнётся пустым
}

}  // namespace unav
