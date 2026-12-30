// Этап 3.1, тест мира-сцены: мини-зона пишется во временный файл, парсится,
// из неё строится физика; капсула игрока проверяет правила мира. Критерии
// PASS (контрольная точка плана §5.2 «stage-3-done», headless-часть):
//   1) mini_json: валидный JSON разбирается (значения/вложенность/эскейпы),
//      битые файлы отвергаются (хвост, незакрытая строка, мусор);
//   2) Zone::load: валидная мини-зона парсится (пропы/дома/спавны),
//      битый JSON → nullptr, отсутствующий файл → nullptr;
//   3) стены дома непроходимы: спринт в южную стену — капсула осталась
//      снаружи (XZ-дистанция до плоскости стены > 0);
//   4) дверной проём проходим: заход в дверь (юг, проём в центре) —
//      капсула внутри дома по XZ;
//   5) Diablo-скрытие (ревью 3.1 + правило юзера 3.2.3): снаружи — луч
//      герой→камера пересекает OBB стены → wall.hidden; ВНУТРИ —
//      интерьер открывается целиком: скрыты все стены, развёрнутые к
//      камере, и вся крыша; из дверного проёма чисто; за домом —
//      северная стена + крыша; на поляне — ничего; clear сбрасывает;
//   6) периметр: спринт на край — центр капсулы не покидает поляну.
//
// Физика — та же сборка, что в игре (build_zone_physics): пол, периметр,
// стены/крыши домов. GL не нужен: рендерную часть проверяет скриншот-чек.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <glm/glm.hpp>

#include "input.h"
#include "mini_json.h"
#include "physics_world.h"
#include "player.h"
#include "zone.h"
#include "zone_build.h"

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr int kSubSteps = 4;

int g_failures = 0;

void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  ok: %s\n", what);
    } else {
        std::printf("  FAIL: %s\n", what);
        ++g_failures;
    }
}

// ── 1) mini_json: валидные и битые документы ───────────────────────────────

void test_mini_json() {
    std::printf("zone_test: mini_json\n");

    {   // Валидный документ со всеми типами и эскейпом.
        std::string err;
        auto v = unav::mj::parse(
            "{\"name\":\"a\\\"b\",\"n\":-2.5,\"t\":true,\"f\":false,"
            "\"nil\":null,\"arr\":[1,2,3],\"obj\":{\"x\":1}}", &err);
        check(v != nullptr, "valid document parses");
        if (v != nullptr) {
            check(v->find("name") != nullptr &&
                  v->find("name")->as_string("") == "a\"b",
                  "escaped string value");
            check(v->find("n") != nullptr && v->find("n")->as_number(0.0) == -2.5,
                  "negative number");
            check(v->find("t") != nullptr && v->find("t")->as_bool(false),
                  "true literal");
            check(v->find("f") != nullptr && !v->find("f")->as_bool(true),
                  "false literal");
            check(v->find("nil") != nullptr && v->find("nil")->type ==
                  unav::mj::Value::Type::Null, "null literal");
            check(v->find("arr") != nullptr && v->find("arr")->size() == 3,
                  "array size");
            check(v->find("obj") != nullptr && v->find("obj")->find("x") != nullptr,
                  "nested object");
        }
    }
    {   // Битые документы.
        const char* bad[] = {
            "{\"a\":1} junk",     // хвост после значения
            "{\"a\":\"unclosed",  // незакрытая строка
            "{a:1}",              // ключ без кавычек
            "[1,2",               // незакрытый массив
            "{\"a\":}",           // значение отсутствует
            "tru",                // обрезанный литерал
        };
        for (const char* s : bad) {
            std::string err = "none";
            auto v = unav::mj::parse(s, &err);
            check(v == nullptr && err != "none", "rejects broken JSON");
        }
    }
}

// ── Мини-зона для физической части ────────────────────────────────────────

// Дом 3.2.2: ПОМОДУЛЬНАЯ сетка. half 4×3 → n=round(8/3.98)=2 ×
// round(6/3.98)=2, ЭФФ-габариты 3.98×3.98 (сетка без перекрытий),
// юг z=−2.02, север z=−9.98, запад x=−3.98, восток x=+3.98.
// Дверь юга: слот 0 (левый) X=−1.99, проём меша X∈[−2.51,−1.47],
// ширина 1.04 м — капсула 0.70 м проходит. Физика соосна мешу.
// OBB: 8 стен-модулей (дверь → 2 джемба) + крыша = 9.
const char* kMiniZone = R"JSON({
  "name": "mini",
  "ground": { "half": 10 },
  "spawns": [
    { "name": "player", "pos": [0.0, 4.0, 0.0] },
    { "name": "inside", "pos": [0.0, 0.5, 0.0] }
  ],
  "houses": [
    { "name": "h1", "pos": [0.0, 0.0, -6.0], "yaw": 0.0,
      "half": [4.0, 3.0], "door": "S" }
  ],
  "props": [],
  "loot": []
})JSON";

std::filesystem::path write_mini_zone(const std::filesystem::path& dir) {
    const std::filesystem::path p = dir / "zone_mini.json";
    std::ofstream f(p, std::ios::binary);
    f << kMiniZone;
    return p;
}

// Прогон физики: num_steps шагов с данным вводом.
void run(unav::Player& player, unav::PhysicsWorld& world,
         unav::InputState& in, int num_steps) {
    const glm::vec3 fwd(0.0f, 0.0f, -1.0f);   // мировой -Z: «на север», к дому
    const glm::vec3 right(1.0f, 0.0f, 0.0f);
    for (int i = 0; i < num_steps; ++i) {
        player.fixed_update(in, world, fwd, right, fwd, kDt);   // aim = fwd
        world.step(kDt, kSubSteps);
        for (std::size_t a = 0; a < static_cast<std::size_t>(unav::Action::Count); ++a) {
            in.pressed[a] = false;
        }
    }
}

void test_zone_world(const std::filesystem::path& zone_file) {
    std::printf("zone_test: zone load + world rules\n");

    // 2) Парсинг мини-зоны.
    auto zone = unav::Zone::load(zone_file);
    check(zone != nullptr, "mini zone parses");
    if (zone == nullptr) {
        return;
    }
    check(zone->houses().size() == 1, "one house parsed");
    check(zone->houses()[0].walls.size() == 10,
          "walls: юг 3 (дверь=2 джемба+модуль) + 2+2+2 + крыша");
    check(zone->spawn("player") != nullptr, "spawn 'player' found");
    check(zone->spawn("inside") != nullptr, "spawn 'inside' found");
    check(zone->spawn("nope") == nullptr, "unknown spawn -> nullptr");

    // Битый JSON → nullptr.
    {
        const std::filesystem::path bad = zone_file.parent_path() / "zone_bad.json";
        std::ofstream f(bad, std::ios::binary);
        f << "{ broken";
        check(unav::Zone::load(bad) == nullptr, "broken JSON rejected");
    }
    // Несуществующий файл → nullptr.
    check(unav::Zone::load(zone_file.parent_path() / "no_such_zone.json")
              == nullptr,
          "missing file rejected");

    // 3) Физика из зоны + капсула игрока.
    unav::PhysicsWorld world;
    unav::build_zone_physics(*zone, world);
    // Блокеры пропов: пропов в мини-зоне нет — коллбэк не должен зваться.
    unav::build_zone_blockers(*zone, world,
        [](void*, const std::string&) -> const unav::PropCollider* {
            return nullptr;
        }, nullptr);

    // 3a) Стена непроходима: спавн снаружи южной стены дома (дом в z=-6,
    // сетка 3.2.2: юг на z=-2.02), идём на север. Заходим в МОДУЛЬ
    // x=+1.99 (правый слот кита без проёма; дверь — левый слот x=−1.99).
    {
        unav::Player player;
        check(player.init(world, glm::vec3(2.0f, 4.0f, 0.0f)),
              "player body created (outside)");
        unav::InputState in{};
        in.held[static_cast<std::size_t>(unav::Action::Sprint)] = true;
        in.held[static_cast<std::size_t>(unav::Action::MoveForward)] = true;
        run(player, world, in, 240);   // 4 с спринта: 7 м/с * 4 = 28 м
        const glm::vec3 pos = player.render_position();
        // Юг: плоскость z=-2.02, модуль толщиной 0.24 (центр на
        // плоскости): грань z ∈ [-2.14, -1.90]. Капсула (r=0.35)
        // останавливается не глубже грани + радиус: z > -2.14 - 0.35.
        check(pos.z > -2.5f, "wall stops the capsule");
        check(pos.z < -0.8f, "capsule reached the wall");
    }

    // 4) Дверь проходима: заход по ЦЕНТРУ ПРОЁМА ЛЕВОГО СЛОТА
    // (x=-2.0 — проём меша x∈[-2.51,-1.47], физика соосна).
    {
        unav::Player player;
        check(player.init(world, glm::vec3(-2.0f, 4.0f, 0.0f)),
              "player body created (door)");
        unav::InputState in{};
        in.held[static_cast<std::size_t>(unav::Action::MoveForward)] = true;
        run(player, world, in, 180);   // 3 с ходьбы: 4.5 м/с * 3 = 13.5 м
        const glm::vec3 pos = player.render_position();
        // Дом 3.2.2: z ∈ [-9.98, -2.02]. Герой заходит ГЛУБЖЕ южной
        // стены и остаётся в границах дома (север на z=-9.98).
        check(pos.z < -2.5f, "door lets the capsule inside (past wall)");
        check(pos.z > -9.9f, "capsule inside the house bounds");
        check(pos.x > -3.9f && pos.x < 3.9f, "capsule X within house");
    }

    // 5) Diablo-скрытие по ПЕРЕКРЫТИЮ (ревью 3.1): стена скрывается,
    //    когда луч герой→камера пересекает её OBB — «перекрывает ли
    //    стена игрока», а не «вошёл ли в дом». Дом мини-зоны: центр
    //    (0,−6): 3.2.2 — юг z=−2.02 / север z=−9.98 / x=±3.98 (сетка)
    //    x=+4 (высота 2.6), крыша y∈[2.6,2.78]. Ожидания выведены из
    //    геометрии элевации 30° (луч вверх — над стенами, в крышу):
    //      центр дома → крыша (герой под ней, камера смотрит сверху);
    //      дверь (0,1,−3) → южная стена (луч назад в её плоскость);
    //      за домом (0,1,−11) → северная + крыша;
    //      открытая поляна → ничего.
    {
        const unav::ZoneHouse& h = zone->houses()[0];
        // Камера типичная: азимут 45°, элевация 30° — направление
        // (cos30·sin45, sin30, cos30·cos45) ≈ (0.612, 0.5, 0.612).
        const glm::vec3 cam_dir(0.6124f, 0.5f, 0.6124f);

        auto hidden_of = [&](const glm::vec3& hero) {
            int roof_n = 0, south_n = 0, north_n = 0, east_n = 0, west_n = 0;
            const int total = zone->update_occlusion(
                hero, hero + cam_dir * 50.0f);
            for (const unav::ZoneWall& w : h.walls) {
                if (!w.hidden) continue;
                if (w.is_roof) ++roof_n;
                else if (w.facing == unav::WallFacing::South) ++south_n;
                else if (w.facing == unav::WallFacing::North) ++north_n;
                else if (w.facing == unav::WallFacing::East) ++east_n;
                else if (w.facing == unav::WallFacing::West) ++west_n;
            }
            struct R { int total, roof, south, north, east, west; };
            return R{total, roof_n, south_n, north_n, east_n, west_n};
        };

        // 5a) Герой в центре дома, ПРАВИЛО 3.2.3: внутри интерьер открыт
        // ЦЕЛИКОМ — скрыты ВСЕ стены, развёрнутые к камере (юг и восток
        // при азимуте 45°), и вся крыша; север/запад — дальние, фон
        // интерьера, остаются. Прежний вариант (луч) прятал только крышу,
        // ближние стены закрывали комнату.
        {
            const auto r = hidden_of(glm::vec3(0.0f, 1.0f, -6.0f));
            check(r.south >= 1, "occlusion: из центра скрыта южная стена");
            check(r.east >= 1, "occlusion: из центра скрыта вост. стена");
            check(r.roof == 1, "occlusion: из центра скрыта крыша");
            check(r.north == 0 && r.west == 0,
                  "occlusion: из центра дальние стены НЕ скрыты");
        }

        // 5a') Герой ВНУТРИ у северной (дальней) стены: к камере
        // по-прежнему развёрнуты юг и восток — интерьер открыт целиком,
        // северо-западный угол остаётся фоном. Проверка устойчивости
        // правила к позиции героя внутри (не только «из центра»).
        {
            const auto r = hidden_of(glm::vec3(-2.0f, 1.0f, -9.0f));
            check(r.south >= 1 && r.east >= 1 && r.roof == 1,
                  "occlusion: внутри у сев. стены — юг/восток/крыша скрыты");
            check(r.north == 0 && r.west == 0,
                  "occlusion: внутри у сев. стены — дальние НЕ скрыты");
        }

        // 5b) Герой В ПРОЁМЕ двери (x=-2.0, z=-2.02 на плоскости юга):
        // луч назад к камере (юго-восток) уходит от плоскости южной
        // стены — джембы по бокам (x∈[-3.98,-2.51]∪[-1.47,+3.98]) не
        // пересекаются с лучом в +X/+Z. Дверь чиста.
        {
            const auto r = hidden_of(glm::vec3(-2.0f, 1.0f, -2.02f));
            check(r.south == 0,
                  "occlusion: луч из проёма не задевает джембы");
            check(r.total == 0, "occlusion: дверь прозрачна");
        }

        // 5b') Герой в ЦЕНТРЕ южной стены (x=0) — правый модуль
        // (дверь в левом слоте x=-1.99): луч назад к камере
        // пересекает южную стену — она скрыта. Меш и физика соосны:
        // слот кита здесь bld_wall_plain.
        {
            const auto r = hidden_of(glm::vec3(0.0f, 1.0f, -2.02f));
            check(r.south >= 1,
                  "occlusion: центр южной стены — модуль, скрыт");
        }

        // 5c) Герой ЗА домом (север, 0,1,−12): луч к камере на юго-
        // восток пробивает северную стену и крышу — интерьер должен
        // читаться сквозь постройку (Diablo-правило в чистом виде).
        {
            const auto r = hidden_of(glm::vec3(0.0f, 1.0f, -12.0f));
            check(r.north >= 1, "occlusion: за домом скрыта северная стена");
            check(r.roof == 1, "occlusion: за домом скрыта крыша");
        }

        // 5d) Открытая поляна: ни одного скрытия.
        {
            const auto r = hidden_of(glm::vec3(0.0f, 1.0f, 6.0f));
            check(r.total == 0, "occlusion: на открытой поляне скрытий нет");
        }

        // 5e) clear_occlusion: A/B-режим --no-hide.
        zone->clear_occlusion();
        bool any_hidden = false;
        for (const unav::ZoneWall& w : h.walls) {
            any_hidden = any_hidden || w.hidden;
        }
        check(!any_hidden, "occlusion: clear сбрасывает все стены");
    }

    // 5f) ФИКС УТОПЛЕННЫХ ХУЛЛОВ (ревью-6: «лучник бьёт за камнем»):
    // бокс-блокер пропа должен СТОЯТЬ НА ПОЛУ как рендер: world
    // Y = [pos.y, pos.y + H]. Прежняя формула cy=(min+max)/2
    // топила валун на полроста — луч выстрела y=1.0 летел над
    // boulder01 (вершина хулла 0.75 при видимых 1.49). Проверяем
    // мир с валуном: луч y=1.0 блокируется И капсула игрока
    // не проходит сквозь камень. Проп-коллбэк отдаёт AABB как у
    // boulder01 (Y [-0.74, 0.75], max-габарит 1.49 м ≥ 1 м).
    {
        unav::PhysicsWorld w_rock;
        w_rock.create_static_box(0.0f, -0.5f, 0.0f, 60.0f, 0.5f, 60.0f);
        const unav::PropCollider kRockCol{
            glm::vec3(-1.0f, -0.74f, -0.75f),
            glm::vec3(0.99f, 0.75f, 0.74f)};
        const char* kRockZone = R"JSON({
          "name": "rock", "ground": { "half": 10 },
          "spawns": [], "houses": [],
          "props": [ { "prefab": "boulder01", "pos": [3.0, 0.0, 0.0], "yaw": 0.0 } ],
          "loot": []
        })JSON";
        const std::filesystem::path rock_file = zone_file.parent_path() / "zone_rock.json";
        { std::ofstream f(rock_file, std::ios::binary); f << kRockZone; }
        auto rz = unav::Zone::load(rock_file);
        check(rz != nullptr, "rock zone parses");
        if (rz != nullptr) {
            const unav::PropCollider* rock_col = &kRockCol;
            unav::build_zone_blockers(*rz, w_rock,
                [](void* ctx, const std::string& prefab) -> const unav::PropCollider* {
                    const auto* c = static_cast<const unav::PropCollider*>(ctx);
                    return prefab == "boulder01" ? c : nullptr;
                }, const_cast<void*>(static_cast<const void*>(rock_col)));
            // Луч выстрела (плоский y=1.0) насквозь (0..6): камень
            // в (3,0) высотой 1.49 м обязан перехватить. Скобки-
            // конструкторы вместо C compound literals: MSVC C4576.
            const b3RayResult hit = b3World_CastRayClosest(
                w_rock.world(), b3Pos{0.0f, 1.0f, 0.0f},
                b3Vec3{6.0f, 0.0f, 0.0f}, b3DefaultQueryFilter());
            check(hit.hit, "boulder hull blocks the y=1.0 shot ray");
            check(hit.hit && hit.point.y > 0.9f,
                  "hit at ray height (hull is on the floor, not sunken)");
            // Капсула игрока не проходит сквозь камень: спринт с
            // запада (0,4,0) на +X; валун в 3 м, радиус 0.35+1.0.
            // Сначала 1 с ОСЕДАНИЯ без ввода: спавн y=4 — капсула
            // падает; без оседания она перелетает камень по воздуху
            // (урок этого теста: поймано на x=26.69 сквозь валун).
            unav::Player p;
            check(p.init(w_rock, glm::vec3(0.0f, 4.0f, 0.0f)),
                  "player body created (boulder)");
            unav::InputState settle{};
            const glm::vec3 fwd(0.0f, 0.0f, -1.0f);
            const glm::vec3 right(1.0f, 0.0f, 0.0f);
            for (int i = 0; i < 60; ++i) {
                p.fixed_update(settle, w_rock, fwd, right, fwd, kDt);
                w_rock.step(kDt, kSubSteps);
            }
            check(p.render_position().y < 1.0f, "capsule settled on floor");
            unav::InputState in{};
            in.held[static_cast<std::size_t>(unav::Action::Sprint)] = true;
            in.held[static_cast<std::size_t>(unav::Action::MoveRight)] = true;
            for (int i = 0; i < 240; ++i) {
                p.fixed_update(in, w_rock, fwd, right, fwd, kDt);
                w_rock.step(kDt, kSubSteps);
            }
            const glm::vec3 pos = p.render_position();
            check(pos.x < 3.0f - 0.99f - 0.3f,
                  "capsule stopped by the boulder (west side)");
        }
        std::filesystem::remove(rock_file);
    }

    // 6) Периметр: спринт на юг (к +Z-стене поляны half=10).
    {
        unav::Player player;
        check(player.init(world, glm::vec3(0.0f, 4.0f, 0.0f)),
              "player body created (perimeter)");
        unav::InputState in{};
        in.held[static_cast<std::size_t>(unav::Action::Sprint)] = true;
        in.held[static_cast<std::size_t>(unav::Action::MoveBack)] = true;
        run(player, world, in, 240);   // 4 с спринта на юг
        const glm::vec3 pos = player.render_position();
        check(pos.z < 10.0f + 0.35f + 0.5f, "perimeter holds (south)");
        check(pos.z > 9.0f, "capsule reached the edge");
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "zone_test: usage: zone_test <tests-dir>\n");
        return 2;
    }
    const std::filesystem::path dir = argv[1];
    if (!std::filesystem::exists(dir)) {
        std::fprintf(stderr, "zone_test: tests dir not found: %s\n", argv[1]);
        return 2;
    }

    test_mini_json();

    // Мини-зона во временный файл (каталог тестов доступен на запись из
    // ctest; файлы чистим, повторный прогон перезапишет).
    const std::filesystem::path zone_file = write_mini_zone(dir);
    test_zone_world(zone_file);
    std::filesystem::remove(zone_file);
    std::filesystem::remove(dir / "zone_bad.json");

    if (g_failures == 0) {
        std::printf("zone_test: PASS\n");
        return 0;
    }
    std::printf("zone_test: FAIL (%d)\n", g_failures);
    return 1;
}
