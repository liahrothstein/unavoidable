// Этап 7.4: реализация ленты тостов подбора. Чистая логика без GL/SDL:
// владелец состояния — App, рендер — SceneRender::draw_pickup_toasts.
// Контракт закреплён headless-тестом tests/toast_test.cpp.

#include "toast.h"

#include <algorithm>

namespace unav {

void PickupFeed::push(ItemId item, int n) {
    if (item == ItemId::None || n <= 0) {
        return;   // мусор не показываем (в т.ч. None из битых id)
    }
    // Повторный подбор того же предмета: долить ЖИВОЙ тост — плашки не
    // плодятся (десять костей = одна плашка с растущим счётчиком).
    for (PickupToast& t : toasts_) {
        if (t.item == item) {
            t.count += n;
            t.age = 0.0f;   // предмет «актуален» — жить ему заново
            return;
        }
    }
    // Лента полна — вытесняем САМЫЙ СТАРЫЙ: свежий подбор важнее.
    if (static_cast<int>(toasts_.size()) >= kMaxToasts) {
        toasts_.erase(toasts_.begin());
    }
    toasts_.push_back(PickupToast{item, n, 0.0f});
}

void PickupFeed::tick(float dt) {
    if (dt <= 0.0f) {
        return;
    }
    for (PickupToast& t : toasts_) {
        t.age += dt;
    }
    const auto expired = [](const PickupToast& t) {
        return t.age >= kLifetime;
    };
    toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), expired),
                  toasts_.end());
}

const PickupToast& PickupFeed::at(int i) const {
    static const PickupToast kEmpty{};   // конвенция Inventory::slot
    if (i < 0 || i >= size()) {
        return kEmpty;
    }
    return toasts_[static_cast<std::size_t>(i)];
}

float PickupFeed::alpha_for(float age) {
    if (age <= 0.0f || age >= kLifetime) {
        return 0.0f;
    }
    float a = 1.0f;
    if (age < kFadeIn) {
        a *= age / kFadeIn;   // появление
    }
    const float left = kLifetime - age;
    if (left < kFadeOut) {
        a *= left / kFadeOut;   // угасание
    }
    return a;
}

std::vector<PickupDiff> diff_loot_taken(const std::vector<ItemStack>& before,
                                        const std::vector<ItemStack>& after) {
    std::vector<PickupDiff> out;
    const auto account = [&](ItemId item, int n) {
        for (PickupDiff& d : out) {
            if (d.item == item) {
                d.added += n;
                return;
            }
        }
        out.push_back(PickupDiff{item, n});
    };
    // Стаков в точке ≤ rolls (1..4) — линейный поиск достаточен.
    for (const ItemStack& st : before) {
        if (st.valid()) {
            account(st.item, st.count);
        }
    }
    for (const ItemStack& st : after) {
        if (st.valid()) {
            account(st.item, -st.count);
        }
    }
    // Ничего не подобрано (и «after > before» — мусор на входе) → без тостов.
    out.erase(std::remove_if(out.begin(), out.end(),
                             [](const PickupDiff& d) {
                                 return d.added <= 0;
                             }),
              out.end());
    return out;
}

}  // namespace unav
