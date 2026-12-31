// Этап 7, тест лута и инвентаря. Критерии PASS (контрольная точка плана
// §7.2 «stage-7-done», headless-часть):
//   1) splitmix64: reference-векторы (проверены независимо на Python),
//      воспроизводимость, next_int в границах, float01 в [0..1);
//   2) сид прохождения: один и тот же сид → ОДИНАКОВОЕ наполнение точек
//      (главная контрольная точка этапа); разные сиды → разный лут;
//   3) пустые точки: empty=0 → никогда, empty=1 → всегда, empty=0.3 →
//      доля пустых ≈ 30%;
//   4) роллы: не больше rolls предметов, ровно rolls при empty=0;
//   5) редкости: веса 60/30/9/1 (+кламп пустой легендарной корзины);
//   6) гарантия жалости: голод < 30% → доля еды (Паёк) растёт;
//   7) книга рецептов НЕ рандомится: её нет ни в одном пуле;
//   8) инвентарь 6×5: стаки/доливка/переполнение/остаток, взять/положить/
//      свап, руки (экипировка), расходники, сумка открывается крафтом;
//   9) крафт: только при Книге рецептов, ингредиенты изымаются, книга
//      остаётся, при нехватке — ничего не тратится;
//  10) парсинг точек лута из JSON: полные поля, дефолты, отказ от мусора;
//  11) полный цикл: найти (nearest_within) → обыскать (search) →
//      надеть (use → Equipped) → использовать (use → Consumed).
//
// Числа-пороги «статистических» проверок выведены заранее зеркалом
// алгоритма на Python (scripts/loot_reference.py) на тех же сиды — тест
// детерминирован полностью, флуктуаций нет.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "inventory.h"
#include "items.h"
#include "loot.h"
#include "rng.h"
#include "zone.h"

namespace {

constexpr std::uint64_t kSeedA = 20261231ull;
constexpr std::uint64_t kSeedB = 987654321ull;

int g_failures = 0;

void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  ok: %s\n", what);
    } else {
        std::printf("  FAIL: %s\n", what);
        ++g_failures;
    }
}

// ── 1) splitmix64: reference-векторы ───────────────────────────────────────

void test_rng() {
    std::printf("loot_test: rng\n");

    struct Ref {
        std::uint64_t seed;
        std::uint64_t vals[4];
    };
    // Сверено с независимой реализацией на Python (loot_reference.py).
    const Ref refs[] = {
        {0x0ull, {0xe220a8397b1dcdafull, 0x6e789e6aa1b965f4ull,
                  0x06c45d188009454full, 0xf88bb8a8724c81ecull}},
        {0x1ull, {0x910a2dec89025cc1ull, 0xbeeb8da1658eec67ull,
                  0xf893a2eefb32555eull, 0x71c18690ee42c90bull}},
        {0xdeadbeefcafebabeull, {0x0d7d93560d1929d2ull, 0x491dfb740e50d43full,
                                 0x42722bf4473e5e7dull, 0xd6ca8a0790fffc45ull}},
    };
    for (const Ref& r : refs) {
        unav::Rng rng(r.seed);
        bool ok = true;
        for (std::uint64_t v : r.vals) {
            ok = ok && rng.next_u64() == v;
        }
        check(ok, "splitmix64 reference vector");
    }

    // Воспроизводимость: два ГПСЧ одного сида → один поток.
    {
        unav::Rng a(4242), b(4242);
        bool ok = true;
        for (int i = 0; i < 1000; ++i) {
            ok = ok && a.next_u64() == b.next_u64();
        }
        check(ok, "same seed -> same stream");
    }

    // float01 ∈ [0..1).
    {
        unav::Rng rng(777);
        bool ok = true;
        for (int i = 0; i < 10000; ++i) {
            const float f = rng.next_float01();
            ok = ok && f >= 0.0f && f < 1.0f;
        }
        check(ok, "float01 in [0..1)");
    }

    // next_int: всегда в границах, обе границы достижимы.
    {
        unav::Rng rng(9);
        bool ok = true;
        bool lo_hit = false, hi_hit = false;
        for (int i = 0; i < 5000; ++i) {
            const int v = rng.next_int(-3, 3);
            ok = ok && v >= -3 && v <= 3;
            lo_hit = lo_hit || v == -3;
            hi_hit = hi_hit || v == 3;
        }
        check(ok && lo_hit && hi_hit, "next_int bounds are inclusive");
    }

    // Потоки точек: 64 разных, попарно различны (вырожденный сид 0 тоже).
    {
        bool distinct = true;
        std::vector<std::uint64_t> seeds;
        for (std::uint32_t i = 0; i < 64; ++i) {
            const std::uint64_t s = unav::loot_stream_seed(0, i);
            for (std::uint64_t prev : seeds) {
                distinct = distinct && prev != s;
            }
            seeds.push_back(s);
        }
        check(distinct, "loot streams pairwise distinct (seed 0)");
    }
}

// ── 2–6) лут: сиды, пусто, роллы, редкости, жалость ───────────────────────

std::vector<unav::LootPoint> make_points(int n, int rolls, float empty,
                                          unav::LootPool pool) {
    std::vector<unav::LootPoint> pts(static_cast<std::size_t>(n));
    for (auto& p : pts) {
        p.rolls = rolls;
        p.empty_chance = empty;
        p.pool = pool;
        p.category = unav::LootCategory::Container;
    }
    return pts;
}

// Прогон N точек: возвращает «конкатенацию» содержимого.
std::vector<unav::ItemStack> roll_all(std::vector<unav::LootPoint>& pts,
                                      std::uint64_t seed, float hunger) {
    const unav::LootContext ctx{hunger};
    std::vector<unav::ItemStack> all;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        unav::LootTable::ensure_rolled(pts[i], seed,
                                       static_cast<std::uint32_t>(i), ctx);
        for (const unav::ItemStack& st : pts[i].contents) {
            all.push_back(st);
        }
    }
    return all;
}

void test_loot_determinism() {
    std::printf("loot_test: seed determinism\n");

    // Один сид → одинаковое наполнение (контрольная точка этапа).
    {
        auto a = make_points(50, 4, 0.3f, unav::LootPool::Village);
        auto b = make_points(50, 4, 0.3f, unav::LootPool::Village);
        const auto la = roll_all(a, kSeedA, 1.0f);
        const auto lb = roll_all(b, kSeedA, 1.0f);
        bool ok = la.size() == lb.size();
        if (ok) {
            for (std::size_t i = 0; i < la.size(); ++i) {
                ok = ok && la[i].item == lb[i].item && la[i].count == lb[i].count;
            }
        }
        check(ok, "same seed -> identical loot");
    }

    // Разные сиды → разный лут (48/50 на этом сиде; порог с запасом).
    {
        auto a = make_points(50, 4, 0.3f, unav::LootPool::Village);
        auto b = make_points(50, 4, 0.3f, unav::LootPool::Village);
        int differ = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            unav::LootContext ctx{1.0f};
            unav::LootTable::ensure_rolled(a[i], kSeedA,
                                           static_cast<std::uint32_t>(i), ctx);
            unav::LootTable::ensure_rolled(b[i], kSeedB,
                                           static_cast<std::uint32_t>(i), ctx);
            if (a[i].contents != b[i].contents) {
                ++differ;
            }
        }
        check(differ >= 10, "different seeds -> different loot");
    }

    // Идемпотентность: повторный ensure_rolled не меняет содержимое.
    {
        auto pts = make_points(10, 3, 0.3f, unav::LootPool::Village);
        roll_all(pts, kSeedA, 1.0f);
        const auto before = roll_all(pts, kSeedA, 1.0f);   // роллим «поверх»
        auto fresh = make_points(10, 3, 0.3f, unav::LootPool::Village);
        const auto fresh_contents = roll_all(fresh, kSeedA, 1.0f);
        check(before == fresh_contents, "ensure_rolled is idempotent");
    }
}

void test_loot_empty_and_rolls() {
    std::printf("loot_test: empty chance and roll counts\n");

    // empty=0 → никогда не пусто; ровно rolls предметов.
    {
        auto pts = make_points(200, 3, 0.0f, unav::LootPool::Village);
        const auto all = roll_all(pts, kSeedA, 1.0f);
        int nonempty = 0, items = 0;
        for (const auto& p : pts) {
            nonempty += p.contents.empty() ? 0 : 1;
            for (const auto& st : p.contents) {
                items += st.count;
            }
        }
        check(nonempty == 200, "empty=0 -> never empty");
        check(items == 200 * 3, "rolls=3 -> exactly 3 items per point");
    }

    // empty=1 → всегда пусто.
    {
        auto pts = make_points(100, 3, 1.0f, unav::LootPool::Village);
        roll_all(pts, kSeedA, 1.0f);
        bool all_empty = true;
        for (const auto& p : pts) {
            all_empty = all_empty && p.contents.empty();
        }
        check(all_empty, "empty=1 -> always empty");
    }

    // empty=0.3 → доля пустых ≈ 30% (на этом сиде 0.296; порог с запасом).
    {
        auto pts = make_points(2000, 2, 0.3f, unav::LootPool::Village);
        roll_all(pts, kSeedA, 1.0f);
        int empty_n = 0;
        for (const auto& p : pts) {
            empty_n += p.contents.empty() ? 1 : 0;
        }
        check(empty_n >= 500 && empty_n <= 700,
              "empty=0.3 -> ~30% empty points");
    }

    // rolls=1 → максимум 1 предмет.
    {
        auto pts = make_points(200, 1, 0.0f, unav::LootPool::Village);
        roll_all(pts, kSeedA, 1.0f);
        bool ok = true;
        for (const auto& p : pts) {
            int n = 0;
            for (const auto& st : p.contents) {
                n += st.count;
            }
            ok = ok && n <= 1;
        }
        check(ok, "rolls=1 -> at most 1 item");
    }
}

void test_loot_rarity_weights() {
    std::printf("loot_test: rarity weights 60/30/9/1\n");

    // Гистограмма по 2000 точек × 4 ролла (empty=0) — 8000 предметов.
    // Ожидание: common 0.60, uncommon 0.30, rare 0.09+кламп 0.01 = 0.10.
    {
        auto pts = make_points(2000, 4, 0.0f, unav::LootPool::Village);
        const auto all = roll_all(pts, kSeedA, 1.0f);
        int hist[4] = {0, 0, 0, 0};
        int total = 0;
        for (const unav::ItemStack& st : all) {
            const int r = static_cast<int>(unav::item_def(st.item).rarity);
            hist[r] += st.count;
            total += st.count;
        }
        check(total == 8000, "2000x4 rolls -> 8000 items");
        const float common = static_cast<float>(hist[0]) / total;
        const float uncommon = static_cast<float>(hist[1]) / total;
        const float rare = static_cast<float>(hist[2]) / total;
        check(common > 0.55f && common < 0.65f, "common ~ 60%");
        check(uncommon > 0.25f && uncommon < 0.35f, "uncommon ~ 30%");
        check(rare > 0.05f && rare < 0.15f, "rare ~ 10% (9 + кламп легендарки)");
    }

    // Книга рецептов не рандомится: её нет ни в одном пуле/корзине.
    {
        bool found = unav::LootTable::item_in_any_pool(unav::ItemId::SkillBook);
        for (int p = 0; p < 2; ++p) {
            for (int r = 0; r < 4; ++r) {
                for (unav::ItemId it : unav::LootTable::pool_items(
                         static_cast<unav::LootPool>(p),
                         static_cast<unav::ItemRarity>(r))) {
                    found = found || it == unav::ItemId::SkillBook;
                }
            }
        }
        check(!found, "SkillBook never appears in loot pools");
    }
}

void test_loot_pity() {
    std::printf("loot_test: pity (hunger < 30% doubles food weight)\n");

    // Тот же сид: голодный ролл даёт больше еды, сытый — меньше.
    // Ожидание на этом сиде: 1212 → 1923 (Python-зеркало).
    {
        auto normal = make_points(2000, 4, 0.0f, unav::LootPool::Village);
        auto hungry = make_points(2000, 4, 0.0f, unav::LootPool::Village);
        int food_normal = 0, food_pity = 0;
        for (const unav::ItemStack& st : roll_all(normal, kSeedA, 1.0f)) {
            food_normal += st.item == unav::ItemId::Ration ? st.count : 0;
        }
        for (const unav::ItemStack& st : roll_all(hungry, kSeedA, 0.2f)) {
            food_pity += st.item == unav::ItemId::Ration ? st.count : 0;
        }
        check(food_pity > food_normal * 1.3f, "pity: food share grows");
        check(food_normal > 800, "normal food share ~ 15% baseline");
    }
}

// ── 8–9) инвентарь и крафт ─────────────────────────────────────────────────

unav::SlotRef grid(int i) { return unav::SlotRef{unav::InvArea::Grid, i}; }
unav::SlotRef hand(int i) { return unav::SlotRef{unav::InvArea::Hands, i}; }
unav::SlotRef bag() { return unav::SlotRef{unav::InvArea::Bag, 0}; }

void test_inventory() {
    std::printf("loot_test: inventory grid 6x5\n");

    check(unav::kInvGridW == 6 && unav::kInvGridH == 5, "grid is 6x5");
    check(unav::kInvHandSlots == 2, "two hand slots");

    unav::Inventory inv;

    // Стаки: 3+4 пайков (стак 5) → 5 в одной ячейке, 2 во второй.
    {
        unav::ItemStack st{unav::ItemId::Ration, 3};
        check(inv.add(st) && st.empty(), "add: first stack fully placed");
        st = unav::ItemStack{unav::ItemId::Ration, 4};
        check(inv.add(st) && st.empty(), "add: second stack fully placed");
        check(inv.slot(grid(0)).count == 5, "stack fills to max (5)");
        check(inv.slot(grid(1)).count == 2, "remainder spills to next cell");
        check(inv.used_grid_slots() == 2, "two cells used");
    }

    // Переполнение: 30 ячеек × 10 костей = 300 костей максимум; 301-я не лезет.
    {
        unav::Inventory big;
        unav::ItemStack bones{unav::ItemId::Bone, 300};
        check(big.add(bones) && bones.empty(), "300 bones fit exactly");
        bones = unav::ItemStack{unav::ItemId::Bone, 1};
        check(!big.add(bones) && bones.count == 1,
              "301st bone does not fit, remainder returned");
    }

    // Взять/положить: доливка того же предмета; свап разных.
    {
        unav::Inventory x;
        unav::ItemStack st{unav::ItemId::Stick, 3};
        x.add(st);
        auto taken = x.take(grid(0));
        check(taken.item == unav::ItemId::Stick && taken.count == 3,
              "take removes the whole stack");
        check(x.slot(grid(0)).empty(), "cell is empty after take");
        unav::ItemStack rags{unav::ItemId::Rag, 2};
        x.put(grid(0), rags);   // положили тряпки
        unav::ItemStack sticks{unav::ItemId::Stick, 4};
        check(!x.put(grid(0), sticks) || sticks.valid(),
              "put into occupied cell swaps or leaves remainder");
        // После свапа: в ячейке палки, в io (рука мыши) — тряпки.
        check(x.slot(grid(0)).item == unav::ItemId::Stick,
              "swap: cell now holds the new item");
    }

    // Руки: факел в сетке → ПКМ → рука 0; дубина → рука 1; из руки →
    // обратно в сетку; обе руки заняты → NoSpace.
    {
        unav::Inventory x;
        unav::ItemStack torch{unav::ItemId::Torch, 1};
        unav::ItemStack club{unav::ItemId::Club, 1};
        x.add(torch);   // grid0
        x.add(club);    // grid1
        check(x.use(grid(0)) == unav::Inventory::UseResult::Equipped,
              "torch equips to a hand");
        check(x.slot(hand(0)).item == unav::ItemId::Torch, "torch in hand 0");
        check(x.use(grid(1)) == unav::Inventory::UseResult::Equipped,
              "club equips to the other hand");
        check(x.slot(hand(1)).item == unav::ItemId::Club, "club in hand 1");
        check(x.use(hand(1)) == unav::Inventory::UseResult::Unequipped,
              "unequip from hand to grid");
        check(x.slot(grid(0)).item == unav::ItemId::Club,
              "club back in the grid");
        // Обе руки заняты → третье оружие не экипируется.
        unav::ItemStack knife{unav::ItemId::Knife, 1};
        x.add(knife);   // grid1 (grid0 занят дубиной)
        check(x.use(grid(1)) == unav::Inventory::UseResult::Equipped,
              "knife equips to the free hand");
        check(x.slot(hand(1)).item == unav::ItemId::Knife, "knife in hand 1");
        unav::ItemStack club2{unav::ItemId::Club, 1};
        x.add(club2);   // grid1 снова свободен
        check(x.use(grid(1)) == unav::Inventory::UseResult::NoSpace,
              "both hands busy -> NoSpace");
    }

    // Расходник: паёк съедается поштучно, ячейка пустеет.
    {
        unav::Inventory x;
        unav::ItemStack st{unav::ItemId::Ration, 2};
        x.add(st);
        check(x.use(grid(0)) == unav::Inventory::UseResult::Consumed,
              "ration consumed");
        check(x.slot(grid(0)).count == 1, "one ration left");
        check(x.use(grid(0)) == unav::Inventory::UseResult::Consumed,
              "second ration consumed");
        check(x.slot(grid(0)).empty(), "cell empty after last use");
    }
}

void test_inventory_not_usable() {
    unav::Inventory x;
    unav::ItemStack book{unav::ItemId::SkillBook, 1};
    unav::ItemStack rope{unav::ItemId::Rope, 1};
    x.add(book);
    x.add(rope);
    check(x.use(grid(0)) == unav::Inventory::UseResult::NotUsable,
          "book is not usable");
    check(x.use(grid(1)) == unav::Inventory::UseResult::NotUsable,
          "materials are not usable");
}

void test_craft() {
    std::printf("loot_test: crafting (book-gated)\n");

    // Без книги: факел не крафтится, материалы целы.
    {
        unav::Inventory x;
        unav::ItemStack stick{unav::ItemId::Stick, 1};
        unav::ItemStack rag{unav::ItemId::Rag, 1};
        x.add(stick);
        x.add(rag);
        check(!x.craft(unav::ItemId::Torch), "no book -> no craft");
        check(x.count(unav::ItemId::Stick) == 1 && x.count(unav::ItemId::Rag) == 1,
              "materials untouched on failed craft");
    }

    // С книгой: факел = палка + тряпка; книга остаётся.
    {
        unav::Inventory x;
        unav::ItemStack book{unav::ItemId::SkillBook, 1};
        unav::ItemStack stick{unav::ItemId::Stick, 2};
        unav::ItemStack rag{unav::ItemId::Rag, 1};
        x.add(book);
        x.add(stick);
        x.add(rag);
        check(x.craft(unav::ItemId::Torch), "torch crafted from book");
        check(x.count(unav::ItemId::Torch) == 1, "torch added");
        check(x.count(unav::ItemId::Stick) == 1, "one stick consumed");
        check(x.count(unav::ItemId::Rag) == 0, "rag consumed");
        check(x.count(unav::ItemId::SkillBook) == 1, "book stays");
    }

    // Сумка: кожа ×2 + верёвка; слот Bag открывается.
    {
        unav::Inventory x;
        unav::ItemStack book{unav::ItemId::SkillBook, 1};
        unav::ItemStack leather{unav::ItemId::Leather, 2};
        unav::ItemStack rope{unav::ItemId::Rope, 1};
        x.add(book);
        x.add(leather);
        x.add(rope);
        check(!x.slot_exists(bag()), "bag slot locked before craft");
        check(x.craft(unav::ItemId::None), "bag crafted");
        check(x.bag_unlocked(), "bag slot unlocked");
        check(x.slot_exists(bag()), "bag slot exists");
        // В сумку можно класть.
        unav::ItemStack bones{unav::ItemId::Bone, 3};
        check(x.put(bag(), bones) && bones.empty(), "items can go into the bag");
    }

    // Не хватает ингредиентов — ничего не тратится.
    {
        unav::Inventory x;
        unav::ItemStack book{unav::ItemId::SkillBook, 1};
        unav::ItemStack rag{unav::ItemId::Rag, 1};
        x.add(book);
        x.add(rag);
        check(!x.craft(unav::ItemId::Torch), "missing stick -> no craft");
        check(x.count(unav::ItemId::Rag) == 1, "rag untouched");
    }
}

// ── 10) парсинг точек лута из JSON ─────────────────────────────────────────

void write_file(const std::filesystem::path& p, const char* text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
}

void test_zone_loot_parse(const std::filesystem::path& dir) {
    std::printf("loot_test: zone loot parsing\n");

    // Полная запись + legacy-запись без опциональных полей.
    {
        const std::filesystem::path p = dir / "zone_loot_ok.json";
        write_file(p, R"JSON({
            "name": "lootmini",
            "ground": {"half": 10},
            "loot": [
              {"prefab": "chestA", "pos": [1,0,2], "yaw": 5,
               "category": "stash", "pool": "forest",
               "rolls": 4, "empty": 0.4},
              {"prefab": "oldChest", "pos": [3,0,4]}
            ],
            "spawns": [{"name": "player", "pos": [0,4,0]}]
        })JSON");
        auto zone = unav::Zone::load(p);
        check(zone != nullptr, "zone with loot parses");
        if (zone != nullptr) {
            check(zone->loot().size() == 2, "two loot points parsed");
            const unav::LootPoint& a = zone->loot()[0];
            check(a.prefab == "chestA" && a.category == unav::LootCategory::Stash
                      && a.pool == unav::LootPool::Forest
                      && a.rolls == 4 && std::abs(a.empty_chance - 0.4f) < 1e-6,
                  "full loot fields parsed");
            const unav::LootPoint& b = zone->loot()[1];
            check(b.category == unav::LootCategory::Container
                      && b.pool == unav::LootPool::Village
                      && b.rolls == 2 && std::abs(b.empty_chance - 0.3f) < 1e-6,
                  "legacy loot entry gets defaults");
            check(!b.rolled && !b.searched && b.contents.empty(),
                  "fresh point has no state");
        }
        std::filesystem::remove(p);
    }

    // Мусорные поля → зона отвергается целиком.
    struct Bad {
        const char* name;
        const char* json;
    };
    const Bad bads[] = {
        {"bad category", "{\"loot\":[{\"prefab\":\"c\",\"pos\":[0,0,0],\"category\":\"junk\"}]}"},
        {"bad pool", "{\"loot\":[{\"prefab\":\"c\",\"pos\":[0,0,0],\"pool\":\"moon\"}]}"},
        {"rolls out of range", "{\"loot\":[{\"prefab\":\"c\",\"pos\":[0,0,0],\"rolls\":9}]}"},
        {"empty out of range", "{\"loot\":[{\"prefab\":\"c\",\"pos\":[0,0,0],\"empty\":1.5}]}"},
        {"missing pos", "{\"loot\":[{\"prefab\":\"c\"}]}"},
    };
    for (const Bad& b : bads) {
        const std::filesystem::path p = dir / "zone_loot_bad.json";
        write_file(p, b.json);
        check(unav::Zone::load(p) == nullptr, b.name);
        std::filesystem::remove(p);
    }
}

// ── 11) LootRun + полный цикл ──────────────────────────────────────────────

void test_loot_run() {
    std::printf("loot_test: loot run search + full cycle\n");

    // Поиск: ближайшая точка в радиусе, отсекая уже ограбленные.
    {
        unav::LootRun run;
        std::vector<unav::LootPoint> pts(3);
        pts[0].prefab = "far";
        pts[0].pos = glm::vec3(20.0f, 0.0f, 0.0f);
        pts[1].prefab = "near";
        pts[1].pos = glm::vec3(1.0f, 0.0f, 0.0f);
        pts[2].prefab = "mid";
        pts[2].pos = glm::vec3(5.0f, 0.0f, 0.0f);
        run.init(pts);
        check(run.nearest_within(glm::vec3(0.0f), 2.0f) == 1,
              "nearest point within radius");
        check(run.nearest_within(glm::vec3(0.0f), 0.5f) == -1,
              "nothing within tiny radius");
        check(run.nearest_within(glm::vec3(0.0f), 100.0f) == 1,
              "nearest wins over farther points");
    }

    // Обыск: перенос в инвентарь; переполнение → остаток в точке; второй
    // обыск добирает остаток, роллов больше НЕТ (содержимое стабильно).
    {
        unav::LootRun run;
        std::vector<unav::LootPoint> pts(1);
        pts[0].prefab = "chest";
        pts[0].pos = glm::vec3(0.0f);
        pts[0].rolls = 4;
        pts[0].empty_chance = 0.0f;
        run.init(pts);

        const unav::LootContext ctx{1.0f};
        // Ролл без переноса: содержимое непусто и стабильно.
        unav::LootTable::ensure_rolled(run.point(0), kSeedA, 0, ctx);
        check(!run.point(0).contents.empty(), "point had loot (rolled)");
        const auto rolled_contents = run.point(0).contents;

        // Инвентарь «полон»: 300 костей занимают всю сетку. Обыск не
        // уносит ничего — остаток остаётся в точке.
        unav::Inventory full;
        unav::ItemStack bones{unav::ItemId::Bone, 300};
        full.add(bones);
        run.search(0, kSeedA, ctx, full);
        check(run.point(0).searched, "point marked searched");
        check(run.point(0).contents == rolled_contents,
              "full inventory: loot stays in the point");
        check(run.nearest_within(glm::vec3(0.0f), 2.0f) == 0,
              "point with leftovers stays interactable");

        // Свободный инвентарь забирает остаток; точка пуста навсегда.
        unav::Inventory inv;
        run.search(0, kSeedA, ctx, inv);
        check(run.point(0).contents.empty(),
              "free inventory takes the remainder");
        check(run.nearest_within(glm::vec3(0.0f), 2.0f) == -1,
              "emptied point no longer interactable");
    }

    // ПОЛНЫЙ ЦИКЛ (контрольная точка плана): найти → обыскать → надеть →
    // использовать. «Найти/обыскать» — точка с rolls=2, empty=0: ровно 2
    // предмета уходят в инвентарь. «Надеть» — факел в руку. «Использовать» —
    // паёк съедается.
    {
        unav::LootRun run;
        std::vector<unav::LootPoint> pts(1);
        pts[0].prefab = "chest";
        pts[0].pos = glm::vec3(1.2f, 0.0f, 0.0f);
        pts[0].rolls = 2;
        pts[0].empty_chance = 0.0f;
        run.init(pts);

        // НАЙТИ.
        const int idx = run.nearest_within(glm::vec3(0.0f), 2.0f);
        check(idx == 0, "cycle: found a loot point");

        unav::Inventory inv;
        const unav::LootContext ctx{1.0f};
        // ОБЫСКАТЬ.
        run.search(static_cast<std::size_t>(idx), kSeedA, ctx, inv);
        int got = 0;
        for (int i = 0; i < unav::kInvGridSlots; ++i) {
            if (inv.slot(grid(i)).valid()) {
                got += inv.slot(grid(i)).count;
            }
        }
        check(got == 2, "cycle: searched, exactly 2 items transferred");

        // НАДЕТЬ: скрафтить факел (книга + палка + тряпка) и взять в руку.
        unav::ItemStack book{unav::ItemId::SkillBook, 1};
        unav::ItemStack stick{unav::ItemId::Stick, 1};
        unav::ItemStack rag{unav::ItemId::Rag, 1};
        inv.add(book);
        inv.add(stick);
        inv.add(rag);
        check(inv.craft(unav::ItemId::Torch), "cycle: crafted a torch");
        // Факел лёг не в занятые первые ячейки — ищем его.
        int torch_cell = -1;
        for (int i = 0; i < unav::kInvGridSlots; ++i) {
            if (inv.slot(grid(i)).item == unav::ItemId::Torch) {
                torch_cell = i;
            }
        }
        check(torch_cell >= 0, "cycle: torch is in the grid");
        check(inv.use(grid(torch_cell)) == unav::Inventory::UseResult::Equipped,
              "cycle: equipped the torch");
        check(inv.slot(hand(0)).item == unav::ItemId::Torch, "cycle: torch in hand");

        // ИСПОЛЬЗОВАТЬ: паёк.
        unav::ItemStack ration{unav::ItemId::Ration, 1};
        inv.add(ration);
        int ration_cell = -1;
        for (int i = 0; i < unav::kInvGridSlots; ++i) {
            if (inv.slot(grid(i)).item == unav::ItemId::Ration) {
                ration_cell = i;
            }
        }
        check(ration_cell >= 0, "cycle: ration is in the grid");
        check(inv.use(grid(ration_cell)) == unav::Inventory::UseResult::Consumed,
              "cycle: consumed the ration");
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "loot_test: usage: loot_test <tests-dir>\n");
        return 2;
    }
    const std::filesystem::path dir = argv[1];
    if (!std::filesystem::exists(dir)) {
        std::fprintf(stderr, "loot_test: tests dir not found: %s\n", argv[1]);
        return 2;
    }

    test_rng();
    test_loot_determinism();
    test_loot_empty_and_rolls();
    test_loot_rarity_weights();
    test_loot_pity();
    test_inventory();
    test_inventory_not_usable();
    test_craft();
    test_zone_loot_parse(dir);
    test_loot_run();

    if (g_failures == 0) {
        std::printf("loot_test: PASS\n");
        return 0;
    }
    std::printf("loot_test: FAIL (%d)\n", g_failures);
    return 1;
}
