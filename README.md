# unavoidable — dark-fantasy survival action-RPG

Проект по GDD v1.0: изометрическое выживание, C++20 / SDL3 / OpenGL 3.3,
физика — [Box3D](https://github.com/erincatto/box3d) v0.1.0 (MIT), ассеты GLB
из собственного ML-конвейера asset-forge.

## Структура

```
unavoidable/
├── CMakeLists.txt       # корневой билд-файл
├── CMakePresets.json     # пресеты default (Debug) / release
├── vcpkg.json            # манифест зависимостей (для машин с vcpkg)
├── src/                  # исходники игры
│   ├── main.cpp          # точка входа
│   ├── app.{h,cpp}       # окно SDL3 + игровой цикл (fixed timestep)
│   ├── input.{h,cpp}     # карта действий: физ. клавиши → игровые действия
│   ├── physics_world.{h,cpp}  # обёртка над Box3D
│   ├── player.{h,cpp}    # капсула-герой: WASD/спринт/присед (этап 2.2)
│   ├── camera.{h,cpp}    # ортографическая изометрия 45°/30°, зум, follow
│   ├── glb_mesh.{h,cpp}  # GLB-лоадер (cgltf+stb) + MeshPool (этап 2)
│   ├── scene_render.{h,cpp}  # lit-шейдер, туман, сетка, пропы из GLB
│   └── gl_loader.{h,cpp} # загрузка функций OpenGL 3.3 core
├── tools/                # audit_glb.py (приёмка GLB), make_glb_fixture.py
├── tests/                # physics_smoke + glb_audit_test + glb_loader_test
│                         # + player_move_test + fixtures/
├── assets/               # manifest.json + README: 75 моделей Godot-эры
│                         # (GLB ~121 МБ — в git не входят, передача архивом)
└── docs/
    └── devlog.md         # журнал решений (заполняется по этапам)
```

Зависимости vendored в `third_party/` (SDL3 release-3.2.14, Box3D v0.1.0,
glm 1.0.1, cgltf + stb_image заголовки) и `vendor/include/` (заголовки
GL/KHR из Mesa 25.0.7) — сетевые dev-пакеты в целевой песочнице недоступны,
поэтому репозиторий собирается офлайн.

## Сборка

### Linux

Требуется: компилятор с C++20, CMake ≥ 3.22, X11-библиотеки (libX11, libXcursor,
libXi, libXrandr, libXfixes, libxkbcommon — runtime .so достаточно, SDL линкует
их динамически), libGL (Mesa), libasound.

```bash
cmake --preset default
cmake --build --preset default -j
ctest --preset default            # physics_smoke + glb_audit_test
                                   # + player_move_test + glb_loader_test
./build/default/unavoidable       # сценка: герой + 5 GLB-пропов на сетке
```

### Windows (PowerShell)

Один раз ставим инструменты (любой из вариантов):

1. **Visual Studio 2022 Community** («Разработка классических приложений
   на C++»: MSVC + CMake + Ninja идут в комплекте) — самый простой путь:
   https://visualstudio.microsoft.com/ . После установки откройте
   «Developer PowerShell for VS 2022» (там cmake уже в PATH) — или обычный
   PowerShell, если VS Installer добавил CMake в PATH.
2. **Или только инструменты**: CMake с https://cmake.org/download/ (при
   установке отметить «Add CMake to the system PATH») + Build Tools for
   Visual Studio (тот же компонент C++).

Затем в PowerShell из корня репозитория:

```powershell
cmake --preset windows              # генерация решения VS2022 (x64)
cmake --build --preset windows      # Debug-сборка (можно -j)
ctest --preset windows              # тесты (нужен Python: python или py)
.\build\windows\Debug\unavoidable.exe   # запуск
```

Быстрый вариант без Visual Studio-генератора (Ninja, если запускаете из
«Developer PowerShell» или у вас MinGW-w64 в PATH):

```powershell
cmake --preset windows-ninja
cmake --build --preset windows-ninja
.\build\windows-ninja\unavoidable.exe
```

Примечания: для `ctest` нужен Python 3 в PATH (запускается аудитора GLB);
если `python` не найден, установите с python.org и отметьте «Add to PATH».
OpenGL-заголовки идут с Windows SDK — ничего доустанавливать не нужно.

## Ассеты (Godot-эра → unavoidable)

75 GLB-моделей + baked-текстуры из конвейера asset-forge. GLB — формат
engine-agnostic, конвертация не нужна; `.import`-файлы Godot не
переносятся. Приёмка выполнена 2026-12-15: `python3 tools/audit_glb.py assets`
→ 75/75 OK (критерии — `assets/README.md`); модели/текстуры в git
не коммитятся (~134 МБ), передаются архивом.

## Управление (этап 2.2)

WASD — движение относительно камеры (W — «вверх экрана» при изометрии
45°, ходьба 4.5 м/с, физика Box3D), Shift — спринт (7 м/с), левый Ctrl —
присед для стелса (рост 1.7 → 1.1 м, скорость 2.2 м/с; держим — сидим,
отпустили — встаём; под низким потолком авто-присед сохраняется, пока
не отойти), колесо — зум изометрической камеры, E/I/M/ЛКМ/ПКМ —
заготовки под следующие этапы, Esc — выход. Прыжков нет — мир
Diablo-типа: по периметру пола невидимые стены, упасть с края нельзя.
Заголовок окна показывает FPS, зум, «на земле» и присед.
Отладочные режимы: `--screenshot=<путь>` — кадр в BMP без дисплея
(CI/Xvfb); `--spawn=<имя>` — старт у точки спавна из зоны;
`--no-hide` — выключить Diablo-скрытие стен (A/B-верификация).

## Мир-сцена (этап 3 → 3.2)

Первая «настоящая» зона: `assets/zone_village.json` — выжженная деревня
60×60 м по GDD v2.0 («Деревня Начало», хаб локации «Выжженный лес»).
Из JSON собирается вся статика: 47 пропов (колодец-центр, костёр,
забор, факелы, кровати в целых домах, мёртвые деревья по краю,
веха-указатель перехода, валуны/пни/надгробия/сундуки), два дома,
невидимый периметр. Дома — ПОМОДУЛЬНАЯ сетка (3.2.2): house.kit =
{nx, nz, scale} задаёт сетку модулей 3.98×2.88 м (bld_wall_plain/
window/door, bld_corner, bld_roof_flat), эфф-габариты дома =
n·mod_len/2. Физика и визуал — из одной сетки: каждый модуль — свой
OBB (толщина 0.12·scale из меша, центр модуля на линии стороны),
дверной модуль — два джемба по факту проёма меша (1.04×1.96 м,
капсула 0.70×1.70 проходит стоя). Что коллизит — то и видно, что
видно — то и коллизит. Коллизия — Box3D по OBB (не по мешу), крупные
пропы получают хуллы по AABB·scale, мелкий декор — без коллизии.
Лоадер применяет TRS-трансформ нод (Blender печёт Y-up-конверсию в
ротацию ноды — ревью 3.1). Если кит не загрузился — фолбэк на
процедурные боксы.

Diablo-скрытие по перекрытию (ревью 3.1): стена скрывается, когда она
ПЕРЕКРЫВАЕТ героя с точки зрения камеры — луч герой→глаз пересекает
OBB стены (slab-test), а не «игрок вошёл в дом». Скрытый модуль кита
рисуется СТАБОМ юзера (bld_wall_stub_plain/door — нижняя часть стены
~0.5 м с фактурой камня, стаб-дверь с проёмом; замер 3.2.2: длина
1.99 = сетке, проём 0.54 совпадает с дверным); фолбэк — тёмный бокс.
Крыша скрывается целиком. Коллизии и рейкасты видят все стены всегда.
Тест `zone_test` закрепляет правила мира headless (стены непроходимы,
дверь проходима, occlusion-кейсы, периметр); скриншот-чек с `--no-hide`
диффом подтверждает скрытие по пикселям (7/7 проверок этапа 3.2).
