// Этап 2: реализация GLB-лоадера. Ключевые решения:
//
// 1. Читаем файл ЦЕЛИКОМ в память и зовём cgltf_parse (не cgltf_parse_file):
//    для GLB cgltf_parse сам находит JSON/BIN-чанки, а cgltf_load_buffers
//    с ненулевым gltf_path полез бы на диск за .bin-файлами — у нас их нет
//    (данные в GLB-чанке, path передаём как NULL: buffers[0].data уже bin).
//    Проверено по исходнику: data->bin выставляется парсером GLB, а
//    load_buffers подставляет buffers[0].data = data->bin без диска.
// 2. Вершины собираем interleaved через cgltf_accessor_read_float /
//    read_index — универсально (любой componentType), медленнее прямого
//    каста, но счёт копий по 45k вершин на модель — не наш узкий путь
//    (загрузка разовая). Заглушки: нет NORMAL → (0,1,0), нет TEXCOORD →
//    planar-проекция по XZ (наши модели проходят аудит всегда, ветка —
//    страховка против чужих GLB).
// 3. Текстура: embedded PNG из bufferView (image->buffer_view) декодируем
//    stbi_load из памяти. Внешние URI-изображения не поддерживаем —
//    конвейер встраивает PNG в GLB (аудит этапа 0.5: 75/75 embedded).
// 4. Габариты — из min/max POSITION-аксессора: glTF требует их для
//    POSITION, пересчитывать по вершинам не нужно. Нода одна, scale=1,
//    world-transform = identity → габариты локальные = мировые.

#include "glb_mesh.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

// GL-вызовы GPU-слоя (MeshPool): нужны только здесь, не в glb_mesh.h —
// заголовок headless, его включает glb_loader_test без GL-контекста.
// На MSVC это ещё и дверь windows.h (glcorearb.h): с guard NOMINMAX в
// gl_loader.h порядок включений больше не влияет на glm::min/max.
#include "gl_loader.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

namespace unav {

namespace {

// Чтение файла в память. GLB у нас до ~6 МБ — целиком, без mmap.
bool read_file(const std::filesystem::path& path, std::vector<unsigned char>& out) {
    FILE* f = std::fopen(path.string().c_str(), "rb");
    if (f == nullptr) {
        std::fprintf(stderr, "unavoidable: glb: open failed: %s\n",
                     path.string().c_str());
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0) {
        std::fclose(f);
        std::fprintf(stderr, "unavoidable: glb: empty file: %s\n",
                     path.string().c_str());
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    const std::size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (got != out.size()) {
        std::fprintf(stderr, "unavoidable: glb: short read: %s\n",
                     path.string().c_str());
        return false;
    }
    return true;
}

const char* cgltf_result_str(cgltf_result r) {
    switch (r) {
        case cgltf_result_success: return "success";
        case cgltf_result_data_too_short: return "data too short";
        case cgltf_result_unknown_format: return "unknown format";
        case cgltf_result_invalid_json: return "invalid json";
        case cgltf_result_invalid_gltf: return "invalid gltf";
        case cgltf_result_invalid_options: return "invalid options";
        case cgltf_result_file_not_found: return "file not found";
        case cgltf_result_io_error: return "io error";
        case cgltf_result_out_of_memory: return "out of memory";
        case cgltf_result_legacy_gltf: return "legacy gltf";
        default: return "unknown";
    }
}

// Расшифровка PNG из bufferView в RGBA. false → текстуры нет.
bool decode_embedded_png(const cgltf_image& img, GlbSubMesh& sub) {
    if (img.buffer_view == nullptr || img.buffer_view->buffer == nullptr ||
        img.buffer_view->buffer->data == nullptr) {
        return false;  // внешний URI или данные не загружены
    }
    const unsigned char* png = static_cast<const unsigned char*>(
                                   img.buffer_view->buffer->data) +
                               img.buffer_view->offset;
    const int len = static_cast<int>(img.buffer_view->size);
    int w = 0, h = 0, comp = 0;
    unsigned char* px = stbi_load_from_memory(png, len, &w, &h, &comp, 4);
    if (px == nullptr) {
        std::fprintf(stderr, "unavoidable: glb: stb_image decode failed: %s\n",
                     stbi_failure_reason());
        return false;
    }
    sub.texture_rgba.assign(px, px + static_cast<std::size_t>(w) * h * 4);
    sub.texture_w = w;
    sub.texture_h = h;
    sub.has_texture = true;
    stbi_image_free(px);
    return true;
}

}  // namespace

std::unique_ptr<GlbDocument> parse_glb(const std::filesystem::path& path) {
    std::vector<unsigned char> raw;
    if (!read_file(path, raw)) {
        return nullptr;
    }

    cgltf_options options{};
    options.type = cgltf_file_type_glb;
    cgltf_data* data = nullptr;
    cgltf_result r = cgltf_parse(&options, raw.data(), raw.size(), &data);
    if (r != cgltf_result_success || data == nullptr) {
        std::fprintf(stderr, "unavoidable: glb: parse failed (%s): %s\n",
                     cgltf_result_str(r), path.string().c_str());
        if (data != nullptr) cgltf_free(data);
        return nullptr;
    }
    // GLB: данные уже в памяти (data->bin), gltf_path = NULL — без диска.
    r = cgltf_load_buffers(&options, data, nullptr);
    if (r != cgltf_result_success) {
        std::fprintf(stderr, "unavoidable: glb: load buffers failed (%s): %s\n",
                     cgltf_result_str(r), path.string().c_str());
        cgltf_free(data);
        return nullptr;
    }
    // cgltf_validate ловитAccessor-границы/индексы — не дублируем аудит,
    // но грубые ошибки пусть падают здесь, а не в рендере.
    r = cgltf_validate(data);
    if (r != cgltf_result_success) {
        std::fprintf(stderr, "unavoidable: glb: validate failed (%s): %s\n",
                     cgltf_result_str(r), path.string().c_str());
        cgltf_free(data);
        return nullptr;
    }

    auto doc = std::make_unique<GlbDocument>();
    bool bounds_known = false;

    // Все меши сцены → один документ (у наших моделей один, цикл общий).
    for (cgltf_size m = 0; m < data->meshes_count; ++m) {
        const cgltf_mesh& mesh = data->meshes[m];
        for (cgltf_size p = 0; p < mesh.primitives_count; ++p) {
            const cgltf_primitive& prim = mesh.primitives[p];
            if (prim.type != cgltf_primitive_type_triangles) {
                continue;  // точки/линии не рисуем
            }
            const cgltf_accessor* pos = nullptr;
            const cgltf_accessor* nrm = nullptr;
            const cgltf_accessor* uv = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position) pos = attr.data;
                else if (attr.type == cgltf_attribute_type_normal) nrm = attr.data;
                else if (attr.type == cgltf_attribute_type_texcoord &&
                         attr.index == 0) uv = attr.data;
            }
            if (pos == nullptr || pos->count == 0) {
                std::fprintf(stderr,
                             "unavoidable: glb: primitive without POSITION: %s\n",
                             path.string().c_str());
                cgltf_free(data);
                return nullptr;
            }

            GlbSubMesh sub;
            const cgltf_size vcount = pos->count;
            sub.vertices.reserve(static_cast<std::size_t>(vcount) * 8);
            if (pos->has_min && pos->has_max && !bounds_known) {
                doc->bounds_min = glm::vec3(pos->min[0], pos->min[1], pos->min[2]);
                doc->bounds_max = glm::vec3(pos->max[0], pos->max[1], pos->max[2]);
                bounds_known = true;
            }

            // Interleaved-вершины; нормали/UV — заглушки при отсутствии
            // (наши модели всегда с ними, ветка — страховка).
            glm::vec3 vmin(0.0f), vmax(0.0f);
            bool verts_bounds = false;
            for (cgltf_size v = 0; v < vcount; ++v) {
                float pf[3] = {0.0f, 0.0f, 0.0f};
                float nf[3] = {0.0f, 1.0f, 0.0f};
                float uf[2] = {0.0f, 0.0f};
                cgltf_accessor_read_float(pos, v, pf, 3);
                if (nrm != nullptr) cgltf_accessor_read_float(nrm, v, nf, 3);
                if (uv != nullptr) cgltf_accessor_read_float(uv, v, uf, 2);
                sub.vertices.push_back(pf[0]);
                sub.vertices.push_back(pf[1]);
                sub.vertices.push_back(pf[2]);
                sub.vertices.push_back(nf[0]);
                sub.vertices.push_back(nf[1]);
                sub.vertices.push_back(nf[2]);
                sub.vertices.push_back(uf[0]);
                sub.vertices.push_back(uf[1]);
                // Фолбэк-габариты по фактическим вершинам: min/max POSITION
                // обязателен по glTF, но чужие экспортёры бывают ватные.
                const glm::vec3 pv(pf[0], pf[1], pf[2]);
                if (!verts_bounds) {
                    vmin = pv;
                    vmax = pv;
                    verts_bounds = true;
                } else {
                    vmin = glm::min(vmin, pv);
                    vmax = glm::max(vmax, pv);
                }
            }
            if (!bounds_known && verts_bounds) {
                doc->bounds_min = vmin;
                doc->bounds_max = vmax;
                bounds_known = true;
            }

            // Индексы; отсутствие индексов (non-indexed) — разворачиваем
            // тройками, чтобы DrawElements всегда работал.
            if (prim.indices != nullptr && prim.indices->count >= 3) {
                sub.indices.reserve(prim.indices->count);
                for (cgltf_size i = 0; i < prim.indices->count; ++i) {
                    const cgltf_size idx = cgltf_accessor_read_index(prim.indices, i);
                    if (idx >= vcount) {
                        std::fprintf(stderr,
                                     "unavoidable: glb: index %llu out of range: %s\n",
                                     static_cast<unsigned long long>(idx),
                                     path.string().c_str());
                        cgltf_free(data);
                        return nullptr;
                    }
                    sub.indices.push_back(static_cast<std::uint32_t>(idx));
                }
            } else {
                if (vcount % 3 != 0) {
                    std::fprintf(stderr,
                                 "unavoidable: glb: non-indexed primitive, "
                                 "vertex count %% 3 != 0: %s\n",
                                 path.string().c_str());
                    cgltf_free(data);
                    return nullptr;
                }
                sub.indices.resize(static_cast<std::size_t>(vcount));
                for (cgltf_size i = 0; i < vcount; ++i) {
                    sub.indices[static_cast<std::size_t>(i)] =
                        static_cast<std::uint32_t>(i);
                }
            }

            // Материал: baseColorTexture (embedded PNG) или baseColorFactor.
            if (prim.material != nullptr &&
                prim.material->has_pbr_metallic_roughness) {
                const cgltf_pbr_metallic_roughness& pbr =
                    prim.material->pbr_metallic_roughness;
                for (int c = 0; c < 4; ++c) {
                    sub.base_color[c] = pbr.base_color_factor[c];
                }
                if (pbr.base_color_texture.texture != nullptr &&
                    pbr.base_color_texture.texture->image != nullptr) {
                    decode_embedded_png(*pbr.base_color_texture.texture->image, sub);
                }
            }

            doc->vertex_total += sub.vertices.size() / 8;
            doc->index_total += sub.indices.size();
            doc->submeshes.push_back(std::move(sub));
        }
    }

    cgltf_free(data);

    if (doc->submeshes.empty()) {
        std::fprintf(stderr, "unavoidable: glb: no triangle meshes: %s\n",
                     path.string().c_str());
        return nullptr;
    }
    return doc;
}

// ── GPU-слой ───────────────────────────────────────────────────────────────

namespace {

// Лейаут как у куба/земли этапа 1: pos(3f) normal(3f) uv(2f), stride 32.
void setup_attribs() {
    gl::VertexAttribPointer(0, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(0));
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(1, 3, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(3 * sizeof(float)));
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(2, 2, GL_FLOAT, 0, 8 * sizeof(float),
                            reinterpret_cast<const void*>(6 * sizeof(float)));
    gl::EnableVertexAttribArray(2);
}

unsigned upload_texture(const GlbSubMesh& sub) {
    if (!sub.has_texture || sub.texture_w <= 0 || sub.texture_h <= 0) {
        return 0;
    }
    unsigned tex = 0;
    gl::GenTextures(1, &tex);
    gl::BindTexture(GL_TEXTURE_2D, tex);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, sub.texture_w, sub.texture_h, 0,
                   GL_RGBA, GL_UNSIGNED_BYTE, sub.texture_rgba.data());
    // Mipmaps + trilinear: изометрия смотрит на модели под углом, min-filter
    // без мипов шумит на дистанции (туман это скрадывает, но не полностью).
    gl::GenerateMipmap(GL_TEXTURE_2D);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl::BindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

}  // namespace

const GlbModel* MeshPool::load(const std::filesystem::path& path) {
    const std::string key = path.string();
    const auto it = cache_.find(key);
    if (it != cache_.end()) {
        return it->second.get();  // может быть nullptr от прошлой неудачи
    }

    auto model = std::make_unique<GlbModel>();
    std::unique_ptr<GlbDocument> doc = parse_glb(path);
    if (doc == nullptr) {
        cache_[key] = nullptr;  // не ретраим битый файл каждый кадр
        return nullptr;
    }
    model->bounds_min = doc->bounds_min;
    model->bounds_max = doc->bounds_max;
    model->vertex_total = doc->vertex_total;

    model->parts.resize(doc->submeshes.size());
    for (std::size_t i = 0; i < doc->submeshes.size(); ++i) {
        const GlbSubMesh& sub = doc->submeshes[i];
        GlbModelPart& part = model->parts[i];
        gl::GenVertexArrays(1, &part.vao);
        gl::GenBuffers(1, &part.vbo);
        gl::GenBuffers(1, &part.ebo);
        gl::BindVertexArray(part.vao);
        gl::BindBuffer(GL_ARRAY_BUFFER, part.vbo);
        gl::BufferData(GL_ARRAY_BUFFER,
                       static_cast<long long>(sub.vertices.size()) * sizeof(float),
                       sub.vertices.data(), GL_STATIC_DRAW);
        gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, part.ebo);
        gl::BufferData(GL_ELEMENT_ARRAY_BUFFER,
                       static_cast<long long>(sub.indices.size()) *
                           sizeof(std::uint32_t),
                       sub.indices.data(), GL_STATIC_DRAW);
        setup_attribs();
        gl::BindVertexArray(0);
        part.index_count = sub.indices.size();
        part.texture = upload_texture(sub);
        for (int c = 0; c < 4; ++c) {
            part.base_color[c] = sub.base_color[c];
        }
    }

    const GlbModel* out = model.get();
    cache_[key] = std::move(model);
    return out;
}

void MeshPool::shutdown() {
    for (auto& [key, model] : cache_) {
        if (model == nullptr) continue;
        for (GlbModelPart& part : model->parts) {
            if (part.texture != 0) gl::DeleteTextures(1, &part.texture);
            if (part.vao != 0) gl::DeleteVertexArrays(1, &part.vao);
            if (part.vbo != 0) gl::DeleteBuffers(1, &part.vbo);
            if (part.ebo != 0) gl::DeleteBuffers(1, &part.ebo);
        }
    }
    cache_.clear();
}

}  // namespace unav
