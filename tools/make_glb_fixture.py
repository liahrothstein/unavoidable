#!/usr/bin/env python3
"""Генератор фикстуры minimal_triangle.glb — эталон для тестов аудитора.

GLB (glTF 2.0 binary) собирается руками, без зависимостей:
  * 1 треугольник: POSITION/NORMAL/TEXCOORD_0, индексы UINT16;
  * материал с baseColorTexture -> PNG 1x1 (PNG собран вручную, zlib-std);
  * --broken пишет файл с битым accessor-границей (для негативного теста).

Запуск: python3 tools/make_glb_fixture.py [--broken] [путь-выхода]
По умолчанию: tests/fixtures/minimal_triangle.glb (или *_broken.glb).
"""

from __future__ import annotations

import json
import struct
import sys
import zlib
from pathlib import Path


def make_png_1px() -> bytes:
    """PNG 1x1 RGBA цвета (200, 160, 120, 255) — цвет камня для фикстуры."""
    ihdr = struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)  # w,h,depth=8,colortype=6
    raw = b"\x00\xc8\xa0\x78\xff"  # filter 0 + RGBA
    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", ihdr)
            + chunk(b"IDAT", zlib.compress(raw))
            + chunk(b"IEND", b""))


def build_glb(broken: bool) -> bytes:
    png = make_png_1px()

    # Вершины: XY-треугольник в плоскости, нормаль +Z, UV.
    positions = struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.5, 0.87, 0.0)
    normals = struct.pack("<9f", 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0)
    uvs = struct.pack("<6f", 0.0, 0.0, 1.0, 0.0, 0.5, 1.0)
    indices = struct.pack("<3H", 0, 1, 2)

    # BIN: [0]=png | [1]=positions | [2]=normals | [3]=uvs | [4]=indices
    def align4(b: bytes) -> bytes:
        return b + b"\x00" * ((4 - len(b) % 4) % 4)

    png_aligned = align4(png)
    offsets: list[int] = []
    blob = b""
    parts = [png_aligned, align4(positions), align4(normals), align4(uvs), align4(indices)]
    for p in parts:
        offsets.append(len(blob))
        blob += p

    # Негативная фикстура: view нормалей заявлен больше, чем данных в буфере
    # (byteLength 36 -> 80: end 108+80=188 > buffer 176 — аудитор обязан поймать).
    normals_blength = len(normals)
    if broken:
        normals_blength = 80

    doc = {
        "asset": {"version": "2.0", "generator": "unavoidable fixture maker"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        # Нода с ротацией +90° вокруг X — как реальный Blender-экспорт
        # конвейера (все 75 моделей несут этот кватернион: Y-up-конверсия).
        # Треугольник из XY-плоскости встаёт вертикально: тестируем,
        # что лоадер применяет трансформ ноды к вершинам/нормалям.
        "nodes": [{"mesh": 0, "name": "triangle",
                   "rotation": [0.7071067811865476, 0.0, 0.0,
                                0.7071067811865476]}],
        "meshes": [{
            "name": "triangle_mesh",
            "primitives": [{
                "attributes": {"POSITION": 1, "NORMAL": 2, "TEXCOORD_0": 3},
                "indices": 4,
                "material": 0,
                "mode": 4,
            }],
        }],
        "materials": [{
            "name": "stone",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": 0},
                "metallicFactor": 0.0,
                "roughnessFactor": 1.0,
            },
        }],
        "textures": [{"source": 0, "sampler": 0}],
        "samplers": [{"magFilter": 9729, "minFilter": 9987}],
        "images": [{"mimeType": "image/png", "bufferView": 0, "name": "baked"}],
        "accessors": [
            # 0 зарезервирован? Нет: индексы accessor'ов перечислены ниже.
            # png — это image, не accessor. Accessors: [0]=POSITION,[1]=NORMAL,
            # [2]=TEXCOORD,[3]=indices. Атрибуты выше указывают 1,2,3,4 —
            # сдвинем, чтобы не путаться (см. ниже).
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": offsets[0], "byteLength": len(png)},
            {"buffer": 0, "byteOffset": offsets[1], "byteLength": len(positions)},
            {"buffer": 0, "byteOffset": offsets[2], "byteLength": normals_blength},
            {"buffer": 0, "byteOffset": offsets[3], "byteLength": len(uvs)},
            {"buffer": 0, "byteOffset": offsets[4], "byteLength": len(indices)},
        ],
        "buffers": [{"byteLength": len(blob)}],
    }
    # Accessor-индексы: POSITION=1, NORMAL=2, TEXCOORD_0=3, indices=4.
    doc["accessors"] = [
        None,  # placeholder, заменяется ниже — json не любит None
    ]
    doc["accessors"] = [
        # 0 не используется (placeholder без данных); min/max обязаны висеть
        # на POSITION-аксессоре (glTF 2.0 §5.25: min/max REQUIRED для
        # POSITION) — это accessor 1, не сюда.
        {"componentType": 5126, "count": 3, "type": "VEC3"},
        {"componentType": 5126, "count": 3, "type": "VEC3", "bufferView": 1,
         "min": [0.0, 0.0, 0.0], "max": [1.0, 0.87, 0.0]},
        {"componentType": 5126, "count": 3, "type": "VEC3", "bufferView": 2},
        {"componentType": 5126, "count": 3, "type": "VEC2", "bufferView": 3},
        {"componentType": 5123, "count": 3, "type": "SCALAR", "bufferView": 4},
    ]

    js = json.dumps(doc, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    js_aligned = js + b" " * ((4 - len(js) % 4) % 4)  # пробелы — валидный JSON-pad

    def chunk(ctype: bytes, data: bytes) -> bytes:
        out = struct.pack("<I", len(data)) + ctype + data
        pad = (4 - len(data) % 4) % 4
        return out + b"\x00" * pad

    header = GLB_MAGIC_HEADER = struct.pack("<4sII", b"glTF", 2, 0)  # length ниже
    body = chunk(b"JSON", js_aligned) + chunk(b"BIN\x00", blob)
    total = 12 + len(body)
    return struct.pack("<4sII", b"glTF", 2, total) + body


def main() -> int:
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    broken = "--broken" in sys.argv[1:]
    out = Path(args[0]) if args else (
        Path(__file__).resolve().parent.parent / "tests" / "fixtures"
        / ("minimal_triangle_broken.glb" if broken else "minimal_triangle.glb"))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(build_glb(broken))
    print(f"OK: {out} ({out.stat().st_size} Б){' [broken fixture]' if broken else ''}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
