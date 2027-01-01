cmake_minimum_required(VERSION 3.22)

project(unavoidable
    VERSION 0.1.0
    DESCRIPTION "Dark-fantasy survival action-RPG (Box3D + SDL3 + OpenGL 3.3)"
    LANGUAGES C CXX
)

# ── Global settings ─────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# Warnings: strict for our C++ code only. Vendored C libs (SDL3, Box3D) build
# with their own flags — we must not inject generator expressions globally
# (a bare $<...> leaks into cc command lines for C sources).
# GCC/Clang и MSVC понимают разные флаги — собираем по компилятору.
if(MSVC)
    set(UNAV_CXX_WARNINGS
        /W4
        /permissive-
        /utf-8     # исходники в UTF-8 (русские комментарии): без флага cl
                   # считает их CP1251 и сыпет предупреждениями C4819
        /wd4100   # unreferenced formal parameter (как -Wno-unused-parameter)
    )
else()
    set(UNAV_CXX_WARNINGS
        -Wall
        -Wextra
        -Wshadow
        -Wno-unused-parameter
    )
endif()

# ── Dependencies (vendored, offline-friendly) ──────────────────────────────
# GL/KHR headers (Mesa 25.0.7 subset) — system has no GL dev package.
# Must go into CMAKE_C_FLAGS *before* add_subdirectory(SDL): SDL's configure
# probes for GL/glx.h + khrplatform.h to enable SDL_VIDEO_OPENGL_GLX; without
# these flags the X11 driver builds but OpenGL/GLX support is silently off.
# Windows: -I в сыром CMAKE_C_FLAGS нужен только Linux-зондам SDL
# configure-времени (GL/glx.h для GLX); на Windows этих зондов нет, а нашим
# целям путь к GL/KHR-заголовкам даёт target_include_directories ниже
# (CMake сам конвертирует его в /I для cl.exe). GL-заголовки на Windows
# ставит Windows SDK, opengl32.lib не нужен: функции грузим через
# SDL_GL_GetProcAddress.
set(UNAV_GL_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/include" CACHE PATH "GL/KHR headers")
if(NOT MSVC)
    string(APPEND CMAKE_C_FLAGS " -I${UNAV_GL_INCLUDE_DIR}")
endif()

# Box3D v0.1.0 (erincatto/box3d, MIT). Its unit tests are off: the upstream
# CMakeLists only gates samples/tests behind PROJECT_IS_TOP_LEVEL, but we set
# the options explicitly anyway so a cache reuse can never flip them on.
# CRT: box3d жёстко ставит себе статический рантайм (MultiThreadedDebug/MTd,
# third_party/box3d/CMakeLists.txt:28). CMake по умолчанию собирает наши
# цели с /MD — в exe линкуются ДВЕ разные CRT, линкер ругается LNK4098
# (LIBCMT vs MSVCRT) и поведение CRT в процессе становится UB-ным
# (разные кучи/errno). Решение — выбрать /MT для всего проекта ДО
# add_subdirectory: переменная CMAKE_MSVC_RUNTIME_LIBRARY инициализирует
# кэш-переменную в подкаталогах (box3d свой выбор задаёт set(), не CACHE
# FORCE, поэтому наследует). На Linux/gcc это no-op — переменную видит
# только генератор MSVC (policy CMP0091, CMake ≥ 3.15).
set(BOX3D_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BOX3D_SAMPLES OFF CACHE BOOL "" FORCE)
set(BOX3D_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BOX3D_VALIDATE OFF CACHE BOOL "" FORCE)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/box3d ${CMAKE_BINARY_DIR}/box3d-build)

# SDL3 release-3.2.14 (zlib). Headless server: no wayland-scanner / pkg-config
# dev packages here, so restrict to what this sandbox actually has (X11 +
# ALSA + dbus) and build static to keep the runtime self-contained.
# Windows: выключаем то же самое + Direct3D-рендер (не нужен: у нас OpenGL).
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_WERROR OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
foreach(_sdl_opt
        SDL_WAYLAND SDL_KMSDRM SDL_VULKAN SDL_OPENGLES
        SDL_PULSEAUDIO SDL_JACK SDL_SNDIO SDL_PIPEWIRE
        SDL_HIDAPI SDL_LIBUDEV SDL_CAMERA SDL_SENSOR
        SDL_RENDER_D3D SDL_RENDER_METAL)
    set(${_sdl_opt} OFF CACHE BOOL "" FORCE)
endforeach()
# SDL_LIBUDEV существует только на Linux; на Windows force-OFF безвреден,
# а вот UNIX-специфичные зонды ниже затачивались под эту песочницу.
if(WIN32)
    # X11-зонды песочницы не нужны; аудио на Windows — WASAPI (по умолчанию).
    set(SDL_X11 OFF CACHE BOOL "" FORCE)
endif()
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL ${CMAKE_BINARY_DIR}/sdl-build)

# ── Game library (everything except main) ─────────────────────────────────
# NOTE: no find_package(OpenGL) — this sandbox has no GLVND dev package.
# All GL 3.3 functions are loaded through SDL_GL_GetProcAddress (gl_loader);
# SDL3 itself dlopen()s libGL at runtime, so there is no link-time GL dep.

add_library(unavoidable_core STATIC
    src/app.cpp
    src/camera.cpp
    src/combat.cpp            # этап 5: боёвка (модули юзера вернулись в сборку
    src/debuffs.cpp           # этап 7.8: дебаффы смертей (GDD v2.0 §4.2)
    src/debug_render.cpp      # при склейке веток 4–6 с песочницей этапа 7)
    src/enemy.cpp             # этап 6: враги
    src/glb_mesh.cpp
    src/gl_loader.cpp
    src/input.cpp
    src/inventory.cpp
    src/items.cpp
    src/loot.cpp
    src/mini_json.cpp
    src/physics_world.cpp
    src/player.cpp
    src/rng.cpp
    src/scene_render.cpp
    src/toast.cpp            # этап 7.4: лента уведомлений подбора
    src/zone.cpp
    src/zone_build.cpp
)
add_library(unavoidable::core ALIAS unavoidable_core)

target_include_directories(unavoidable_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${UNAV_GL_INCLUDE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glm
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
# dl: dlopen/dlsym для GL-функций на Linux. Windows это не нужно (opengl32
# грузится автоматически, а функции мы получаем через wglGetProcAddress,
# который внутри SDL_GL_GetProcAddress).
if(NOT WIN32)
    target_link_libraries(unavoidable_core PUBLIC dl)
endif()
target_link_libraries(unavoidable_core PUBLIC
    box3d::box3d
    SDL3::SDL3-static
)
target_compile_options(unavoidable_core PRIVATE ${UNAV_CXX_WARNINGS})

# main и тесты тоже UTF-8 (русские комментарии): /utf-8 на MSVC обязателен,
# иначе C4819 на каждой строке с кириллицей. Полный /W4 тестам не нужен —
# их предупреждения не обязаны быть нулевыми.
add_executable(unavoidable src/main.cpp)
target_link_libraries(unavoidable PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(unavoidable PRIVATE /utf-8)
endif()

# ── Stage-0 smoke test: Box3D cube falls and sleeps, no window needed ──────
add_executable(physics_smoke tests/physics_smoke.cpp)
target_link_libraries(physics_smoke PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(physics_smoke PRIVATE /utf-8)
endif()
enable_testing()
add_test(NAME physics_smoke COMMAND physics_smoke)

# ── Stage-2 movement test: WASD/sprint/jump drive the player capsule ──────
add_executable(player_move_test tests/player_move_test.cpp)
target_link_libraries(player_move_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(player_move_test PRIVATE /utf-8)
endif()
add_test(NAME player_move_test COMMAND player_move_test)

# ── Asset pipeline test: GLB auditor behavior on fixtures ─────────────────
# Ассеты Godot-эры (75 моделей, ~134 МБ) приедут в assets/models/ отдельной
# передачей; тест закрепляет поведение аудитора ДО их приезда (валидный GLB
# -> OK, битый bufferView -> FAIL).
add_executable(glb_audit_test tests/glb_audit_test.cpp)
target_link_libraries(glb_audit_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(glb_audit_test PRIVATE /utf-8)
endif()
add_test(NAME glb_audit_test COMMAND glb_audit_test
         ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/tools/audit_glb.py)

# ── Stage-2 loader test: cgltf+stb parse fixtures headless (no GL) ──────────
# Закрепляет поведение parse_glb ДО реальных ассетов: валидная фикстура
# разбирается (3 вершины, 3 индекса, PNG 1×1 декодирован), битая (bufferView
# за границей buffer) отвергается, файл-мусор отвергается, несуществующий
# файл отвергается. Ассеты Godot-эры (модель с 45k вершин) прогоняются
# скриншот-верификацией, не этим тестом.
add_executable(glb_loader_test tests/glb_loader_test.cpp)
target_link_libraries(glb_loader_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(glb_loader_test PRIVATE /utf-8)
endif()
add_test(NAME glb_loader_test COMMAND glb_loader_test
         ${CMAKE_CURRENT_SOURCE_DIR})

# ── Stage-3 zone test: parser + collision + Diablo-trigger (headless) ──────
# Закрепляет мир-сцену: мини-зона пишется во временный файл, парсится,
# стены дома непроходимы для капсулы, дверной проём проходим, триггер
# «внутри дома» срабатывает по XZ, периметр держит игрока, битый JSON
# отвергается. Реальные ассеты не нужны — тест на данные, не на графику.
add_executable(zone_test tests/zone_test.cpp)
target_link_libraries(zone_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(zone_test PRIVATE /utf-8)
endif()
add_test(NAME zone_test COMMAND zone_test
         ${CMAKE_CURRENT_SOURCE_DIR}/tests)

# ── Stage-7 loot test: сид-детерминизм, веса, жалость, инвентарь ───────────
# Закрепляет лут/инвентарь этапа 7: reference-векторы splitmix64, один и
# тот же сид → одинаковое наполнение (контрольная точка плана §7.2),
# разные сиды → разный лут, веса редкостей 60/30/9/1 (+кламп пустой
# легендарной корзины), «гарантия жалости» (голод <30% → еда ×2),
# сетка 6×5/стаки/руки/сумка, крафт через книгу (книга не рандомится),
# парсинг точек лута из JSON (дефолты/ошибки). Headless, как zone_test.
add_executable(loot_test tests/loot_test.cpp)
target_link_libraries(loot_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(loot_test PRIVATE /utf-8)
endif()
add_test(NAME loot_test COMMAND loot_test
         ${CMAKE_CURRENT_SOURCE_DIR}/tests)

# ── Stage-7.2 hover test: выбор скелета под курсором (headless) ────────
# Математика ховера (proj_view → NDC → пиксели окна, y-переворот) без
# GL/SDL: ортокамера 20×20, скелеты в известных позициях. Покрывает
# попадание в «грудь», радиус (внутри/за границей), ближайший из двух,
# Y-переворот, заэкранный центр, вырожденные входы.
add_executable(hover_test tests/hover_test.cpp)
target_link_libraries(hover_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(hover_test PRIVATE /utf-8)
endif()
add_test(NAME hover_test COMMAND hover_test)

# ── Stage-5 combat test: стейт-машина удара + хитбокс + манекен (headless) ─
# Порядок шага как в App: fixed_update → step; промах платит стамину,
# страйк бьёт по прицелу (aim), отброс/HP/деспаун — см. шапку теста.
add_executable(combat_test tests/combat_test.cpp)
target_link_libraries(combat_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(combat_test PRIVATE /utf-8)
endif()
add_test(NAME combat_test COMMAND combat_test)

# ── Stage-6 enemy test: ФСМ врагов, профили, смерть=деспаун+дроп ───────────
add_executable(enemy_test tests/enemy_test.cpp)
target_link_libraries(enemy_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(enemy_test PRIVATE /utf-8)
endif()
add_test(NAME enemy_test COMMAND enemy_test)

# ── Stage-7.4 toast test: лента уведомлений подбора (headless) ──────────
# PickupFeed: push/merge (повторный подбор доливает живой тост, плашки не
# плодятся), вытеснение старейшего при переполнении, протухание в tick,
# alpha-кривая (fade-in → плато → fade-out); diff_loot_taken: что реально
# перешло в инвентарь при обыске (до/после search). Без GL/SDL, как hover.
add_executable(toast_test tests/toast_test.cpp)
target_link_libraries(toast_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(toast_test PRIVATE /utf-8)
endif()
add_test(NAME toast_test COMMAND toast_test)

# ── Stage-7.8 debuff test: дебаффы смертей + эффективные капы vitals ──
# PlayerDebuffs: линейный стак (−15% HP-капа, −10% стамины, −15% регена
# за смерть) с полами (25%/40%/40%), clear() как пайплайн сна/NPC (GDD
# §4.3). Интеграция: Player::set_vitals — урезанный бак жжётся спринтом
# до нуля, реген × множитель, выдох гаснет на половине ЭФФЕКТИВНОГО
# капа, бак капится эффективным капом. Физический мир — как в
# player_move_test; чистая логика множителей — как toast_test.
add_executable(debuff_test tests/debuff_test.cpp)
target_link_libraries(debuff_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(debuff_test PRIVATE /utf-8)
endif()
add_test(NAME debuff_test COMMAND debuff_test)

# ── Stage-7.7 aim-pick test: full-body hover + computed normals (headless) ──
# Covers the user's feedback: "aim at the part of the skeleton ABOVE the
# legs — the character doesn't look at it and can't hit it": body pick
# (head/torso/legs — one segment feet→top), nearest of two, off-screen,
# y-flip, degenerate inputs. Plus parse_glb on the fixture WITHOUT
# NORMAL (as the user's hero_body.glb): the loader computed smooth
# normals — matches the reference fixture WITH NORMAL.
add_executable(aim_pick_test tests/aim_pick_test.cpp)
target_link_libraries(aim_pick_test PRIVATE unavoidable::core)
if(MSVC)
    target_compile_options(aim_pick_test PRIVATE /utf-8)
endif()
add_test(NAME aim_pick_test COMMAND aim_pick_test
         ${CMAKE_CURRENT_SOURCE_DIR}/tests)

# ПРИМЕЧАНИЕ о tests/inventory_test.cpp: файл приехал из потерянной сессии
# этапа 7 и зовёт API, которого нет в текущем inventory.h (add_at/move/
# equip/…): в сборку НЕ включён — обновить или удалить при следующем
# заходе в инвентарь (мерж 7.1, см. docs/devlog.md).

# ── CI-friendly convenience: ctest summary ────────────────────────────────
set(CTEST_OUTPUT_ON_FAILURE ON CACHE BOOL "" FORCE)

# ── Этап 2.0.1: MSVC-дефайни для ВСЕХ наших целей (core + main + тесты) ─────
#   * _CRT_SECURE_NO_WARNINGS — иначе C4996 на каждом fopen/strncpy: их сыпет
#     vendored cgltf.h (CGLTF_IMPLEMENTATION компилируется в glb_mesh.cpp)
#     и stb_image.h; править сторонние либы — не вариант, а у MS их CRT-
#     «безопасные» двойники (fopen_s) вне стандарта. Тесты тоже зовут
#     std::fopen (glb_audit_test пишет манифест, glb_loader_test — мусор).
#   * NOMINMAX — страховка на случай, если windows.h дотянулся до TU МИМО
#     gl_loader.h (guard в заголовке — первичная защита, glcorearb.h сам её
#     не ставит, в отличие от SDL-заголовков). Макросы min/max ломают
#     glm::min(vec3,vec3) даже после «glm::» (C2589 + C2676).
if(MSVC)
    foreach(_unav_target
            unavoidable_core unavoidable physics_smoke player_move_test
            glb_audit_test glb_loader_test zone_test loot_test
            combat_test enemy_test hover_test toast_test aim_pick_test
            debuff_test)
        target_compile_definitions(${_unav_target} PRIVATE
            _CRT_SECURE_NO_WARNINGS
            NOMINMAX
        )
    endforeach()
endif()
