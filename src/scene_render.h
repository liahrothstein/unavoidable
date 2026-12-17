#pragma once
// Этап 1: сценический рендер. Lit-шейдер (MVP, направленный свет, туман),
// отладочная текстура-сетка 1×1 м, куб 1×1×1 м и земля 60×60 м — контрольная
// сценка «куб на сетке» под изометрической камерой (план, раздел 4.2).
//
// Наследует конвенцию этапа 0: шейдеры в исходнике (R"GLSL"), GL-функции —
// через gl_loader, никаких структур SDL в интерфейсе.

#include <cstddef>
#include <filesystem>
#include <vector>

#include <glm/glm.hpp>

#include "camera.h"
#include "gl_loader.h"
#include "glb_mesh.h"

namespace unav {

class SceneRender {
public:
    // aspect — отношение сторон окна; assets_root — каталог assets/ для
    // демо-пропов этапа 2 (может не существовать: сцена останется кубом).
    bool init(float aspect, const std::filesystem::path& assets_root);
    void shutdown();

    void resize(std::size_t width, std::size_t height);

    // Один кадр сценки: земля статична, куб — по модельной матрице от App
    // (позиция читается из физики: «рисуем красивое, симулируем дешёвый хулл»).
    void draw(const glm::mat4& model_matrix);

    Camera& camera() { return camera_; }

private:
    // Компиляция шейдера с логом; 0 при ошибке (как в DebugRender этапа 0).
    unsigned compile_shader(unsigned type, const char* src);

    // Отладочная сетка 1×1 м: RGBA 64×64, процедурно (без файлов на диске —
    // этап 1 ещё без ассет-пайплайна; stb_image подключим на этапе 2).
    unsigned make_grid_texture();

    // Демо-пропы этапа 2: реальный GLB на сетке (заглушки кубов — в прошлое).
    struct Prop {
        const GlbModel* model = nullptr;  // из MeshPool
        glm::vec3 position{0.0f};
        float yaw = 0.0f;                // поворот вокруг Y
        float y_offset = 0.0f;            // модели origin в центре → ставим на пол
    };
    bool load_demo_props(const std::filesystem::path& assets_root);
    void draw_props();

    // Куб по модельной матрице (MVP-порядок glm проверяется на живом объекте).
    void draw_box(const glm::mat4& model);
    void draw_ground();

    unsigned program_ = 0;
    unsigned vao_ = 0;
    unsigned vbo_ = 0;
    unsigned ebo_ = 0;
    unsigned ground_vao_ = 0;
    unsigned ground_vbo_ = 0;
    unsigned ground_ebo_ = 0;
    unsigned grid_tex_ = 0;

    MeshPool mesh_pool_;

    // Uniform-позиции (кэш после линковки).
    int u_mvp_ = -1;
    int u_model_ = -1;
    int u_light_dir_ = -1;
    int u_light_color_ = -1;
    int u_camera_pos_ = -1;
    int u_fog_center_ = -1;
    int u_tint_ = -1;
    int u_fog_color_ = -1;
    int u_fog_density_ = -1;

    std::size_t index_count_ = 0;

    std::vector<Prop> props_;

    Camera camera_;
};

}  // namespace unav
