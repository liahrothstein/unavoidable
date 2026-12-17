// Этап 2, тест GLB-лоадера: parse_glb на фикстурах — окно и GL не нужны
// (GPU-часть MeshPool не тестируем: без контекста glGen* нельзя, она и
// есть тонкая обёртка надBufferData, ошибки которой видит скриншот-чек).
// Критерии PASS:
//   1) валидная фикстура (треугольник): 1 submesh, 3 вершины, 3 индекса,
//      PNG 1×1 декодирован (has_texture, 1×1), нормаль (0,0,1) прочитана,
//      bounds из min/max POSITION совпадают с ожиданием;
//   2) интерливинг: vertices.size() == 8 * 3 (pos3+normal3+uv2);
//   3) битая фикстура (bufferView нормалей длиннее данных) — nullptr;
//   4) файл-мусор (не GLB) — nullptr;
//   5) несуществующий путь — nullptr.
// Реальный ассет (модель Godot-наследия) НЕ проверяем здесь: в git его нет,
// тест обязан проходить на чистом клоне; масштабы реальных моделей сверяет
// скриншот-верификация этапа.

#include <cstdio>
#include <filesystem>

#include "glb_mesh.h"

namespace {

namespace fs = std::filesystem;

int failures = 0;

void check(bool cond, const char* what) {
    if (cond) {
        std::printf("  ok: %s\n", what);
    } else {
        std::fprintf(stderr, "  FAIL: %s\n", what);
        ++failures;
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <repo_root>\n", argv[0]);
        return 2;
    }
    const fs::path root = fs::path(argv[1]);
    const fs::path fixtures = root / "tests" / "fixtures";

    // 1. Валидная фикстура.
    std::printf("[1] valid fixture: minimal_triangle.glb\n");
    {
        auto doc = unav::parse_glb(fixtures / "minimal_triangle.glb");
        check(doc != nullptr, "parse ok");
        if (doc != nullptr) {
            check(doc->submeshes.size() == 1, "1 submesh");
            const unav::GlbSubMesh& sub = doc->submeshes[0];
            check(sub.vertices.size() == 3 * 8, "interleaved 3 verts x 8 floats");
            check(sub.indices.size() == 3, "3 indices");
            check(sub.has_texture, "texture embedded+decoded");
            check(sub.texture_w == 1 && sub.texture_h == 1, "texture 1x1");
            // Нормаль +Z у всех трёх вершин (фикстура: XY-треугольник).
            bool normals_ok = true;
            for (int v = 0; v < 3; ++v) {
                normals_ok = normals_ok &&
                             sub.vertices[static_cast<std::size_t>(v) * 8 + 3] == 0.0f &&
                             sub.vertices[static_cast<std::size_t>(v) * 8 + 4] == 0.0f &&
                             sub.vertices[static_cast<std::size_t>(v) * 8 + 5] == 1.0f;
            }
            check(normals_ok, "normals (0,0,1) read at offset 3..5");
            check(doc->vertex_total == 3 && doc->index_total == 3, "totals");
            check(doc->bounds_min == glm::vec3(0.0f, 0.0f, 0.0f) &&
                  doc->bounds_max.x > 0.99f && doc->bounds_max.x < 1.01f &&
                  doc->bounds_max.y > 0.86f && doc->bounds_max.y < 0.88f,
                  "bounds from POSITION min/max");
        }
    }

    // 2. Битая фикстура: bufferView нормалей за границей buffer.
    std::printf("[2] broken fixture: bufferView out of bounds\n");
    {
        auto doc = unav::parse_glb(fixtures / "minimal_triangle_broken.glb");
        // cgltf_validate ловит view за границей buffer; read_float на
        // мусорных данных не зван — падение обязано быть nullptr.
        check(doc == nullptr, "broken rejected");
    }

    // 3. Файл-мусор: не GLB.
    std::printf("[3] garbage file\n");
    {
        const fs::path garbage = fixtures / "garbage_test.bin";
        FILE* f = std::fopen(garbage.string().c_str(), "wb");
        if (f != nullptr) {
            std::fputs("this is definitely not a glb file", f);
            std::fclose(f);
        }
        check(unav::parse_glb(garbage) == nullptr, "garbage rejected");
        std::error_code ec;
        fs::remove(garbage, ec);
    }

    // 4. Несуществующий путь.
    std::printf("[4] missing file\n");
    {
        check(unav::parse_glb(fixtures / "no_such_model.glb") == nullptr,
              "missing rejected");
    }

    if (failures > 0) {
        std::fprintf(stderr, "glb_loader_test: FAIL (%d)\n", failures);
        return 1;
    }
    std::printf("glb_loader_test: PASS\n");
    return 0;
}
