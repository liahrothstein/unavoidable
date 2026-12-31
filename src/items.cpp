// Этап 7: каталог предметов. Данные — таблица (массив по ItemId),
// порядок строк = порядок enum: проверить можно только тестом
// (items_in_catalog == ItemId::Count).

#include "items.h"

#include <cstddef>

namespace unav {

namespace {

// Раскладка MVP (бартер этапа 8 синхронен с этим списком):
//   Common    — паёк, палка, тряпка, кость   (вес корзины 60)
//   Uncommon  — бинт, верёвка, кожа, факел   (вес корзины 30)
//   Rare      — дубина, нож                  (вес корзины 9)
//   Legendary — ПУСТО: реролл вниз (кламп). «Кольца/амулеты — пост-MVP»
//   из GDD; полный баланс — после плейтеста (вопрос «h»).
// Этап 7.2: в таблице появился файл 2D-иконки (assets/icons/<файл>). Файлы
// сгенерированы под стиль игры (тёмное фэнтези, землистые тона) и лежат в
// ассетах рядом с моделями/текстурами; отсутствие файла — НЕ ошибка
// каталога: оверлей рисует цветовой фолбэк (логика этапа 7).
const ItemDef kDefs[] = {
    //  None
    {"—", ItemKind::Material, ItemRarity::Common, 1, false, {0.0f, 0.0f, 0.0f}, nullptr},
    //  Torch — тёплый оранжевый: горящая головня
    {"Факел", ItemKind::Tool, ItemRarity::Uncommon, 1, true, {0.82f, 0.52f, 0.18f}, "item_torch.png"},
    //  Ration — тёмный хлебно-коричневый
    {"Паёк", ItemKind::Consumable, ItemRarity::Common, 5, false, {0.55f, 0.42f, 0.24f}, "item_ration.png"},
    //  Bandage — светлый лён
    {"Бинт", ItemKind::Consumable, ItemRarity::Uncommon, 3, false, {0.86f, 0.83f, 0.78f}, "item_bandage.png"},
    //  Bone — выбеленная кость
    {"Кость", ItemKind::Material, ItemRarity::Common, 10, false, {0.78f, 0.76f, 0.70f}, "item_bone.png"},
    //  Club — тёмное дерево
    {"Дубина", ItemKind::Weapon, ItemRarity::Rare, 1, true, {0.42f, 0.26f, 0.13f}, "item_club.png"},
    //  Knife — холодная сталь
    {"Нож", ItemKind::Weapon, ItemRarity::Rare, 1, true, {0.58f, 0.62f, 0.66f}, "item_knife.png"},
    //  Rope — пеньковый жёлтый
    {"Верёвка", ItemKind::Material, ItemRarity::Uncommon, 2, false, {0.68f, 0.58f, 0.24f}, "item_rope.png"},
    //  Leather — выделанная кожа
    {"Кожа", ItemKind::Material, ItemRarity::Uncommon, 2, false, {0.52f, 0.32f, 0.18f}, "item_leather.png"},
    //  Stick — сучок
    {"Палка", ItemKind::Material, ItemRarity::Common, 4, false, {0.38f, 0.29f, 0.16f}, "item_stick.png"},
    //  Rag — серая ветошь
    {"Тряпка", ItemKind::Material, ItemRarity::Common, 4, false, {0.50f, 0.48f, 0.46f}, "item_rag.png"},
    //  SkillBook — тёмно-зелёный фолиант
    {"Книга рецептов", ItemKind::Book, ItemRarity::Rare, 1, false, {0.16f, 0.42f, 0.28f}, "item_skillbook.png"},
};

constexpr int kDefCount = static_cast<int>(sizeof(kDefs) / sizeof(kDefs[0]));

}  // namespace

const ItemDef& item_def(ItemId id) {
    const int i = static_cast<int>(id);
    if (i <= 0 || i >= kDefCount) {
        // None/мусор: пустое определение (не падаем на битом id)
        return kDefs[0];
    }
    return kDefs[i];
}

int item_type_count() {
    return kDefCount - 1;   // без None
}

}  // namespace unav
