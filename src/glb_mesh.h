#pragma once
// Этап 2: GLB-лоадер (cgltf) + пул мешей. Два слоя:
//
// 1. GlbDocument — разбор GLB в чистые данные (вершины interleaved
//    pos(3)+normal(3)+uv(2), индексы uint32, декодированная PNG-текстура).
//    Ни SDL, ни GL — парсить можно headless (тест glb_loader_test).
// 2. GlbModel/MeshPool — GPU-обёртка: VAO/VBO/EBO/текстура из документа
//    и кэш по имени файла. Атрибут-лейаут тот же, что у куба/земли
//    этапа 1 (stride 32 байта) — lit-шейдер SceneRender рисует без правок.
//
// Ассеты конвейера asset-forge: 1 нода с TRS-трансформом (Blender I/O
// печёт Y-up-конверсию: rotation +90°X — «лежащие» модели ревью этапа 3),
// 1 меш, 1 primitive, POSITION+NORMAL+TEXCOORD_0, embedded PNG,
// baseColorFactor = 1. parse_glb применяет трансформ ноды: на выходе
// всегда Y-up world-space вершины и габариты. Не падает, если чего-то
// нет: недостающие нормали СЧИТАЮТСЯ (сглаженные по треугольникам —
// этап 7.7, модель юзера hero_body приходит без NORMAL), UV —
// planar-заглушка по XZ.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

// СЛУЧАЙНО: gl_loader.h здесь был не нужен (GL-вызовы живут в glb_mesh.cpp).
// Плюс на MSVC это тащило windows.h (через vendored glcorearb.h) в
// headless-тест лоадера. GL-функции включаются в .cpp; слой парсинга
// остаётся чистым, как и заявлено в шапке.

namespace unav {

// Подмеш одного документа: один primitive glTF (у наших моделей он один,
// но цикл по примитивам общий — кит зданий этапа 3 может отличаться).
struct GlbSubMesh {
    // Interleaved: pos(3) normal(3) uv(2), 8 float на вершину.
    std::vector<float> vertices;
    std::vector<std::uint32_t> indices;
    // Albedo-текстура (embedded PNG), декодированная в RGBA. has_texture =
    // false → шейдерный u_tint по baseColorFactor (текстуры нет).
    std::vector<unsigned char> texture_rgba;
    int texture_w = 0;
    int texture_h = 0;
    bool has_texture = false;
    float base_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

// Результат разбора GLB. bounds — из min/max POSITION-аксессора
// (glTF требует их для POSITION; для наших нод scale=1 без transform
// они же являются мировыми габаритами — аудит этапа 0.5).
struct GlbDocument {
    std::vector<GlbSubMesh> submeshes;
    glm::vec3 bounds_min{0.0f};
    glm::vec3 bounds_max{0.0f};
    std::size_t vertex_total = 0;
    std::size_t index_total = 0;
};

// Парсинг. Ошибка → nullptr, сообщение в stderr (как принято по проекту).
std::unique_ptr<GlbDocument> parse_glb(const std::filesystem::path& path);

// GPU-часть одного документа: буферы + текстура, готовые к DrawElements.
struct GlbModelPart {
    unsigned vao = 0;
    unsigned vbo = 0;
    unsigned ebo = 0;
    unsigned texture = 0;   // 0 → без текстуры
    std::size_t index_count = 0;
    float base_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct GlbModel {
    std::vector<GlbModelPart> parts;
    glm::vec3 bounds_min{0.0f};
    glm::vec3 bounds_max{0.0f};
    std::size_t vertex_total = 0;
};

// Кэш загруженных моделей. Загружает один раз, отдаёт указатели,
// живущие до shutdown(). GL-контекст обязан существовать до load().
class MeshPool {
public:
    // nullptr: модель не найдена/не разобралась (сообщение в stderr).
    const GlbModel* load(const std::filesystem::path& path);

    // По имени префаба ("boulder01") в <assets_root>/models/<name>.glb —
    // путь кэшируется по полному пути, так что это тот же кэш (этап 3:
    // зона ссылается на префабы по имени). nullptr — не загрузился.
    const GlbModel* load_prefab(const std::filesystem::path& assets_root,
                                const std::string& name);

    void shutdown();

private:
    std::unordered_map<std::string, std::unique_ptr<GlbModel>> cache_;
};

}  // namespace unav
