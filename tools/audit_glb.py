#!/usr/bin/env python3
"""Аудитор GLB-ассетов для unavoidable (этапы 1–2: приёмка ассетов Godot-эры).

Проверяет каждый assets/models/*.glb:
  * магия 'glTF' + версия 2.0 + корректные размеры чанков;
  * JSON-чанк парсится, BIN-чанк (если есть) не меньше заявленного;
  * у каждого mesh есть primitives с корректной цепочкой
    bufferView -> accessor -> buffer (проверка границ);
  * индексы (если есть) имеют допустимый компонентный тип;
  * есть NORMAL (иначе_warning: этап 3 — свет, и крышу понесёт);
  * TEXCOORD_0 + material.pbrMetallicRoughness.baseColorTexture ->
    image с mimeType 'image/png' и bufferView (наши baked-текстуры);
  * эмиссивные пресеты (brazier/candle) — baked AO, НЕ emission-фактором:
    ML-конвейер запекал свет, светимости в узлах быть не должно.
  * scale в nodes: Godot-масштаб 1 юнит = 1 м у нас же Box3D в метрах —
    предупреждаем, если root-ноды имеют scale != 1 (двойной масштаб).

Никаких зависимостей: только stdlib. Выход: таблица + manifest.json update
(audit_ok / audit_note) + ненулевой код при провале.

Запуск: python3 tools/audit_glb.py [assets_dir]  (по умолчанию ./assets)
"""

from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

GLB_MAGIC = b"glTF"
CHUNK_JSON = b"JSON"
CHUNK_BIN = b"BIN\x00"

# Компонентные типы glTF (accessor.componentType) -> размер элемента, байт.
COMPONENT_SIZES = {5120: 1, 5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4}
# Типы атрибутов (accessor.type) -> число скаляров.
TYPE_COUNTS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}

# Пресеты, где допустимо ожидать запечённый свет (для NOTE, не для FAIL).
EMISSIVE_HINTS = ("brazier", "candle", "chime", "burner", "fire")

# Атрибуты вершин, которые рендер этапа 3 использует; POSITION обязателен.
KNOWN_ATTRIBUTES = ("POSITION", "NORMAL", "TANGENT", "TEXCOORD_0", "TEXCOORD_1",
                    "COLOR_0", "JOINTS_0", "WEIGHTS_0")


def fail(msgs: list[str], msg: str) -> None:
    msgs.append(msg)


def audit_glb(path: Path) -> tuple[bool, list[str], dict]:
    """Возвращает (ok, сообщения, извлечённые данные для manifest)."""
    msgs: list[str] = []
    info: dict = {}

    raw = path.read_bytes()
    if len(raw) < 12:
        return False, [f"файл меньше заголовка GLB: {len(raw)} Б"], info
    magic, version, length = struct.unpack_from("<4sII", raw, 0)
    if magic != GLB_MAGIC:
        return False, [f"магия не glTF: {magic!r}"], info
    if version != 2:
        return False, [f"версия glTF {version}, ожидается 2"], info
    if length != len(raw):
        return False, [f"размер в заголовке {length} != размеру файла {len(raw)}"], info

    # ── Чанки ───────────────────────────────────────────────────────────────
    chunks: list[tuple[bytes, bytes]] = []
    off = 12
    while off + 8 <= len(raw):
        clen, ctype = struct.unpack_from("<I4s", raw, off)
        off += 8
        if off + clen > len(raw):
            return False, [f"чанк {ctype!r} выходит за файл ({off}+{clen} > {len(raw)})"], info
        chunks.append((ctype, raw[off:off + clen]))
        off += (clen + 3) & ~3  # выравнивание 4 Б
    if not chunks or chunks[0][0] != CHUNK_JSON:
        return False, ["первый чанк не JSON"], info
    bin_chunk = b""
    if len(chunks) > 1:
        if chunks[1][0] != CHUNK_BIN:
            return False, [f"второй чанк {chunks[1][0]!r}, ожидается BIN"], info
        bin_chunk = chunks[1][1]

    try:
        doc = json.loads(chunks[0][1].decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as e:
        return False, [f"JSON-чанк не парсится: {e}"], info

    # Расширения: наш стек (cgltf без доп-опций, stb_image) не умеет Draco/KTX2.
    ext_req = doc.get("extensionsRequired", [])
    unsupported = [e for e in ext_req if e != "KHR_materials_unlit"]
    if unsupported:
        return False, [f"extensionsRequired не поддерживается нашим стеком: {unsupported} "
                       f"(нужен Draco-декодер/KTX2 — пересохранить без сжатия)"], info
    info["extensions_used"] = doc.get("extensionsUsed", [])

    buffers = doc.get("buffers", [])
    if len(buffers) > 1:
        fail(msgs, "больше одного buffer (внешние буферы не поддерживаем)")
    if buffers:
        if "uri" in buffers[0]:
            fail(msgs, "buffer.uri задан — ожидаем самодостаточный GLB с BIN-чанком")
        elif len(bin_chunk) < buffers[0].get("byteLength", 0):
            fail(msgs, "BIN-чанк меньше заявленного buffers[0].byteLength")

    # ── Meshes / accessors / bufferViews ────────────────────────────────────
    views = doc.get("bufferViews", [])
    accessors = doc.get("accessors", [])
    meshes = doc.get("meshes", [])
    materials = doc.get("materials", [])
    images = doc.get("images", [])
    textures = doc.get("textures", [])
    samplers = doc.get("samplers", [])

    if not meshes:
        return False, ["в GLB нет meshes (пустой граф)"], info

    info["meshes"] = len(meshes)
    prim_count = 0
    vert_total = 0
    has_normal = False
    has_uv = False

    # Каждый bufferView обязан лежать внутри buffer (glTF 2.0 §3.7.2).
    # Проверяется до accessors: сломанный view ломает все ссылающиеся accessor'ы.
    if buffers:
        buf_len = buffers[0].get("byteLength", 0)
        for vi, view in enumerate(views):
            vb_end = view.get("byteOffset", 0) + view.get("byteLength", 0)
            if vb_end > buf_len:
                fail(msgs, f"bufferView[{vi}]: конец {vb_end} за границей buffer ({buf_len})")

    def check_accessor(i: int, what: str) -> int:
        """Проверяет accessor->view->buffer на границы; возвращает число элементов."""
        acc = accessors[i]
        count = acc.get("count", 0)
        comp = acc.get("componentType")
        if comp not in COMPONENT_SIZES:
            fail(msgs, f"{what}: неизвестный componentType {comp}")
            return 0
        size = count * COMPONENT_SIZES[comp] * TYPE_COUNTS.get(acc.get("type", "SCALAR"), 1)
        vi = acc.get("bufferView")
        if vi is None:
            return count  # accessor без view (например, целиком в min/max) — ок для DLB
        view = views[vi]
        bv = view.get("buffer", 0)
        if bv != 0:
            fail(msgs, f"{what}: bufferView указывает на buffer {bv} != 0")
        base = view.get("byteOffset", 0)
        blen = view.get("byteLength", 0)
        acc_off = acc.get("byteOffset", 0)
        end = base + acc_off + size
        if blen and end > base + blen:
            fail(msgs, f"{what}: accessor выходит за bufferView ({end} > {base + blen})")
        if buffers and end > buffers[0].get("byteLength", 0):
            fail(msgs, f"{what}: accessor выходит за buffer")
        if what.startswith("indices") and comp in (5125,):
            fail(msgs, f"{what}: 32-битные индексы — cgltf съест, но GLenum UNSIGNED_INT норм для GL 3.3")
        return count

    for mi, mesh in enumerate(meshes):
        for pi, prim in enumerate(mesh.get("primitives", [])):
            prim_count += 1
            attrs = prim.get("attributes", {})
            for a in attrs:
                if a not in KNOWN_ATTRIBUTES:
                    msgs.append(f"mesh{mi}.prim{pi}: нестандартный атрибут {a} (ok, но рендер проигнорирует)")
            pos = attrs.get("POSITION")
            if pos is None:
                fail(msgs, f"mesh{mi}.prim{pi}: нет POSITION")
            else:
                vert_total += check_accessor(pos, f"mesh{mi}.prim{pi}.POSITION")
            if "NORMAL" in attrs:
                has_normal = True
            else:
                # Этап 7.7: лоадер сам считает сглаженные нормали (hero_body.glb
                # юзера от trimesh БЕЗ NORMAL) — провалом больше не считается,
                # но остаётся в отчёте: ассет идёт путём досчёта.
                msgs.append(f"NOTE mesh{mi}.prim{pi}: нет NORMAL — лоадер посчитает сглаженные (этап 7.7)")
            if "TEXCOORD_0" in attrs:
                has_uv = True
            if "indices" in prim:
                check_accessor(prim["indices"], f"mesh{mi}.prim{pi}.indices")
            mode = prim.get("mode", 4)
            if mode != 4:
                msgs.append(f"mesh{mi}.prim{pi}: mode={mode} (не TRIANGLES) — рендер-этап должен уметь lines/points")

    # ── Материалы/текстуры ──────────────────────────────────────────────────
    tex_ok = 0
    for mat in materials:
        pbr = mat.get("pbrMetallicRoughness", {})
        tex_idx = pbr.get("baseColorTexture", {}).get("index")
        if tex_idx is None:
            msgs.append(f"материал '{mat.get('name', '?')}': нет baseColorTexture — будет серым")
            continue
        if tex_idx >= len(textures):
            fail(msgs, f"материал '{mat.get('name', '?')}': texture index {tex_idx} вне диапазона")
            continue
        src = textures[tex_idx].get("source")
        if src is None or src >= len(images):
            fail(msgs, f"текстура {tex_idx}: нет source-изображения")
            continue
        img = images[src]
        if img.get("mimeType") != "image/png":
            fail(msgs, f"изображение '{img.get('name', src)}': mimeType {img.get('mimeType')}, ожидаем PNG (наши baked)")
        if "uri" in img:
            fail(msgs, f"изображение '{img.get('name', src)}': внешний uri — GLB должен быть самодостаточным")
        if "bufferView" not in img:
            fail(msgs, f"изображение '{img.get('name', src)}': нет bufferView (данные не в файле)")
        else:
            tex_ok += 1
        emis = mat.get("emissiveFactor")
        if emis and any(v > 0.0 for v in emis):
            hint = any(h in path.stem for h in EMISSIVE_HINTS)
            tag = "NOTE" if hint else "WARN"
            msgs.append(f"{tag} материал '{mat.get('name', '?')}': emissiveFactor={emis} "
                        f"{'(огненный пресет — свет запечён, ок)' if hint else '(неожиданная эмиссия — проверить)'}")

    if materials and tex_ok == 0:
        fail(msgs, "ни одного материала с baseColorTexture — рендер будет без текстур")

    # ── Сцена/ноды ──────────────────────────────────────────────────────────
    nodes = doc.get("nodes", [])
    info["nodes"] = len(nodes)
    info["skins"] = len(doc.get("skins", []))
    for node in nodes:
        if "scale" in node:
            s = node["scale"]
            if any(abs(v - 1.0) > 1e-6 for v in s):
                msgs.append(f"NOTE node '{node.get('name', '?')}': scale={s} — сверить метры Box3D при спавне (этап 3)")
        if node.get("camera") is not None:
            msgs.append(f"NOTE node '{node.get('name', '?')}': содержит камеру — игнорируем (камера своя, изо 45°)")

    info["primitives"] = prim_count
    info["vertices"] = vert_total
    info["has_normals"] = has_normal
    info["has_uvs"] = has_uv
    info["textures_embedded"] = tex_ok
    info["materials"] = len(materials)
    info["animations"] = len(doc.get("animations", []))

    # Hard fail — любое сообщение не-NOTE; предупреждения (без префикса NOTE)
    # считаются провалом приёмки: ассеты должны приходить чистыми.
    ok = all(m.startswith("NOTE") for m in msgs)
    return ok, msgs, info


def main() -> int:
    assets_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("assets")
    models_dir = assets_dir / "models"
    if not models_dir.is_dir():
        print(f"нет каталога {models_dir} — ассеты ещё не переданы", file=sys.stderr)
        return 2

    glbs = sorted(models_dir.glob("*.glb"))
    if not glbs:
        print(f"в {models_dir} нет .glb", file=sys.stderr)
        return 2

    manifest_path = assets_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.exists() else None

    failures = 0
    print(f"{'файл':34s} {'mesh':>5s} {'verts':>8s} {'tex':>4s} {'mat':>4s} статус")
    for path in glbs:
        ok, msgs, info = audit_glb(path)
        status = "OK" if ok else "FAIL"
        if not ok:
            failures += 1
        print(f"{path.name:34s} {info.get('meshes', 0):>5d} {info.get('vertices', 0):>8d} "
              f"{info.get('textures_embedded', 0):>4d} {info.get('materials', 0):>4d} {status}")
        for m in msgs:
            print(f"    - {m}")
        if manifest is not None:
            for entry in manifest.get("models", []):
                if entry["name"] == path.stem:
                    entry["audit_ok"] = ok
                    entry["audit_stats"] = info
                    break

    if manifest is not None:
        manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
                                 encoding="utf-8")
        print(f"manifest.json обновлён (audit_ok/audit_stats)")

    print(f"\nитог: {len(glbs) - failures}/{len(glbs)} OK")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
