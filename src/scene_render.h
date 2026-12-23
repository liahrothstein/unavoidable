#pragma once
// Этап 1→3: сценический рендер. Lit-шейдер (MVP, направленный свет, туман),
// процедурная текстура-сетка 1×1 м, земля по габариту зоны, герой-бокс,
// дома-этапа-3 (батч боксов стен/крыш с Diablo-скрытием) и пропы/лут
// из зоны через MeshPool.
//
// Наследует конвенцию этапа 0: шейдеры в исходнике (R"GLSL"), GL-функции —
// через gl_loader, никаких структур SDL в интерфейсе.

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "camera.h"
#include "gl_loader.h"
#include "glb_mesh.h"
#include "zone.h"

namespace unav {

class Zone;

class SceneRender {
public:
    // aspect — отношение сторон окна; assets_root — каталог ассетов;
    // zone — данные мира (габарит земли, пропы, дома). Зона обязана
    // существовать (этап 3: сцена без зоны не имеет смысла), параметр
    // оставлен указателем для будущих тестовых мини-зон.
    bool init(float aspect, const std::filesystem::path& assets_root,
              const Zone* zone);
    void shutdown();

    void resize(std::size_t width, std::size_t height);

    // Один кадр сцены: земля, дома (Diablo-скрытие), пропы/лут, герой.
    void draw(const glm::mat4& hero_matrix, const Zone* zone);

    Camera& camera() { return camera_; }

    // Пул мешей этапа 3: зона просит префабы по имени — App грузит их
    // через пул сцены (один кэш на процесс, GL-контекст уже создан).
    MeshPool& mesh_pool() { return mesh_pool_; }

private:
    // Компиляция шейдера с логом; 0 при ошибке (как в DebugRender этапа 0).
    unsigned compile_shader(unsigned type, const char* src);

    // Отладочная сетка 1×1 м: RGBA 64×64, процедурно (без файлов на диске).
    unsigned make_grid_texture();

    // Проп сцены: GLB + позиция (этап 3: из зоны, не хардкод).
    struct Prop {
        const GlbModel* model = nullptr;  // из MeshPool
        glm::vec3 position{0.0f};
        float yaw = 0.0f;                // поворот вокруг Y
        float y_offset = 0.0f;            // модели origin в центре → ставим на пол
    };
    bool load_zone_props(const Zone& zone, const std::filesystem::path& assets_root);
    void draw_props();
    void draw_zone_houses(const Zone& zone);
    void draw_wall_box(const ZoneWall& wall, const glm::vec3& wall_tint,
                        const glm::vec3& roof_tint);
    // Кит-модули домов (3.2.2): GLB-стены/углы/крыша из zone.kit_props
    // + стабы скрытых модулей (bld_wall_stub_plain/door). Меши кэшируются
    // в kit_models_ (prefab → GlbModel).
    void draw_house_kit(const ZoneHouse& house);
    void draw_kit_module(const GlbModel* model, const ZoneProp& p);
    const GlbModel* kit_model(const std::string& prefab);

    // Куб по модельной матрице с тинтом (герой/стены/крыши — один VAO).
    void draw_box_tinted(const glm::mat4& model, const glm::vec3& tint);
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
    std::filesystem::path assets_root_;   // для kit_model lazy-load
    std::unordered_map<std::string, const GlbModel*> kit_models_;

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

    std::vector<Prop> props_;

    Camera camera_;
};

}  // namespace unav
