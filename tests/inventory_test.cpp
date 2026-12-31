// Этап 7, тест инвентаря (критерии «stage-7-done», headless-часть):
//   1) add: автостек в существующие стеки → остаток в новую ячейку;
//      полная сетка — false без изменения состояния (транзакционность);
//   2) add_at в конкретную ячейку: пусто/тот же предмет до max_stack,
//      чужой предмет — false;
//   3) move (drag&drop): мердж стеков с остатком в from при переполнении,
//      своп разных предметов;
//   4) equip/unequip: рука↔ячейка свопом, снятие в свободную ячейку,
//      неэкипируемый предмет не берётся;
//   5) use (ПКМ): еда/бинт дают эффект и −1 счётчик; книга умений
//      открывает рецепты и не расходуется;
//   6) крафт: только после книги; факел = палка+тряпка, сумка = кожа×2+
//      верёвка в слот сумки; без материалов/без места — false, ничего
//      не тратится;
//   7) remove: только при достатке, count по сетке+рукам+сумке.
// GL/физика/SDL не нужны: модель данных.

#include <cstdio>

#include "inventory.h"
#include "loot.h"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  ok: %s\n", what);
    } else {
        std::printf("  FAIL: %s\n", what);
        ++g_failures;
    }
}

using unav::InvSlot;
using unav::Inventory;
using unav::ItemId;

// Свежий инвентарь с книгой прочитанной (для крафт-тестов).
static Inventory inventory_with_book() {
    Inventory inv;
    inv.add(ItemId::BookRecipes);
    float food = 0.0f;
    float heal = 0.0f;
    inv.use(0, food, heal);
    return inv;
}

}  // namespace

// ── 1) add и транзакционность полной сетки ──────────────────────────────────

static void test_add_and_full_grid() {
    std::printf("inventory_test: add / full grid\n");

    Inventory inv;
    check(inv.add(ItemId::Food, 5) && inv.cell(0).count == 5, "add 5 food to c0");
    // Автостек: 5+5 в c0 (max 10), остаток 2 — в новую ячейку c1.
    check(inv.add(ItemId::Food, 7) && inv.cell(0).count == 10 &&
              inv.cell(1).item == ItemId::Food && inv.cell(1).count == 2,
          "autostack 5+5, rest 2 to next cell");
    check(inv.count(ItemId::Food) == 12, "count over grid = 12");

    // Нож не стакается: 30 ячеек — ровно на полную сетку.
    Inventory knives;
    check(knives.add(ItemId::Knife, 30), "30 non-stackables fill the grid");
    check(!knives.add(ItemId::Knife, 1), "full grid rejects the 31st");
    check(knives.count(ItemId::Knife) == 30, "state unchanged after reject");
}

// ── 2) add_at ──────────────────────────────────────────────────────────────

static void test_add_at() {
    std::printf("inventory_test: add_at\n");

    Inventory inv;
    check(inv.add_at(1, ItemId::Knife, 1), "add_at into empty cell");
    check(!inv.add_at(1, ItemId::Knife, 1), "non-stackable overflow rejected");
    check(!inv.add_at(1, ItemId::Stick, 1), "occupied by other item rejected");
    check(inv.add_at(0, ItemId::Stick, 3) && inv.add_at(0, ItemId::Stick, 5),
          "same item stacks in place");
    check(!inv.add_at(0, ItemId::Stick, 5), "beyond max_stack rejected");
    check(inv.cell(0).count == 8, "cell 0 holds 8 sticks");
}

// ── 3) move: мердж и своп ──────────────────────────────────────────────────

static void test_move() {
    std::printf("inventory_test: move (drag&drop)\n");

    Inventory inv;
    inv.add_at(2, ItemId::Stick, 4);
    inv.add_at(3, ItemId::Stick, 5);
    check(inv.move(3, 2) && inv.cell(2).count == 9 &&
              inv.cell(3).item == ItemId::None,
          "merge stacks: 4+5 -> 9, source empty");

    inv.add_at(4, ItemId::Stick, 7);
    inv.add_at(5, ItemId::Stick, 6);
    check(inv.move(5, 4) && inv.cell(4).count == 10 &&
              inv.cell(5).count == 3,
          "overflow merge: 7+6 -> 10+3");

    inv.add_at(0, ItemId::Food, 4);
    inv.add_at(1, ItemId::Knife, 1);
    check(inv.move(0, 1) && inv.cell(0).item == ItemId::Knife &&
              inv.cell(1).item == ItemId::Food,
          "different items swap");
    check(!inv.move(0, 99), "bad index rejected");
}

// ── 4) руки ─────────────────────────────────────────────────────────────────

static void test_equip() {
    std::printf("inventory_test: equip / unequip\n");

    Inventory inv;
    inv.add(ItemId::Knife, 1);
    check(inv.equip(0, 0) && inv.hand(0).item == ItemId::Knife &&
              inv.cell(0).item == ItemId::None,
          "knife equipped to main hand");
    check(inv.unequip(0) && inv.cell(0).item == ItemId::Knife &&
              inv.hand(0).item == ItemId::None,
          "unequip back to grid");

    inv.equip(0, 0);   // рука снова с ножом
    inv.add(ItemId::Torch, 1);   // факел займёт освободившуюся ячейку 0
    check(inv.equip(0, 0) && inv.hand(0).item == ItemId::Torch &&
              inv.cell(0).item == ItemId::Knife,
          "occupied hand swaps with cell");

    // Неэкипируемый предмет в руку не берётся.
    inv.add_at(6, ItemId::Leather, 1);
    check(!inv.equip(6, 1), "non-equip item rejected");
    check(!inv.equip(0, 7), "bad hand index rejected");
}

// ── 5) use ─────────────────────────────────────────────────────────────────

static void test_use() {
    std::printf("inventory_test: use (RMB)\n");

    Inventory inv;
    inv.add(ItemId::Food, 2);
    float food = 0.0f;
    float heal = 0.0f;
    check(inv.use(0, food, heal) && food == 30.0f && heal == 0.0f &&
              inv.cell(0).count == 1,
          "food restores 30 hunger, count -1");
    check(inv.use(0, food, heal) && inv.cell(0).item == ItemId::None,
          "last item consumes the slot");

    inv.add(ItemId::Bandage, 1);   // c0 снова пуст — бинт занимает его
    check(inv.use(0, food, heal) && heal == 25.0f, "bandage heals 25");

    // Книга: рецепты открыты, книга не расходуется.
    inv.add(ItemId::BookRecipes, 1);   // c0: книга
    check(inv.use(0, food, heal) && inv.recipes_open() &&
              inv.count(ItemId::BookRecipes) == 1,
          "book opens recipes, stays in inventory");

    // Не расходник: нож (c1, после книги) не используется.
    inv.add(ItemId::Knife, 1);
    check(!inv.use(1, food, heal), "knife is not usable");
}

// ── 6) крафт ───────────────────────────────────────────────────────────────

static void test_craft() {
    std::printf("inventory_test: craft\n");

    // Без книги — рецепты закрыты, материалы не тратятся.
    Inventory plain;
    plain.add(ItemId::Stick, 2);
    plain.add(ItemId::Rag, 1);
    check(!plain.can_craft(Inventory::Recipe::Torch) &&
              !plain.craft(Inventory::Recipe::Torch),
          "no book -> no craft");
    check(plain.count(ItemId::Stick) == 2 && plain.count(ItemId::Rag) == 1,
          "materials intact after failed craft");

    // С книгой: факел = палка + тряпка.
    Inventory inv = inventory_with_book();
    inv.add(ItemId::Stick, 2);
    inv.add(ItemId::Rag, 1);
    check(inv.craft(Inventory::Recipe::Torch) &&
              inv.count(ItemId::Stick) == 1 && inv.count(ItemId::Rag) == 0 &&
              inv.count(ItemId::Torch) == 1,
          "torch craft consumes stick+rag");

    // Сумка = кожа×2 + верёвка, предмет — в слот сумки.
    inv.add(ItemId::Leather, 2);
    inv.add(ItemId::Rope, 1);
    check(inv.craft(Inventory::Recipe::Bag) && inv.has_bag() &&
              inv.bag().item == ItemId::Bag && inv.count(ItemId::Leather) == 0,
          "bag craft fills the bag slot");
    check(!inv.craft(Inventory::Recipe::Bag), "bag slot occupied -> no second");

    // Слоты сумки: забрать в СВОБОДНУЮ ячейку (кожа ушла — c3 пуст) / вернуть.
    check(inv.take_from_bag(3) && !inv.has_bag() &&
              inv.cell(3).item == ItemId::Bag,
          "take bag from slot to grid");
    check(inv.move_to_bag(3) && inv.has_bag(), "put bag back to slot");
    check(!inv.move_to_bag(1), "only Bag item goes to bag slot");   // c1: палка
}

// ── 7) remove и count ──────────────────────────────────────────────────────

static void test_remove_count() {
    std::printf("inventory_test: remove / count\n");

    Inventory inv;
    inv.add(ItemId::Food, 10);
    check(inv.remove(ItemId::Food, 3) && inv.count(ItemId::Food) == 7,
          "remove 3 of 10");
    check(!inv.remove(ItemId::Food, 100), "cannot remove more than owned");
    check(inv.count(ItemId::Food) == 7, "state unchanged after failed remove");
    check(inv.remove(ItemId::Food, 7) && inv.count(ItemId::Food) == 0,
          "remove the rest clears item");

    // count видит руки и сумку.
    inv.add(ItemId::Knife, 1);
    inv.equip(0, 1);   // knife в ячейке 0 -> рука 1
    check(inv.count(ItemId::Knife) == 1, "count sees hands");
}

int main() {
    test_add_and_full_grid();
    test_add_at();
    test_move();
    test_equip();
    test_use();
    test_craft();
    test_remove_count();

    if (g_failures == 0) {
        std::printf("inventory_test: PASS\n");
        return 0;
    }
    std::printf("inventory_test: FAIL (%d)\n", g_failures);
    return 1;
}
