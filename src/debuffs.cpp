// Этап 7.7: арифметика дебаффов смертей (см. debuffs.h — контракт и
// обоснование значений). Файл держим отдельно от заголовка, чтобы слой
// оставался «данными + арифметикой» и собирался в unavoidable_core как
// обычный модуль (тестам нужен объектный файл, не header-only inline).

#include "debuffs.h"

namespace unav {

namespace {

// Линейный стак с полом: 1 − step·n, но не ниже floor.
float step_mul(int deaths, float step, float floor) {
    const float mul = 1.0f - step * static_cast<float>(deaths);
    return mul < floor ? floor : mul;
}

}  // namespace

float PlayerDebuffs::hp_max_mul() const {
    return step_mul(deaths_, kHpStep, kHpFloor);
}

float PlayerDebuffs::stamina_max_mul() const {
    return step_mul(deaths_, kStaminaStep, kStaminaFloor);
}

float PlayerDebuffs::stamina_regen_mul() const {
    return step_mul(deaths_, kRegenStep, kRegenFloor);
}

}  // namespace unav
