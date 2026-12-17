// Этап 1: реализация сценического рендера. Ключевые решения:
//
// 1. Один VBO на куб: 24 вершины (4 на грань, свои нормали/UV), 36 индексов.
//    Земля — второй VBO с 4 вершинами, но тем же шейдером и атрибут-лейаутом.
// 2. MVP в шейдер передаём тремя отдельными матрицами (u_mvp, u_model):
//    нормали для света считаем в world-space через u_model — на этапе 0-куба
//    хватило бы и одной матрицы, но свет требует модельную отдельно.
// 3. Туман — экспоненциальный (fog = 1 - exp(-d * density)): темнее к краям,
//    дёшево, без рукавов по высоте. Цвет тумана = цвет фона: сетка тает в
//    «выжженный лес», без резкой кромки видимой зоны.
// 4. Сетка-текстура — процедурная, LINEAR + REPEAT: каждая клетка 1×1 м
//    (план этапа 1: отладочная текстура соответствует масштабу Box3D).

#include "scene_render.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace unav {

namespace {

// GL_* литералы: glcorearb.h включён через gl_loader.h, значения совпадают.

// Направление света: низкое «усталое» солнце из-за кадра — тёмный тон игры.
// Нормализуется в шейдере.
constexpr glm::vec3 kLightDir = glm::vec3(0.35f, 0.75f, 0.55f);
constexpr glm::vec3 kLightColor = glm::vec3(0.95f, 0.88f, 0.78f);
// Туман = фон «выжженного леса» (как kBgColor в app.cpp).
constexpr glm::vec3 kFogColor = glm::vec3(0.07f, 0.06f, 0.05f);
// Плотность тумана — по ГОРИЗОНТАЛЬНОЙ дистанции от центра взгляда (не от
// глаза!): орто-глаз в 50 м от цели, дистанция от глаза топит весь кадр
// в 75% тумана (поймано на скриншоте: куб «пропал»). По центру взгляда:
// экранная кромка ~12 м → 26%, угол ~30 м → 53% — края тают, центр чист.
constexpr float kFogDensity = 0.025f;

const char* kVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;

uniform mat4 u_mvp;     // model * view * projection (порядок glm, столбцы)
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
uniform vec3 u_tint = vec3(1.0);  // покраска albedo (куб ≠ земля)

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

    // Экспоненциальный туман по ГОРИЗОНТАЛЬНОЙ дистанции от центра взгляда:
    // ортокамера «сидит» в 50 м от цели — дистанция от глаза затуманивала
    // бы весь кадр равномерно. Центр кадра чистый, поляна тает по краям.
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

// Земля: одиночный квад 60×60 м с UV [0..60] — каждая клетка сетки = 1 м.
// Y = -0.001, чтобы не драться с кубом за одну плоскость (z-fighting).
const float kGroundVerts[] = {
    -30.0f, -0.001f,  30.0f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f,
     30.0f, -0.001f,  30.0f,  0.0f, 1.0f, 0.0f, 60.0f, 0.0f,
     30.0f, -0.001f, -30.0f,  0.0f, 1.0f, 0.0f, 60.0f, 60.0f,
    -30.0f, -0.001f, -30.0f,  0.0f, 1.0f, 0.0f,  0.0f, 60.0f,
};

const unsigned kGroundIndices[] = {0, 1, 2, 0, 2, 3};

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

bool SceneRender::init(float aspect, const std::filesystem::path& assets_root) {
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
    gl::VertexAttribPointer(0, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(0));
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(1, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(3 * sizeof(float)));
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(2, 2, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(6 * sizeof(float)));
    gl::EnableVertexAttribArray(2);

    // Земля — тот же VAO не годится (другой VBO): отдельные буферы.
    gl::GenVertexArrays(1, &ground_vao_);
    gl::GenBuffers(1, &ground_vbo_);
    gl::GenBuffers(1, &ground_ebo_);
    gl::BindVertexArray(ground_vao_);
    gl::BindBuffer(GL_ARRAY_BUFFER, ground_vbo_);
    gl::BufferData(GL_ARRAY_BUFFER, sizeof(kGroundVerts), kGroundVerts, GL_STATIC_DRAW);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ground_ebo_);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kGroundIndices), kGroundIndices,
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

    // Индексный буфер куба привязан к его VAO — отдельный EBO.
    gl::BindVertexArray(vao_);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kBoxIndices), kBoxIndices,
                   GL_STATIC_DRAW);
    gl::BindVertexArray(0);

    grid_tex_ = make_grid_texture();

    // Этап 2: реальные GLB-пропы на сетке. Ассетов нет — остаёмся на кубе.
    load_demo_props(assets_root);

    // Depth-тест обязателен: куб и земля, три грани-куба сцены.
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

// ── Этап 2: демо-пропы из GLB ──────────────────────────────────────────────

// Расстановка контрольной точки этапа 2: 5 пропов вокруг спавна игрока,
// в радиусе видимости камеры (полуширина 12 м), не на дороге игрока.
// Кит зданий (7 GLB) ещё не передан — дома из модулей останутся на этап 3,
// здесь проверяем лоадер на том, что уже на диске.
bool SceneRender::load_demo_props(const std::filesystem::path& assets_root) {
    struct PropDef {
        const char* file;
        glm::vec3 pos;
        float yaw;
    };
    const PropDef defs[] = {
        {"boulder01", {-5.0f, 0.0f, -4.0f}, 25.0f},
        {"altar01", {4.5f, 0.0f, -5.5f}, -40.0f},
        {"coffin01", {-6.5f, 0.0f, 3.5f}, 10.0f},
        {"memorial01", {6.0f, 0.0f, 4.0f}, 200.0f},
        {"animal_skull01", {-1.0f, 0.0f, 6.5f}, 65.0f},
    };

    std::size_t loaded = 0;
    for (const PropDef& def : defs) {
        const std::filesystem::path glb = assets_root / "models" /
                                           (std::string(def.file) + ".glb");
        const GlbModel* model = mesh_pool_.load(glb);
        if (model == nullptr) {
            continue;  // ассеты не переданы/битые — сцена деградирует до куба
        }
        Prop prop;
        prop.model = model;
        prop.position = def.pos;
        prop.yaw = def.yaw;
        // Модели конвейера origin-центрированы (min_y ≈ −H/2): ставим на пол.
        prop.y_offset = -model->bounds_min.y;
        props_.push_back(prop);
        ++loaded;
        std::printf("unavoidable: prop %s: %zu verts, bounds %.1f×%.1f×%.1f м\n",
                    def.file, model->vertex_total,
                    model->bounds_max.x - model->bounds_min.x,
                    model->bounds_max.y - model->bounds_min.y,
                    model->bounds_max.z - model->bounds_min.z);
    }
    std::printf("unavoidable: %zu/%zu demo props loaded\n", loaded,
                sizeof(defs) / sizeof(defs[0]));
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

void SceneRender::draw_ground() {
    gl::BindVertexArray(ground_vao_);
    gl::DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
}

void SceneRender::draw(const glm::mat4& model_matrix) {
    // Фон = цвет тумана: сцена растворяется в «выжженный лес» бесшовно.
    gl::ClearColor(kFogColor.x, kFogColor.y, kFogColor.z, 1.0f);
    gl::Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    gl::UseProgram(program_);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::BindTexture(GL_TEXTURE_2D, grid_tex_);

    gl::Uniform3f(u_camera_pos_, camera_.eye().x, camera_.eye().y, camera_.eye().z);
    // Центр тумана — куда смотрит камера (горизонтальная дистанция от него).
    const glm::vec3& tgt = camera_.target();
    gl::Uniform3f(u_fog_center_, tgt.x, tgt.y, tgt.z);

    // Земля: identity-модель. GLM столбцовый: MVP = proj * view * model.
    // (Обратный порядок — proj применяется к сырой позиции первой — клипает
    // всю сцену; поймано на первом же кубе, как план и предсказывал.)
    const glm::mat4 identity(1.0f);
    const glm::mat4 vp_mvp = camera_.projection() * camera_.view() * identity;
    gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(vp_mvp));
    gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(identity));
    draw_ground();

    // Куб по модельной матрице: MVP-порядок (model * view * proj) проверяется
    // на подвижном объекте. Позицию передаёт App из физики (b3Body_GetPosition).
    draw_box(model_matrix);

    // Этап 2: реальные пропы поверх земли (куб — «герой», рисуем после).
    draw_props();

    gl::BindTexture(GL_TEXTURE_2D, 0);
    gl::UseProgram(0);
}

void SceneRender::draw_box(const glm::mat4& model) {
    // GLM столбцовый: MVP = proj * view * model (контрольная точка этапа 1).
    const glm::mat4 mvp = camera_.projection() * camera_.view() * model;
    gl::UniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(mvp));
    gl::UniformMatrix4fv(u_model_, 1, GL_FALSE, glm::value_ptr(model));
    // Куб «герой» тонируем: ржаво-каменный, отличим от земли даже без
    // контраста нормалей (поймано приёмкой: одинаковый shade с землёй).
    gl::Uniform3f(u_tint_, 1.6f, 0.9f, 0.6f);
    gl::BindVertexArray(vao_);
    gl::DrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
    gl::BindVertexArray(0);
    gl::Uniform3f(u_tint_, 1.0f, 1.0f, 1.0f);   // сброс для следующей геометрии
}

}  // namespace unav
