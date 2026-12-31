#pragma once
// Этап 7.4: лента уведомлений о подборе предметов («тосты»). Обыскал точку /
// подобрал кость — в правом верхнем углу всплывает плашка с ИКОНКОЙ и ЦВЕТОМ
// предмета каталога и БАРОМ стака: текст-рендер в проекте — этап 9, подпись
// цветом/иконкой — конвенция оверлея инвентаря (7.1–7.2).
//
// Логика чистая, без GL/SDL: состояние живёт в App (push при подборе в
// try_search_loot, tick в фиксированном шаге update), рендерит
// SceneRender::draw_pickup_toasts. Headless-тест — tests/toast_test.cpp
// (мердж/вытеснение/протухание/alpha-кривая/дифф обыска).
//
// Правила ленты (анти-спам):
//   * повторный подбор ТОГО ЖЕ предмета ДОЛИВАЕТ живой тост (count += n,
//     возраст сбрасывается) — десять костей не рождают десять плашек;
//   * лента вмещает kMaxToasts: новый тост вытесняет САМЫЙ СТАРЫЙ
//     (свежий подбор важнее старого уведомления);
//   * тост живёт kLifetime секунд: fade-in → плато → fade-out (alpha_for).

#include <vector>

#include "inventory.h"   // ItemStack: дифф обыска считается по стакам

namespace unav {

// Один тост ленты: предмет, суммарно подобрано, возраст (сек с push).
struct PickupToast {
    ItemId item = ItemId::None;
    int count = 0;
    float age = 0.0f;
};

class PickupFeed {
public:
    // Время жизни тоста и фазы прозрачности, сек.
    static constexpr float kLifetime = 3.5f;
    static constexpr float kFadeIn = 0.25f;
    static constexpr float kFadeOut = 0.6f;
    // Сколько плашек висит одновременно.
    static constexpr int kMaxToasts = 5;

    // Заметить подбор: живой тост того же предмета доливается (count += n,
    // age = 0); иначе новый тост в конец. Мусор (None / n <= 0) игнорируется.
    void push(ItemId item, int n);

    // Фиксированный шаг: возраст всех тостов += dt, протухшие (age >=
    // kLifetime) удаляются. dt <= 0 — no-op (не портит возраст).
    void tick(float dt);

    int size() const { return static_cast<int>(toasts_.size()); }

    // Доступ для рендера/тестов: 0 — САМЫЙ СТАРЫЙ, size()-1 — новейший.
    // Выход за границы — пустой тост (конвенция Inventory::slot).
    const PickupToast& at(int i) const;

    // Прозрачность по возрасту: 0 в момент появления, 1 на плато, спад в
    // конце жизни, 0 за пределами. Отдельная функция — тестируется.
    static float alpha_for(float age);

private:
    std::vector<PickupToast> toasts_;   // от старого (начало) к новому (конец)
};

// Дифф обыска точки: before — содержимое ДО search, after — ОСТАТОК после;
// возвращает {предмет, сколько штук реально перешло в инвентарь}. Стаки
// одного предмета суммируются; «после больше, чем до» не даёт тостов
// (added <= 0 отфильтрован) — обычска без подбора при переполненном
// инвентаре лента не замечает.
struct PickupDiff {
    ItemId item = ItemId::None;
    int added = 0;
};
std::vector<PickupDiff> diff_loot_taken(const std::vector<ItemStack>& before,
                                        const std::vector<ItemStack>& after);

}  // namespace unav
