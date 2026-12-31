#pragma once
// Этап 3→7.1: мир-сцена — зона из JSON (план §5.2). Формат: массив записей
// {prefab, позиция, поворот} + дома + точки лута + спавны. Первую зону
// расставляем руками (мир фиксирован и hand-crafted по GDD), редактор
// уровней не нужен. Зона — чистые данные (ни GL, ни физики): парсится
// headless (тест zone_test), а App строит из неё физику и рендер.
//
// Модель мира:
//   * Пропы/декор — только визуал: мешы GLB; крупные получают бокс-хулл
//     по AABB (zone_build), мелкий декор без коллизии.
//   * Дома — постройки из стен-«модулей»: каждая стена — бокс-хулл по
//     габаритам (НЕ по мешу — план §5.2), дверь = отсутствие бокса.
//     Рендер — кит GLB-модулями (3.2.2: bld_*), фолбэк — процедурные
//     боксы, если мешы кита не грузятся.
//   * Diablo-правило (ревью этапа 3 + правило юзера 3.2.3): снаружи
//     стена скрывается, когда ПЕРЕКРЫВАЕТ ГЕРОЯ с точки зрения камеры —
//     луч камера→герой пересекает OBB стены (slab-test), а не «игрок
//     вошёл в дом». ВНУТРИ дома интерьер открывается целиком: скрыты
//     ВСЕ стены, развёрнутые наружной нормалью к камере, и вся крыша.
//     Скрытие ТОЛЬКО рендерное: коллизии/рейкасты/хитбоксы видят все
//     стены (план §5.2).
//   * Стабы: скрытая стена не исчезает — рисуется нижняя полоса
//     kStubHeight (0.5 м): периметр здания читается, «где дом» видно
//     всегда (просьба ревью этапа 3).
//   * Периметр — невидимые стены (Diablo-правило этапа 2.2): упасть
//     с края поляны нельзя.
//
// JSON-схема (assets/zone_village.json):
// {
//   "name": "village",
//   "ground": {"half": 30},                      // поляна, метры
//   "props":  [{"prefab": "boulder01", "pos": [x,y,z], "yaw": 25,
//               "scale": 1.2}],
//   "houses": [{"name": "house1", "pos": [x,0,z], "yaw": 0,
//               "half": [hx, hz], "height": 2.6, "door": "S",
//               "kit": {"nx": 2, "nz": 2, "scale": 2.0},
//               "roof_color": [r,g,b], "wall_color": [...]}],
//   "loot":   [{"prefab": "orn_chest01", "pos": [x,y,z], "yaw": 0,
//               "category": "container", "pool": "village",
//               "rolls": 3, "empty": 0.25}],
//   "spawns": [{"name": "player", "pos": [0, 4, 0]}]
// }
// Этап 7: loot-записи — полноценные точки лута (loot.h); category/pool/
// rolls/empty опциональны — дефолты container/village/2/0.3 (совмести-
// мость с зонами этапа 3). Рендер рисует их тем же GLB, что и пропы;
// интерактив/роллы — LootRun в App.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "loot.h"   // LootPoint (этап 7: лут — данные, не только визуал)

namespace unav {

// Ориентация дома: сторона света, к которой смещён дверной проём.
enum class HouseDoor : std::uint8_t { None, South, East, North, West };

// Ориентация стены относительно дома (сборка сегментов; после ревью 3.1
// на фейсинге остаётся только диагностика — скрытие теперь по лучу).
enum class WallFacing : std::uint8_t { South, East, North, West };

// Проп/декор: только визуал (GLB из assets/models), коллизии не имеет.
// Кит-модули домов (3.2) — те же ZoneProp в ZoneHouse::kit_props.
struct ZoneProp {
    std::string prefab;        // имя файла без .glb
    glm::vec3 pos{0.0f};
    float yaw = 0.0f;
    float scale = 1.0f;        // gdd2 §2.4: per-instance масштаб (кит
                               // зданий конвейер печатает в 2-кубе; дом
                               // собирается с kit_scale из zone JSON)
    // Рендерное скрытие для кит-модулей стен (3.2): синхронно с OBB
    // стены, к которой модуль относится (update_occlusion). У обычных
    // пропов всегда false.
    bool hidden_kit = false;
};

// Одна стена дома в world-space: центр, полуразмеры и грань.
// Плоская по толщине (hy — высота), повёрнута yaw'ом дома при сборке.
struct ZoneWall {
    glm::vec3 center{0.0f};
    glm::vec3 half{0.0f};      // полуразмеры бокса (hx, hy, hz)
    float yaw = 0.0f;          // поворот вокруг Y (для физики и рендера)
    WallFacing facing = WallFacing::South;
    bool is_roof = false;      // крыша — отдельный тонкий бокс сверху

    // Diablo-скрытие по лучу (рендерное, пересчитывается каждый шаг):
    // луч камера→герой пересекает OBB этой стены/крыши → hidden=true.
    // Рендер рисует вместо скрытой стены стаб kStubHeight.
    bool hidden = false;
};

// Дом целиком: AABB по XZ (диагностика/маркеры), стены, крыша, кит-сборка.
struct ZoneHouse {
    std::string name;
    glm::vec3 origin{0.0f};    // центр дома на полу (y = 0)
    float yaw = 0.0f;          // 0: двери юга и т.д.; поворот всего дома
    glm::vec2 half{0.0f};      // полуразмеры ФУТБОЛА дома (наружный AABB)
    float height = 2.6f;       // высота стен
    float wall_t = 0.3f;       // толщина стен
    HouseDoor door = HouseDoor::South;
    float door_w = 1.4f;       // ширина дверного проёма
    glm::vec3 wall_color{0.55f, 0.50f, 0.45f};
    glm::vec3 roof_color{0.30f, 0.22f, 0.18f};

    // Собранные стены в world-space (после yaw). Стены двери-стороны —
    // два сегмента по бокам проёма; проём прохода = отсутствие бокса.
    std::vector<ZoneWall> walls;

    // World-AABB по XZ (учитывает yaw) — маркер дома на будущей карте.
    glm::vec2 aabb_min{0.0f};
    glm::vec2 aabb_max{0.0f};

    // ── Кит-сборка (3.2, GLB-конвейер): дом рисуется МОДУЛЯМИ кита ──
    // Каждая стена = ряд модулей по gdd2 §2.4 geometry[]; физика/occlusion
    // продолжают видеть OBB walls (габариты модулей) — смещение тоже.
    // Модуль кита (после rot90X, в единицах конвейера): стена 1.99×1.44×0.12,
    // дверь/окно 1.99×1.43/1.44×0.98, угол 0.46×1.99×0.47, крыша-конёк
    // 1.97×1.10×1.99, плоская крыша 1.99×0.42×1.36.
    // scale — per-house (кит печатается в 2-кубе; scale 2.0 даёт модуль
    // 3.98×2.88×0.24 м — план §5.1 «стена ~4 м, высота ~2.8», и проём
    // двери 1.04×1.96 м: капсула героя 0.70×1.70 м проходит стоя,
    // замер 3.2.1 scripts/kit_measures.py).
    float kit_scale = 2.0f;
    // Сетка: сколько модулей стены вдоль X и Z (вход в JSON: house.kit = {nx, nz}
    // ИЛИ расчёт из half; 0 → расчёт). Двери/окна выбираются по JSON-паттерну.
    int kit_nx = 0;             // модулей по ширине (X)
    int kit_nz = 0;             // модулей по глубине (Z)
    // Тип модуля для стороны: 0 = глухая стена, 1 = окно, 2 = дверь,
    // 3 = руинная. Индексация [side][slot]; сюда же углы.
    // Рендер читает это как GLB-пропы; физика — из walls.
    std::vector<ZoneProp> kit_props;   // визуальная сборка (позиции+масштаб)
};

// Стаб скрытой стены: рисуется нижняя полоса этой высоты (м), периметр
// здания читается при полностью прозрачном интерьере.
constexpr float kStubHeight = 0.5f;

struct ZoneSpawn {
    std::string name;          // "player", "skeleton_melee", ...
    glm::vec3 pos{0.0f};
};

class Zone {
public:
    // Парсинг zone-файла. Ошибка → nullptr + сообщение в stderr.
    // headless: ни GL, ни физики, ни окна.
    static std::unique_ptr<Zone> load(const std::filesystem::path& json_path);

    // Собрать стены дома в world-space (вызывается из load; публично для
    // теста): сегменты по дверному проёму, крыша тонким боксом сверху.
    void build_house_walls(ZoneHouse& house) const;

    // Diablo-скрытие по ПЕРЕКРЫТИЮ (ревью 3.1): для каждой стены/крыши —
    // пересечение луча hero→camera с OBB (slab-test в локальных осях
    // стены). Стена ПЕРЕКРЫВАЕТ героя → hidden=true. Вызов каждый
    // fixed-шаг (камера статична по азимуту, но герой движется).
    // Возвращает число скрытых стен (диагностика/тесты).
    int update_occlusion(const glm::vec3& hero_pos, const glm::vec3& camera_pos);

    // Сброс скрытия (App --no-hide: A/B-верификация скриншотами).
    void clear_occlusion();

    // Доступ (const) для рендера/физики/тестов.
    const std::string& name() const { return name_; }
    float ground_half() const { return ground_half_; }
    const std::vector<ZoneProp>& props() const { return props_; }
    // Этап 7: точки лута — LootPoint (категория/пул/роллы для LootRun);
    // рендер рисует их как обычные GLB-пропы по prefab/pos/yaw.
    const std::vector<LootPoint>& loot() const { return loot_; }
    const std::vector<ZoneHouse>& houses() const { return houses_; }
    const std::vector<ZoneSpawn>& spawns() const { return spawns_; }

    // Точка спавна по имени ("player"); nullptr, если нет такой.
    const ZoneSpawn* spawn(const std::string& want_name) const;

private:
    std::string name_ = "zone";
    float ground_half_ = 30.0f;
    std::vector<ZoneProp> props_;
    std::vector<LootPoint> loot_;   // этап 7: интерактивные точки лута
    std::vector<ZoneHouse> houses_;
    std::vector<ZoneSpawn> spawns_;
};

}  // namespace unav
