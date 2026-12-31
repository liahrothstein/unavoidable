#pragma once
// Этап 7: точки лута (план §7.2). Модель Long Dark из GDD: мир фиксирован,
// наполнение детерминированно выводится из сида прохождения.
//
// Точка лута в JSON зоны: {prefab, pos, yaw, category, pool, rolls, empty}.
// Категория — контейнер/тайник/труп; пул — какой зоне принадлежит ассортимент;
// rolls 1..4; empty — шанс пустой точки (0..1, план: 20–40%).
//
// Ролл: независимый поток на точку (loot_stream_seed: сид+индекс), пусто по
// empty-шансу, затем rolls бросков: редкость весами 60/30/9/1 (легендарная
// корзина в MVP пуста — бросок клампится вниз), предмет внутри корзины —
// равными весами. «Гарантия жалости» (вопрос «h» GDD, упрощённо): при
// голоде ниже 30% вес еды (Паёк) в корзине удваивается.
//
// Обыск: ролл (идемпотентен — содержимое генерится один раз), перенос в
// инвентарь, точка помечается searched. Не влезшее остаётся в точке
// (E повторно доберёт остаток, роллов уже не будет — «точка обыскана —
// пуста навсегда» в части НОВЫХ роллов).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "inventory.h"
#include "items.h"

namespace unav {

// Категория точки: контейнер (сундук/бочки), тайник (подвалы, тайники
// под корнями), труп (павший искатель приключений).
enum class LootCategory : std::uint8_t { Container = 0, Stash, Corpse };

// Пул ассортимента: деревня/угодья (лес). Подземелья/шахты добавит
// контент этапа 9 — модель уже готова.
enum class LootPool : std::uint8_t { Village = 0, Forest };

// Парсинг имён из JSON; false — незнакомое имя (ошибка зоны).
bool parse_loot_category(const std::string& s, LootCategory* out);
bool parse_loot_pool(const std::string& s, LootPool* out);
const char* loot_category_name(LootCategory c);
const char* loot_pool_name(LootPool p);

// Контекст ролла: единственный «живой» вход — голод игрока (1 = сыт,
// 0 = при смерти). hunger < 0.3 → жалость: вес еды ×2.
struct LootContext {
    float hunger = 1.0f;
};

// Одна точка лута: данные зоны + состояние прогона.
struct LootPoint {
    // ── из zone JSON ──
    std::string prefab;         // визуал (GLB из assets/models)
    glm::vec3 pos{0.0f};
    float yaw = 0.0f;
    LootCategory category = LootCategory::Container;
    LootPool pool = LootPool::Village;
    int rolls = 2;              // 1..4 броска
    float empty_chance = 0.3f;  // шанс «пусто»

    // ── состояние прогона (в сейв этапа 8) ──
    bool rolled = false;        // содержимое уже сгенерировано
    bool searched = false;      // игрок обыскал (навсегда)
    std::vector<ItemStack> contents;
};

// Таблицы лута (пулы → корзины редкости → предметы).
class LootTable {
public:
    // Сгенерить содержимое точки (если ещё не). Детерминировано:
    // run_seed + index. Идемпотентно.
    static void ensure_rolled(LootPoint& point, std::uint64_t run_seed,
                              std::uint32_t point_index,
                              const LootContext& ctx);

    // Предметы пула в корзине редкости (тесты/диагностика).
    static const std::vector<ItemId>& pool_items(LootPool pool,
                                                  ItemRarity rarity);

    // Вес корзины редкости (60/30/9/1 из плана §7.2).
    static int rarity_weight(ItemRarity r);

    // Книга рецептов — hand-crafted: её нет ни в одном пуле (тест).
    static bool item_in_any_pool(ItemId id);
};

// Состояние всех точек зоны на прогон: App копирует сюда данные зоны
// (зона остаётся чистыми данными), а LootRun ведёт rolled/searched.
class LootRun {
public:
    LootRun() = default;

    // Взять точки из зоны (после Zone::load).
    void init(const std::vector<LootPoint>& zone_points);

    std::size_t size() const { return points_.size(); }
    const LootPoint& point(std::size_t i) const { return points_[i]; }
    LootPoint& point(std::size_t i) { return points_[i]; }

    // Обыск точки: ролл (если надо) + перенос в инвентарь; остаток
    // (не влезшее) остаётся в точке. Возвращает число перенесённых стеков.
    // Повторный обыск = попытка забрать остаток: новых роллов НЕ будет.
    int search(std::size_t point_index, std::uint64_t run_seed,
              const LootContext& ctx, Inventory& inv);

    // Ближайшая точка в радиусе radius по XZ (обыскать есть что: не
    // обыскана ИЛИ есть остаток). −1 — нет такой.
    int nearest_within(const glm::vec3& hero_pos, float radius) const;

private:
    std::vector<LootPoint> points_;
};

}  // namespace unav
