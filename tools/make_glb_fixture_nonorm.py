#!/usr/bin/env python3
"""Генератор фикстуры minimal_triangle_nonorm.glb (этап 7.7).

Треугольник БЕЗ атрибута NORMAL — как реальная модель юзера hero_body.glb
(trimesh-экспорт: POSITION+TEXCOORD_0). Закрепляет поведение лоадера,
посчитавшего сглаженные нормали по треугольникам: файл валиден, свет
не «плоский». Геометрия та же, что у minimal_triangle.glb (XY-треугольник,
нода с поворотом +90°X): посчитанная нормаль обязана совпасть с
accessor-нормалью эталона (0,-1,0 в world) — их и сверяет тест.

Запуск: python3 tools/make_glb_fixture_nonorm.py [путь-выхода]
По умолчанию: tests/fixtures/minimal_triangle_nonorm.glb
"""

from __future__ import annotations

import json
import struct
import sys
import zlib
from pathlib import Path


def make_png_1px() -> bytes:
    """PNG 1x1 RGBA (200,160,120,255) — тот же цвет камня, что у эталона."""
    ihdr = struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)
    raw = b"\x00\xc8\xa0\x78\xff"

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", ihdr)
            + chunk(b"IDAT", zlib.compress(raw))
            + chunk(b"IEND", b""))


def build_glb() -> bytes:
    png = make_png_1px()

    # Тот же треугольник, что в make_glb_fixture.py: XY-плоскость,
    # вершины (0,0,0),(1,0,0),(0.5,0.87,0), UV и индексы UINT16.
    # NORMAL-акцессора/атрибута НЕТ — лоадер обязан посчитать сам.
    positions = struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.5, 0.87, 0.0)
    uvs = struct.pack("<6f", 0.0, 0.0, 1.0, 0.0, 0.5, 1.0)
    indices = struct.pack("<3H", 0, 1, 2)

    def align4(b: bytes) -> bytes:
        return b + b"\x00" * ((4 - len(b) % 4) % 4)

    parts = [align4(png), align4(positions), align4(uvs), align4(indices)]
    offsets: list[int] = []
    blob = b""
    for p in parts:
        offsets.append(len(blob))
        blob += p

    doc = {
        "asset": {"version": "2.0",
                   "generator": "unavoidable fixture maker (no NORMAL)"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        # Нода с тем же поворотом +90°X, что у эталона/конвейера:
        # после трансформа треугольник вертикален, посчитанная лоадером
        # нормаль (0,-1,0) обязана совпасть с NORMAL-версией эталона.
        "nodes": [{"mesh": 0, "name": "triangle_nonorm",
                   "rotation": [0.7071067811865476, 0.0, 0.0,
                                0.7071067811865476]}],
        "meshes": [{
            "name": "triangle_nonorm_mesh",
            "primitives": [{
                # Только POSITION и TEXCOORD_0 — как hero_body.glb юзера.
                "attributes": {"POSITION": 0, "TEXCOORD_0": 1},
                "indices": 2,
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
            # 0 = POSITION (min/max обязательны glTF §5.25),
            # 1 = TEXCOORD_0, 2 = indices. Никаких пустых placeholder'ов.
            {"componentType": 5126, "count": 3, "type": "VEC3", "bufferView": 1,
             "min": [0.0, 0.0, 0.0], "max": [1.0, 0.87, 0.0]},
            {"componentType": 5126, "count": 3, "type": "VEC2", "bufferView": 2},
            {"componentType": 5123, "count": 3, "type": "SCALAR", "bufferView": 3},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": offsets[0], "byteLength": len(png)},
            {"buffer": 0, "byteOffset": offsets[1], "byteLength": len(positions)},
            {"buffer": 0, "byteOffset": offsets[2], "byteLength": len(uvs)},
            {"buffer": 0, "byteOffset": offsets[3], "byteLength": len(indices)},
        ],
        "buffers": [{"byteLength": len(blob)}],
    }

    js = json.dumps(doc, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    js_aligned = js + b" " * ((4 - len(js) % 4) % 4)

    def chunk(ctype: bytes, data: bytes) -> bytes:
        out = struct.pack("<I", len(data)) + ctype + data
        pad = (4 - len(data) % 4) % 4
        return out + b"\x00" * pad

    body = chunk(b"JSON", js_aligned) + chunk(b"BIN\x00", blob)
    total = 12 + len(body)
    return struct.pack("<4sII", b"glTF", 2, total) + body


def main() -> int:
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    out = Path(args[0]) if args else (
        Path(__file__).resolve().parent.parent / "tests" / "fixtures"
        / "minimal_triangle_nonorm.glb")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(build_glb())
    print(f"OK: {out} ({out.stat().st_size} Б) [без NORMAL]")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
