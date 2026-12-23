#pragma once
// Этап 3: сборка статической физики из данных зоны — ОБЩИЙ путь для игры
// и тестов (урок этапа 2.1: периметр в тесте дублировал магические константы
// App и разъезжался при правках; теперь и пол, и периметр, и дома строит
// один код). Пропы-«блокеры» (крупные) получают бокс-хулл по AABB меша —
// план §5.2: «не по мешу!»; мелкий декор (черепа, трава) без коллизии.

#include <glm/glm.hpp>

#include "physics_world.h"
#include "zone.h"

namespace unav {

// Пол + невидимый периметр + стены/крыши домов. Чистые данные зоны,
// никаких GL: вызывается и из App, и из zone_test.
void build_zone_physics(const Zone& zone, PhysicsWorld& world);

// Габариты модели префаба для коллайдера. Тест не хочет GL (MeshPool
// создаёт VAO), но parse_glb headless — поэтому коллайдеры пропов
// собираются из чистых данных документа.
struct PropCollider {
    glm::vec3 bounds_min{0.0f};
    glm::vec3 bounds_max{0.0f};
};

// Пропы-блокеры: бокс-хулл по AABB (без треугольников — «не по мешу»
// в буквальном смысле плана). Габариты даёт коллбэк по имени префаба:
// App передаёт обёртку над MeshPool (GL загружен), тест — над parse_glb
// (headless). nullptr от коллбэка = пропа нет, пропускаем.
void build_zone_blockers(const Zone& zone, PhysicsWorld& world,
                         const PropCollider* (*bounds_of)(void* ctx,
                                                          const std::string& prefab),
                         void* ctx);

}  // namespace unav
