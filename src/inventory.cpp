// Этап 7: grid-инвентарь. Инварианты, на которые опирается код:
//  * в ячейке либо пусто (item == None), либо 1..max_stack предметов;
//  * в add() участвует только сетка: руки/сумку игрок занимает явно;
//  * крафт возможен ТОЛЬКО при Книге рецептов в любом слоте (GDD);
//  * место под результат проверяется ДО изъятия ингредиентов —
//    неудачный крафт не уничтожает материалы.

#include "inventory.h"

namespace unav {

namespace {

constexpr ItemId kBook = ItemId::SkillBook;

// Рецепты этапа 7 (план §7.2): факел и сумка.
// result == None — «сумка»: открывает слот Bag, предметом не становится.
const Inventory::Recipe kRecipes[] = {
    {"Факел", ItemId::Torch, {{ItemId::Stick, 1}, {ItemId::Rag, 1}}, 2},
    {"Сумка", ItemId::None, {{ItemId::Leather, 2}, {ItemId::Rope, 1}}, 2},
};

}  // namespace

// ── Доступ к ячейкам ───────────────────────────────────────────────────────

const ItemStack& Inventory::slot(SlotRef s) const {
    static const ItemStack kEmpty{};
    switch (s.area) {
        case InvArea::Grid:
            if (s.index >= 0 && s.index < kInvGridSlots) return grid_[s.index];
            return kEmpty;
        case InvArea::Hands:
            if (s.index >= 0 && s.index < kInvHandSlots) return hands_[s.index];
            return kEmpty;
        case InvArea::Bag:
            if (bag_unlocked_) return bag_[0];
            return kEmpty;
    }
    return kEmpty;
}

bool Inventory::slot_exists(SlotRef s) const {
    switch (s.area) {
        case InvArea::Grid:
            return s.index >= 0 && s.index < kInvGridSlots;
        case InvArea::Hands:
            return s.index >= 0 && s.index < kInvHandSlots;
        case InvArea::Bag:
            return bag_unlocked_;   // до крафта сумки слота нет
    }
    return false;
}

int Inventory::first_empty_grid() const {
    for (int i = 0; i < kInvGridSlots; ++i) {
        if (grid_[i].empty()) {
            return i;
        }
    }
    return -1;
}

int Inventory::used_grid_slots() const {
    int used = 0;
    for (int i = 0; i < kInvGridSlots; ++i) {
        if (grid_[i].valid()) {
            ++used;
        }
    }
    return used;
}

// ── Внутренняя механика ────────────────────────────────────────────────────

// Долить io в стак dst (одинаковые предметы). true — io опустел полностью.
bool Inventory::put_into_stack(ItemStack& dst, ItemStack& io) {
    const ItemDef& def = item_def(dst.item);
    const int room = def.max_stack - dst.count;
    if (room <= 0) {
        return false;
    }
    const int moved = io.count < room ? io.count : room;
    dst.count += moved;
    io.count -= moved;
    if (io.count <= 0) {
        io = ItemStack{};
    }
    return io.empty();
}

void Inventory::take_one(SlotRef s) {
    ItemStack* dst = nullptr;
    switch (s.area) {
        case InvArea::Grid:
            if (s.index >= 0 && s.index < kInvGridSlots) dst = &grid_[s.index];
            break;
        case InvArea::Hands:
            if (s.index >= 0 && s.index < kInvHandSlots) dst = &hands_[s.index];
            break;
        case InvArea::Bag:
            if (bag_unlocked_) dst = &bag_[0];
            break;
    }
    if (dst != nullptr && dst->count > 0 && --dst->count == 0) {
        *dst = ItemStack{};
    }
}

void Inventory::remove_n(ItemId id, int n) {
    for (int i = 0; i < kInvGridSlots && n > 0; ++i) {
        if (grid_[i].item == id) {
            const int take_n = grid_[i].count < n ? grid_[i].count : n;
            grid_[i].count -= take_n;
            n -= take_n;
            if (grid_[i].count == 0) {
                grid_[i] = ItemStack{};
            }
        }
    }
    for (int h = 0; h < kInvHandSlots && n > 0; ++h) {
        if (hands_[h].item == id) {
            const int take_n = hands_[h].count < n ? hands_[h].count : n;
            hands_[h].count -= take_n;
            n -= take_n;
            if (hands_[h].count == 0) {
                hands_[h] = ItemStack{};
            }
        }
    }
}

// ── Добавление/изъятие ─────────────────────────────────────────────────────

bool Inventory::add(ItemStack& io) {
    if (io.empty()) {
        return true;
    }
    // 1) долить существующие стаки
    for (int i = 0; i < kInvGridSlots && !io.empty(); ++i) {
        if (grid_[i].valid() && grid_[i].item == io.item) {
            put_into_stack(grid_[i], io);
        }
    }
    // 2) остаток — в пустые ячейки (куски по max_stack)
    while (!io.empty()) {
        const int idx = first_empty_grid();
        if (idx < 0) {
            return false;
        }
        const ItemDef& def = item_def(io.item);
        ItemStack& dst = grid_[idx];
        dst.item = io.item;
        dst.count = io.count < def.max_stack ? io.count : def.max_stack;
        io.count -= dst.count;
        if (io.count <= 0) {
            io = ItemStack{};
        }
    }
    return true;
}

bool Inventory::can_add(const ItemStack& stack) const {
    if (stack.empty()) {
        return true;
    }
    const ItemDef& def = item_def(stack.item);
    int room = 0;
    for (int i = 0; i < kInvGridSlots; ++i) {
        if (grid_[i].empty()) {
            room += def.max_stack;
        } else if (grid_[i].item == stack.item) {
            room += def.max_stack - grid_[i].count;
        }
        if (room >= stack.count) {
            return true;
        }
    }
    return false;
}

ItemStack Inventory::take(SlotRef s) {
    if (!slot_exists(s)) {
        return ItemStack{};
    }
    switch (s.area) {
        case InvArea::Grid: {
            ItemStack out = grid_[s.index];
            grid_[s.index] = ItemStack{};
            return out;
        }
        case InvArea::Hands: {
            ItemStack out = hands_[s.index];
            hands_[s.index] = ItemStack{};
            return out;
        }
        case InvArea::Bag: {
            ItemStack out = bag_[0];
            bag_[0] = ItemStack{};
            return out;
        }
    }
    return ItemStack{};
}

bool Inventory::put(SlotRef s, ItemStack& io) {
    if (!slot_exists(s)) {
        return false;
    }
    ItemStack* dst = nullptr;
    switch (s.area) {
        case InvArea::Grid:
            dst = &grid_[s.index];
            break;
        case InvArea::Hands:
            dst = &hands_[s.index];
            break;
        case InvArea::Bag:
            dst = &bag_[0];
            break;
    }
    if (dst == nullptr) {
        return false;
    }
    if (io.empty()) {
        // «Положить ничего» — ячейка не меняется, считаем успехом.
        return true;
    }
    if (dst->empty()) {
        *dst = io;
        io = ItemStack{};
        return true;
    }
    if (dst->item == io.item && item_def(dst->item).max_stack > 1) {
        return put_into_stack(*dst, io);   // true — io опустел
    }
    // Свап: то, что лежало, уходит «в руку мыши».
    const ItemStack old = *dst;
    *dst = io;
    io = old;
    return io.empty();
}

// ── Использование/экипировка ───────────────────────────────────────────────

Inventory::UseResult Inventory::use(SlotRef s) {
    if (!slot_exists(s)) {
        return UseResult::NotUsable;
    }
    const ItemStack cur = slot(s);
    if (cur.empty()) {
        return UseResult::NotUsable;
    }
    const ItemDef& def = item_def(cur.item);

    // Расходник: израсходовать 1 штуку (эффект HP/голод — на стороне App).
    if (def.kind == ItemKind::Consumable) {
        take_one(s);
        return UseResult::Consumed;
    }

    // Оружие/факел: сетка → свободная рука; рука → обратно в сетку.
    if (def.hand_equip) {
        if (s.area == InvArea::Grid) {
            for (int h = 0; h < kInvHandSlots; ++h) {
                if (hands_[h].empty()) {
                    hands_[h] = take(s);
                    return UseResult::Equipped;
                }
            }
            return UseResult::NoSpace;
        }
        if (s.area == InvArea::Hands) {
            ItemStack out = take(s);
            if (add(out)) {
                return UseResult::Unequipped;
            }
            put(s, out);   // не влезло — вернуть в руку
            return UseResult::NoSpace;
        }
    }
    return UseResult::NotUsable;
}

// ── Крафт ──────────────────────────────────────────────────────────────────

const Inventory::Recipe* Inventory::recipe(ItemId result) {
    for (const Recipe& r : kRecipes) {
        if (r.result == result) {
            return &r;
        }
    }
    return nullptr;
}

bool Inventory::craft(ItemId result) {
    const Recipe* r = recipe(result);
    if (r == nullptr) {
        return false;
    }
    // Рецепты — ТОЛЬКО из найденной книги умений (GDD): без неё не крафтим.
    if (count(kBook) == 0) {
        return false;
    }
    // Хватает ли ингредиентов.
    for (int i = 0; i < r->n_in; ++i) {
        if (count(r->in[i].item) < r->in[i].count) {
            return false;
        }
    }
    // Сумка — не предмет: открывает слот Bag.
    if (result == ItemId::None) {
        for (int i = 0; i < r->n_in; ++i) {
            remove_n(r->in[i].item, r->in[i].count);
        }
        bag_unlocked_ = true;
        return true;
    }
    // Место под результат проверяем ДО изъятия: неудачный крафт не
    // уничтожает материалы.
    ItemStack probe{result, 1};
    if (!can_add(probe)) {
        return false;
    }
    for (int i = 0; i < r->n_in; ++i) {
        remove_n(r->in[i].item, r->in[i].count);
    }
    ItemStack out{result, 1};
    add(out);   // can_add уже проверен; остатка не будет
    return true;
}

int Inventory::count(ItemId id) const {
    int total = 0;
    for (int i = 0; i < kInvGridSlots; ++i) {
        if (grid_[i].item == id) {
            total += grid_[i].count;
        }
    }
    for (int i = 0; i < kInvHandSlots; ++i) {
        if (hands_[i].item == id) {
            total += hands_[i].count;
        }
    }
    if (bag_unlocked_ && bag_[0].item == id) {
        total += bag_[0].count;
    }
    return total;
}

}  // namespace unav
