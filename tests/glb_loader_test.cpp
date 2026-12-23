// Этап 2→3.1, тест GLB-лоадера: parse_glb на фикстурах — окно и GL не нужны
// (GPU-часть MeshPool не тестируем: без контекста glGen* нельзя, она и
// есть тонкая обёртка над BufferData, ошибки которой видит скриншот-чек).
// Критерии PASS:
//   1) валидная фикстура: 1 submesh, 3 вершины, 3 индекса, PNG 1×1
//      декодирован; нода несёт Blender-ротацию +90°X (как все реальные
//      ассеты конвейера) — вершины/нормали в world-space ПОСЛЕ трансформа:
//      (x,y,z)→(x,−z,y), нормаль (0,0,1)→(0,−1,0); габариты считаются
//      по фактическим вершинам (min/max аксессора — в локальном Z-up);
//   2) интерливинг: vertices.size() == 8 * 3 (pos3+normal3+uv2);
//   3) битая фикстура (bufferView нормалей длиннее данных) — nullptr;
//   4) файл-мусор (не GLB) — nullptr;
//   5) несуществующий путь — nullptr.
// Реальный ассет (модель Godot-наследия) НЕ проверяем здесь: в git его нет,
// тест обязан проходить на чистом клоне; масштабы реальных моделей сверяет
// скриншот-верификация этапа.

#include <cmath>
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
            // Нода фикстуры: rotation +90°X (Blender Y-up-конверсия, как
            // во всех 75 реальных ассетах). Лоадер обязан применить её:
            // позиция (x,y,z) → (x, −z, y); треугольник (0,0,0),(1,0,0),
            // (0.5,0.87,0) превращается в (0,0,0),(1,0,0),(0.5,0,0.87) —
            // «лежащий» XY-треугольник встаёт вертикально.
            bool verts_ok = true;
            const float expect[3][3] = {
                {0.0f, 0.0f, 0.0f},
                {1.0f, 0.0f, 0.0f},
                {0.5f, 0.0f, 0.87f},
            };
            for (int v = 0; v < 3; ++v) {
                for (int c = 0; c < 3; ++c) {
                    const float got =
                        sub.vertices[static_cast<std::size_t>(v) * 8 + c];
                    if (std::abs(got - expect[v][c]) > 1e-4f) {
                        verts_ok = false;
                    }
                }
            }
            check(verts_ok, "vertices transformed by node rotation (+90°X)");
            // Нормаль (0,0,1) → (0,−1,0) после той же ротации. Допуск 1e-4:
            // умножение на матрицу даёт ε-погрешность (−1.0000001 и
            // −5e-8 в компонентах) — строгое == ловило бы её как ошибку.
            bool normals_ok = true;
            for (int v = 0; v < 3; ++v) {
                normals_ok = normals_ok &&
                    std::abs(sub.vertices[static_cast<std::size_t>(v) * 8 + 3]) < 1e-4f &&
                    std::abs(sub.vertices[static_cast<std::size_t>(v) * 8 + 4] + 1.0f) < 1e-4f &&
                    std::abs(sub.vertices[static_cast<std::size_t>(v) * 8 + 5]) < 1e-4f;
            }
            check(normals_ok, "normals rotated: (0,0,1) -> (0,-1,0)");
            check(doc->vertex_total == 3 && doc->index_total == 3, "totals");
            // Габариты — по вершинам ПОСЛЕ трансформа (аксессорные min/max
            // лежат в локальном Z-up и больше не годятся). Тот же допуск.
            check(std::abs(doc->bounds_min.x) < 1e-4f &&
                  std::abs(doc->bounds_min.y) < 1e-4f &&
                  std::abs(doc->bounds_min.z) < 1e-4f &&
                  doc->bounds_max.x > 0.99f && doc->bounds_max.x < 1.01f &&
                  std::abs(doc->bounds_max.y) < 1e-4f &&
                  doc->bounds_max.z > 0.86f && doc->bounds_max.z < 0.88f,
                  "bounds from transformed vertices (Y-flat, Z-up extent)");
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
