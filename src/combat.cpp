// Этап 5: реализация боёвки (GDD §5). Ключевые решения:
//  * хитбокс — overlap-СФЕРА (GJK-прокси Box3D), центр на полпути до
//    дошины: доходит и до касания (вплотную), и до цели на дистанции,
//    не требует кастования движения;
//  * фильтр в колбэке: только b3_dynamicBody — статика (пол/стены)
//    не попадает в хитбокс, собственная капсула исключается явно;
//  * отброс — импульсом массы×скорость: тяжёлый мини-босс сдвинется
//    ровно на kick_speed, лёгкий скелет улетит так же — «масса
//    перетягивает», GDD §5.5 interrupt_weight, масштабирование
//    придёт с профилями врагов (этап 6).

#include "combat.h"

#include <cstddef>

namespace unav {

namespace {

// Колбэк overlap-запроса «кого задел удар»: любое ДИНАМИЧЕСКОЕ тело,
// кроме собственной капсулы атакующего. Стоп-семантика как у
// stand_overlap_cb (Player): false — хватит.
struct StrikeQueryContext {
    b3ShapeId self;
    b3BodyId out[kMaxStrikeHits];
    int count = 0;
};

bool strike_overlap_cb(b3ShapeId shape, void* context) {
    auto* ctx = static_cast<StrikeQueryContext*>(context);
    if (B3_ID_EQUALS(shape, ctx->self)) {
        return true;   // собственная капсула — не цель
    }
    const b3BodyId body = b3Shape_GetBody(shape);
    if (b3Body_GetType(body) != b3_dynamicBody) {
        return true;   // пол/стены/перпендикуляр — не цель удара
    }
    if (ctx->count < kMaxStrikeHits) {
        ctx->out[ctx->count++] = body;
    }
    return true;   // собираем всех: одна кнопка — до 16 целей
}

}  // namespace

int resolve_strike(PhysicsWorld& world, const glm::vec3& from,
                   const glm::vec3& dir_xz, const WeaponProfile& profile,
                   b3ShapeId self, b3BodyId* out_bodies) {
    // Сфера на полпути до дошины: центр = from + dir*(range/2), радиус =
    // range/2 + запас на габарит цели (её радиус не знаем — даём +0.35,
    // как у капсулы игрока; слегка «щедрый» хитбокс лучше подрезанного).
    // Высота — центр капсулы атакующего: бьём по «торсу», не по полу.
    const float r = profile.range * 0.5f + 0.35f;
    const b3Pos center{from.x + dir_xz.x * profile.range * 0.5f,
                       from.y,
                       from.z + dir_xz.z * profile.range * 0.5f};

    // GJK-прокси сферы: одна точка + радиус.
    const b3Vec3 points[1] = {b3Vec3{0.0f, 0.0f, 0.0f}};
    const b3ShapeProxy proxy{points, 1, r};

    StrikeQueryContext ctx{self, {}, 0};
    b3World_OverlapShape(world.world(), center, &proxy,
                          b3DefaultQueryFilter(), strike_overlap_cb, &ctx);
    for (int i = 0; i < ctx.count; ++i) {
        out_bodies[i] = ctx.out[i];
    }
    return ctx.count;
}

void apply_kick(b3BodyId body, const glm::vec3& dir_xz, float speed) {
    // Импульс = масса × скорость: НЕ зависит от массы тела —
    // обеим целям придаётся одно kick_speed. Реализм не в весе,
    // а в читаемой реакции (GDD: отбрасывание тяжёлым ударом).
    const float m = b3Body_GetMass(body);
    const b3Vec3 impulse{dir_xz.x * speed * m, 0.0f, dir_xz.z * speed * m};
    b3Body_ApplyLinearImpulseToCenter(body, impulse, /*wake=*/true);
}

bool CombatDummy::init(PhysicsWorld& world, const glm::vec3& pos) {
    spawn_pos_ = pos;   // respawn() возвращает сюда
    hp_ = kMaxHp;
    alive_ = true;
    return create_body(world, pos);
}

// Деспауненное тело: id невалиден (b3DestroyBody); генерация в слоте
// инкрементится — даже если слот переиспользуется, старый id «не тот».
bool CombatDummy::has_body() const {
    return b3Body_IsValid(body_);
}

bool CombatDummy::create_body(PhysicsWorld& world, const glm::vec3& pos) {
    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_dynamicBody;
    def.position.x = pos.x;
    def.position.y = pos.y;
    def.position.z = pos.z;
    def.motionLocks.angularX = true;   // капсула вертикальна всегда
    def.motionLocks.angularY = true;
    def.motionLocks.angularZ = true;
    body_ = b3CreateBody(world.world(), &def);
    if (!b3Body_IsValid(body_)) {
        return false;
    }

    // Габарит = стоячая капсула игрока: r=0.35, рост 1.7.
    b3Capsule capsule{};
    capsule.center1 = b3Vec3{0.0f, 0.50f, 0.0f};
    capsule.center2 = b3Vec3{0.0f, -0.50f, 0.0f};
    capsule.radius = 0.35f;

    // Плотность 2 (двойная против игрока): манекен тяжелее — удар
    // отбрасывает его заметно, но не отправляет в полёт через поляну.
    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.density = 2.0f;
    shape_def.baseMaterial.friction = 0.6f;   // стоит на полу уверенно
    shape_ = b3CreateCapsuleShape(body_, &shape_def, &capsule);
    return b3Shape_IsValid(shape_);
}

void CombatDummy::take_hit(PhysicsWorld& world, float damage) {
    if (!alive_) {
        return;   // мёртвый (деспаун) больше не получает урона
    }
    hp_ -= damage;
    if (hp_ <= 0.0f) {
        hp_ = 0.0f;
        alive_ = false;
        // 5.2 (юзер): смерть = исчезновение. Тело покидает физику:
        // рендер не рисует, полоска исчезает, удары проходят сквозь.
        // Трупы-пропсы сделаем позже (этап 6+: некр-лут из манекенов).
        b3DestroyBody(body_);
    }
}

void CombatDummy::respawn(PhysicsWorld& world) {
    hp_ = kMaxHp;
    alive_ = true;
    // Тело могло быть деспаунено при смерти — пересоздаём; если живо,
    // просто телепорт на спавн (скорость гасим: отброс не должен
    // тянуть «нового» манекена).
    if (!has_body()) {
        create_body(world, spawn_pos_);   // спавн над полом, осадка
        return;
    }
    b3Body_SetTransform(body_,
                        b3Pos{spawn_pos_.x, spawn_pos_.y, spawn_pos_.z},
                        b3Quat_identity);
    b3Body_SetLinearVelocity(body_, b3Vec3{0.0f, 0.0f, 0.0f});
    b3Body_SetAwake(body_, true);
}

glm::vec3 CombatDummy::render_position() const {
    // Деспауненное тело: b3Body_GetPosition на невалидном id читает мусор
    // слота — не зовём. Возврат спавна (App не рисует мёртвых: has_body
    // гейтит отрисовку, значение только чтобы не вернуть (0,0,0)).
    if (!has_body()) {
        return spawn_pos_;
    }
    const b3Pos pos = b3Body_GetPosition(body_);
    return glm::vec3(static_cast<float>(pos.x),
                     static_cast<float>(pos.y),
                     static_cast<float>(pos.z));
}

}  // namespace unav
