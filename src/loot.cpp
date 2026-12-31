// Этап 7: точки лута. Алгоритм ролла (порядок вызовов Rng ФИКСИРОВАН, чтобы
// сид однозначно определял наполнение):
//   1 бросок  — пусто ли (empty_chance);
//   на каждый из rolls бросков:
//     1 бросок — корзина редкости (веса 60/30/9/1, % 100);
//     1 бросок — предмет в корзине (равные веса; еда ×2 при жалости).
// Кламп пустой легендарной корзины вниз НЕ меняет числа бросков.

#include "loot.h"

#include <cmath>
#include <cstdio>

#include "rng.h"

namespace unav {

namespace {

// Веса корзин редкости из плана §7.2: 60/30/9/1.
constexpr int kRarityWeights[static_cast<int>(ItemRarity::Count)] = {60, 30, 9, 1};
constexpr int kRarityTotal = 60 + 30 + 9 + 1;

// Ассортимент MVP. Легендарная корзина пуста (кольца/амулеты — пост-MVP
// по GDD): бросок клампится вниз до редкой.
const std::vector<ItemId> kEmptyBasket{};

const std::vector<ItemId> kBaskets[2][4] = {
    // Village
    {
        {ItemId::Ration, ItemId::Stick, ItemId::Rag, ItemId::Bone},
        {ItemId::Bandage, ItemId::Rope, ItemId::Leather, ItemId::Torch},
        {ItemId::Club, ItemId::Knife},
        kEmptyBasket,
    },
    // Forest (Угодья)
    {
        {ItemId::Stick, ItemId::Rag, ItemId::Bone, ItemId::Ration},
        {ItemId::Torch, ItemId::Rope, ItemId::Leather, ItemId::Bandage},
        {ItemId::Club, ItemId::Knife},
        kEmptyBasket,
    },
};

constexpr int kPoolCount = 2;

int pool_index(LootPool p) { return static_cast<int>(p); }

}  // namespace

// ── Имена категорий/пулов (JSON) ───────────────────────────────────────────

bool parse_loot_category(const std::string& s, LootCategory* out) {
    if (s == "container") *out = LootCategory::Container;
    else if (s == "stash") *out = LootCategory::Stash;
    else if (s == "corpse") *out = LootCategory::Corpse;
    else return false;
    return true;
}

bool parse_loot_pool(const std::string& s, LootPool* out) {
    if (s == "village") *out = LootPool::Village;
    else if (s == "forest") *out = LootPool::Forest;
    else return false;
    return true;
}

const char* loot_category_name(LootCategory c) {
    switch (c) {
        case LootCategory::Container: return "container";
        case LootCategory::Stash: return "stash";
        case LootCategory::Corpse: return "corpse";
    }
    return "?";
}

const char* loot_pool_name(LootPool p) {
    switch (p) {
        case LootPool::Village: return "village";
        case LootPool::Forest: return "forest";
    }
    return "?";
}

// ── Таблицы ────────────────────────────────────────────────────────────────

const std::vector<ItemId>& LootTable::pool_items(LootPool pool, ItemRarity r) {
    if (pool_index(pool) >= kPoolCount ||
        static_cast<int>(r) >= static_cast<int>(ItemRarity::Count)) {
        return kEmptyBasket;
    }
    return kBaskets[pool_index(pool)][static_cast<int>(r)];
}

int LootTable::rarity_weight(ItemRarity r) {
    const int i = static_cast<int>(r);
    if (i < 0 || i >= static_cast<int>(ItemRarity::Count)) {
        return 0;
    }
    return kRarityWeights[i];
}

bool LootTable::item_in_any_pool(ItemId id) {
    for (int p = 0; p < kPoolCount; ++p) {
        for (int r = 0; r < static_cast<int>(ItemRarity::Count); ++r) {
            for (ItemId it : kBaskets[p][r]) {
                if (it == id) {
                    return true;
                }
            }
        }
    }
    return false;
}

// ── Ролл содержимого точки ─────────────────────────────────────────────────

void LootTable::ensure_rolled(LootPoint& point, std::uint64_t run_seed,
                             std::uint32_t point_index, const LootContext& ctx) {
    if (point.rolled) {
        return;   // идемпотентность: содержимое генерится ОДИН раз
    }
    point.rolled = true;
    point.contents.clear();

    Rng rng(loot_stream_seed(run_seed, point_index));

    // Пустая точка: «шанс пусто 20–40%» из плана.
    if (rng.next_float01() < point.empty_chance) {
        return;
    }

    const bool pity = ctx.hunger < 0.3f;   // гарантия жалости (упрощённо)
    for (int roll = 0; roll < point.rolls; ++roll) {
        // Корзина редкости: бросок % общий вес (100).
        int basket = static_cast<int>(rng.next_u64() % kRarityTotal);
        int rarity = 0;
        while (rarity + 1 < static_cast<int>(ItemRarity::Count) &&
               basket >= kRarityWeights[rarity]) {
            basket -= kRarityWeights[rarity];
            ++rarity;
        }
        // Легендарная корзина пуста в MVP — кламп вниз до непустой.
        // Число израсходованных вызовов Rng не меняется (это разбор
        // уже сделанного броска), детерминизм сохранён.
        while (pool_items(point.pool, static_cast<ItemRarity>(rarity)).empty() &&
               rarity > 0) {
            --rarity;
        }
        const std::vector<ItemId>& basket_items =
            pool_items(point.pool, static_cast<ItemRarity>(rarity));
        if (basket_items.empty()) {
            continue;   // страховка: пустая корзина — ролл потерян
        }
        // Предмет в корзине: равные веса, Паёк весит ×2 при жалости.
        // (Единственный предмет с весом 2 — «вес еды в пуле удваивается».)
        int total = 0;
        for (ItemId it : basket_items) {
            total += (pity && it == ItemId::Ration) ? 2 : 1;
        }
        int pick = static_cast<int>(rng.next_u64() % total);
        ItemId chosen = basket_items.back();
        for (ItemId it : basket_items) {
            const int w = (pity && it == ItemId::Ration) ? 2 : 1;
            if (pick < w) {
                chosen = it;
                break;
            }
            pick -= w;
        }
        point.contents.push_back(ItemStack{chosen, 1});
    }

    // Одинаковые предметы подряд (особенно при жалобе — еда) → стаки.
    std::vector<ItemStack> merged;
    for (const ItemStack& st : point.contents) {
        if (!merged.empty() && merged.back().item == st.item &&
            merged.back().count < item_def(st.item).max_stack) {
            merged.back().count += st.count;
        } else {
            merged.push_back(st);
        }
    }
    point.contents = merged;
}

// ── Прогон (состояние точек) ────────────────────────────────────────────────

void LootRun::init(const std::vector<LootPoint>& zone_points) {
    points_ = zone_points;
}

int LootRun::search(std::size_t point_index, std::uint64_t run_seed,
                    const LootContext& ctx, Inventory& inv) {
    if (point_index >= points_.size()) {
        return 0;
    }
    LootPoint& p = points_[point_index];
    LootTable::ensure_rolled(p, run_seed,
                             static_cast<std::uint32_t>(point_index), ctx);
    p.searched = true;   // обыскана — новых роллов не будет никогда

    int moved = 0;
    for (std::size_t i = 0; i < p.contents.size(); ++i) {
        ItemStack st = p.contents[i];
        if (st.empty()) {
            continue;
        }
        const bool all_in = inv.add(st);
        p.contents[i] = st;   // остаток (count > 0) остаётся в точке
        if (all_in) {
            ++moved;
        }
        if (!all_in && st.empty()) {
            ++moved;   // вошло частично, но хвост 0 — тоже перенос
        }
    }
    // Сжать: убрать пустые стеки из остатка.
    std::vector<ItemStack> left;
    for (const ItemStack& st : p.contents) {
        if (st.valid()) {
            left.push_back(st);
        }
    }
    p.contents = left;
    return moved;
}

int LootRun::nearest_within(const glm::vec3& hero_pos, float radius) const {
    int best = -1;
    float best_d2 = radius * radius;
    for (std::size_t i = 0; i < points_.size(); ++i) {
        const LootPoint& p = points_[i];
        // Нечего обыскивать: уже обыскана И остатка нет.
        if (p.searched && p.contents.empty()) {
            continue;
        }
        const float dx = p.pos.x - hero_pos.x;
        const float dz = p.pos.z - hero_pos.z;
        const float d2 = dx * dx + dz * dz;
        if (d2 <= best_d2) {
            best_d2 = d2;
            best = static_cast<int>(i);
        }
    }
    return best;
}

}  // namespace unav
