КАК ОБНОВИТЬ СВОЮ КОПИЮ ПРОЕКТА (снапшот ревизии 395fe7f, этап 4)

В архиве: папка «unavoidable» (вся структура: src, tests, docs, tools,
assets) + этот файл-инструкция. Обновление = обычное копирование поверх,
ничего вручную раскладывать по папкам не нужно.

ПОРЯДОК:

1. Распакуй архив в любое место (например, в Downloads).
   Появится папка unavoidable.

2. Открой её И свою рабочую копию проекта рядом (ту, где уже лежит
   папка unavoidable с третьей_пати, всеми ассетами и сборкой).

3. Выдели ВСЁ содержимое распакованной папки unavoidable (Ctrl+A)
   и перетащи/скопируй СВЕРХУ своей рабочей unavoidable.
   На вопрос о замене файлов — «Заменить файлы в папке назначения»
   (Replace files / Копировать с заменой).

4. Готово. Ничего не удалять и не переименовывать не надо:
   файлы с теми же именами заменятся на новые версии,
   всё остальное в твоей копии останется как было.

ЧТО ЗАМЕНИТСЯ (код этапа 4 — стамина):
   src/player.cpp, src/player.h                — стамина: бак 0..100,
     дрейн спринта 20/с, реген 15/с покой/присед, 8/с ходьба,
     гистерезис 10/25 (sprint_ok), Shift при пустом баке = ходьба
   tests/player_move_test.cpp                  — кейсы 4a/4b/4c
   docs/devlog.md                              — запись этапа 4
   README.md                                   — раздел «Управление»
   assets/models/bld_*.glb — 10 шт (кит зданий + стабы юзера) — если
     у тебя их ещё нет (передавались вне git, могли потеряться):
     bld_wall_plain / window / door / broken, bld_corner,
     bld_foundation, bld_roof_flat, bld_roof_gable,
     bld_wall_stub_plain, bld_wall_stub_door
   assets/zone_village.json, assets/manifest.json
   src/zone.cpp, src/zone.h, src/zone_build.cpp,
   src/scene_render.cpp, src/scene_render.h,
   tests/zone_test.cpp и остальной код — вся текущая версия целиком,
   чтобы копия совпадала с репозиторием ревизии 395fe7f
   (включая правила 3.2.2/3.2.3: помодульная физика домов,
   «внутри дома — интерьер целиком»)

ЧЕГО В АРХИВЕ НЕТ (и не надо копировать — они уже у тебя есть
и не менялись, в git не входят из-за размера):
   - остальные 65 GLB ассетов и 75 PNG текстур (assets/models,
     assets/textures) — 160+ МБ, не трогаем
   - third_party/ (SDL3, Box3D) и vendor/ — не менялись со stage-0
   - build/ — пересоберётся твоей сборкой

ПОСЛЕ КОПИРОВАНИЯ — пересобери и прогони тесты:
   Linux:      cmake --preset default && cmake --build --preset default
               ctest --preset default        (ожидание: 5/5 PASS)
   Windows:    cmake --preset windows ... (как обычно собирал)
   Тесты: physics_smoke, player_move_test, glb_audit_test,
           glb_loader_test, zone_test — все должны быть зелёными.

Быстрая проверка, что обновление легло: в player.h должно быть поле
stamina_min_sprint (гистерезис), а в devlog.md — раздел
«Этап 4 — стамина» от 2026-12-23.
