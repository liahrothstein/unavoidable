#pragma once
// Этап 7: grid-инвентарь (план §7.2): сетка 6×5, стаки расходников,
// СЛОТЫ ДВУХ РУК (оружие/факел) + сумка (сумка — не предмет: слот
// открывается крафтом сумки, наполнение — задача этапа 8+).
//
// Взаимодействие из плана: ЛКМ — взять/положить (реализовано парой
// take/put — «перетаскивание» теми же двумя щелчками), ПКМ —
// использовать/экипировать (use()). Логика чистая, без GL и SDL: игра
// (App) переводит клики в SlotRef, инвентарь ничего не знает про экран.
//
// Использование расходников ВОЗДЕЙСТВИЕ не применяет: HP/голод — системы
// этапов 4–6; use() возвращает Consumed, а эффект App применит по своим
// барам. Так инвентарь не тянет за собой боевые зависимости.

#include <cstdint>

#include "items.h"

namespace unav {

// Стак предметов: один тип + количество (0 = пусто).
struct ItemStack {
    ItemId item = ItemId::None;
    int count = 0;

    bool valid() const { return item != ItemId::None && count > 0; }
    bool empty() const { return !valid(); }
    bool operator==(const ItemStack& o) const {
        return item == o.item && count == o.count;
    }
    bool operator!=(const ItemStack& o) const { return !(*this == o); }
};

constexpr int kInvGridW = 6;               // сетка 6×5 из плана
constexpr int kInvGridH = 5;
constexpr int kInvGridSlots = kInvGridW * kInvGridH;
constexpr int kInvHandSlots = 2;            // две руки: оружие/факел

// Зона инвентаря: сетка, руки, сумка.
enum class InvArea : std::uint8_t { Grid = 0, Hands, Bag };

// Адрес ячейки. Grid: index = y * kInvGridW + x (0..29). Hands: 0..1.
// Bag: 0 (одна ячейка, открывается крафтом сумки).
struct SlotRef {
    InvArea area = InvArea::Grid;
    int index = 0;

    bool operator==(const SlotRef& o) const {
        return area == o.area && index == o.index;
    }
};

class Inventory {
public:
    // Результат ПКМ-использования ячейки (use()).
    enum class UseResult : std::uint8_t {
        NotUsable,   // не расходник и не экипируемое (книга, материалы)
        Consumed,   // расходник: 1 штука израсходована
        Equipped,   // оружие/факел из сетки → в свободную руку
        Unequipped, // из руки → обратно в сетку
        NoSpace,    // снять в сетку/положить некуда
    };

    // Добавить стак: дополнить существующие стаки до max_stack, остаток —
    // в пустые ячейки сетки. io.count ← что НЕ поместилось; true — всё
    // поместилось. Руки/сумка автозаполнением не занимаются (их держит
    // игрок) — только сетка.
    bool add(ItemStack& io);

    // Проверка add() без мутации.
    bool can_add(const ItemStack& stack) const;

    // Изъять ВЕСЬ стак ячейки (ЛКМ «взять»).
    ItemStack take(SlotRef s);

    // Положить в ячейку (ЛКМ «положить»): пусто → всё; такой же предмет →
    // долить до max_stack, остаток в io; иначе СВАП с тем, что лежало.
    // io ← свапнутый стак (или остаток). true — io опустело полностью.
    // Слот сумки до разблокировки — NoSpace-эквивалент: false, io цел.
    bool put(SlotRef s, ItemStack& io);

    // ПКМ «использовать/экипировать». Съедает 1 расходник (Consumed);
    // оружие/факел в сетке уходит в свободную руку (Equipped); из руки —
    // в сетку (Unequipped / NoSpace).
    UseResult use(SlotRef s);

    // ── Крафт (рецепты ТОЛЬКО при Книге рецептов в инвентаре) ─────────
    // Рецепт из плана §7.2: сумка = кожа×2 + верёвка; факел = палка+тряпка.
    struct Recipe {
        const char* name;      // имя результата для логов
        ItemId result;
        struct In { ItemId item; int count; } in[2];
        int n_in;
    };
    // Рецепт по результату; nullptr — рецепта нет.
    static const Recipe* recipe(ItemId result);

    // Скрафтить: проверяет книгу, изымает ингредиенты, кладёт результат
    // (сумка — открывает слот Bag, не предмет). false: нет книги,
    // не хватает ингредиентов или некуда класть.
    bool craft(ItemId result);

    bool bag_unlocked() const { return bag_unlocked_; }

    // Есть ли n предметов данного типа (везде: сетка+руки+сумка).
    int count(ItemId id) const;
    bool has(ItemId id, int n) const { return count(id) >= n; }

    // Доступ к ячейкам. slot() по невалидному адресу → пустой стак.
    const ItemStack& slot(SlotRef s) const;
    bool slot_exists(SlotRef s) const;   // bag до крафта — «не существует»

    // Первый свободный индекс сетки; -1 — нет.
    int first_empty_grid() const;

    // Число занятых ячеек сетки (диагностика/тесты).
    int used_grid_slots() const;

private:
    static bool put_into_stack(ItemStack& dst, ItemStack& io);

    // −1 штук из ячейки (расходники: use).
    void take_one(SlotRef s);

    // Изъять n предметов типа (крафт): сетка, затем руки.
    void remove_n(ItemId id, int n);

    ItemStack grid_[kInvGridSlots];
    ItemStack hands_[kInvHandSlots];
    ItemStack bag_[1];
    bool bag_unlocked_ = false;
};

}  // namespace unav
