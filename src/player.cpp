// Этап 2.2: реализация игрока в духе Diablo. Ключевые решения:
//  * WASD camera-relative: wishdir строится из базиса камеры, который
//    передан параметром, — «вверх экрана» для игрока всегда «вперёд»;
//    мировой осей в управлении нет, поэтому изометрический ракурс не
//    требует переназначения клавиш (W не «на север», а «от игрока»);
//  * капсула вместо куба — не цепляется за грани пола, скользит по мелким
//    ступенькам, силуэт ближе к персонажу, чем бокс;
//  * вращение залочено motion-локами (b3MotionLocks): физика NPC и отбросы
//    (этап 3+) считают, что персонаж стоит вертикально, и решатель не
//    тратит подшаги на дребезг опрокидывания капсулы;
//  * скорость пишется напрямую (direct velocity control) — стандартный
//    приём для top-down персонажей в 3D-физике; импульсы оставляем
//    для отброса при ударах (этап 3);
//  * прыжка нет (GDD 2.2: мир Diablo-типа, упасть с обрыва нельзя);
//  * присед = пересоздание капсулы + телепорт центра вниз: ноги остаются
//    на полу, инерция пересчитывается Box3D честно; вставание — только
//    если над головой есть место (overlap-запрос);
//  * grounded-чек — рейкаст, а не контакты: контактные данные остаются
//    стабильными у статики, но рейкаст не зависит от чередования подшагов
//    и не считает «на земле» скользящего по стене персонажа.
// Этап 7.5: facing_yaw к прицелу (куда смотрит — видно моделькой и
// СТОЯ) + bob походки синусом от пройденных метров (фаза стоит вместе
// с героем; чистая логика — тест 7 в player_move_test).

#include "player.h"

#include <algorithm>   // std::min/std::max: MSVC не тянет их из <cmath> (C2039)
#include <cmath>
#include <cstddef>

namespace unav {

namespace {

// Колбэк overlap-запроса «можно ли встать»: any-hit возвращает false —
// стоп-запрос. Собственный шейп отфильтрован до вызова (context).
struct StandQueryContext {
    b3ShapeId self_shape;
    bool blocked = false;
};

bool stand_overlap_cb(b3ShapeId shape, void* context) {
    auto* ctx = static_cast<StandQueryContext*>(context);
    if (B3_ID_EQUALS(shape, ctx->self_shape)) {
        return true;   // собственная капсула (приседа) — не препятствие
    }
    ctx->blocked = true;
    return false;      // хватит первого препятствия — стоп
}

}  // namespace

bool Player::init(PhysicsWorld& world, const glm::vec3& spawn) {
    // Этап 7.7: эффективные капы = номинал тюнинга (смертей ещё не было);
    // set_vitals пересчитает их после дебаффов.
    stamina_max_ = tune_.stamina_max;
    regen_mul_ = 1.0f;

    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_dynamicBody;
    def.position.x = spawn.x;
    def.position.y = spawn.y;
    def.position.z = spawn.z;
    // Вращение долой: капсула вертикальна всегда (top-down персонаж).
    def.motionLocks.angularX = true;
    def.motionLocks.angularY = true;
    def.motionLocks.angularZ = true;
    body_ = b3CreateBody(world.world(), &def);
    if (!b3Body_IsValid(body_)) {
        return false;
    }

    // Капсула: центр тела — между центрами полусфер; ноги на
    // -(half_height + radius), голова на +(half_height + radius).
    crouching_ = false;
    b3Capsule capsule{};
    capsule.center1 = b3Vec3{0.0f, tune_.stand_half_height, 0.0f};
    capsule.center2 = b3Vec3{0.0f, -tune_.stand_half_height, 0.0f};
    capsule.radius = tune_.radius;

    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.density = 1.0f;
    shape_def.baseMaterial.friction = 0.1f;  // лёд-«глюк» у прямого управления не нужен
    capsule_shape_ = b3CreateCapsuleShape(body_, &shape_def, &capsule);
    return b3Shape_IsValid(capsule_shape_);
}

void Player::fixed_update(const InputState& in, PhysicsWorld& world,
                          const glm::vec3& cam_forward_xz,
                          const glm::vec3& cam_right_xz,
                          const glm::vec3& aim_dir, float dt) {
    grounded_ = check_grounded(world);

    // Присед — hold-семантика (MGS/TLOU-стайл): Ctrl удерживается = сидим.
    // Отпустили — встаём, если над головой место; под низким потолком
    // сидим и дальше — can_stand ретраится каждый шаг, так что отошли
    // от плиты и тут же встали, без повторного нажатия.
    const bool crouch_intent = in.held[static_cast<std::size_t>(Action::Crouch)];
    if (crouch_intent && !crouching_) {
        rebuild_capsule(world, /*crouch=*/true);
    } else if (!crouch_intent && crouching_ && can_stand(world)) {
        rebuild_capsule(world, /*crouch=*/false);
    }

    // ── Атака (этап 5, GDD §5) ─────────────────────────────────────────
    // Стейт-машина: None → (кнопка+стамина) → Windup → [СТРАЙК] → Recovery
    // → None. Стамина платится ЗА ПОПЫТКУ на входе в Windup — промах тоже
    // тратит (GDD §5.1: «цена ошибки»). Удары из приседа разрешены —
    // crouch-бой не хуже обычного в этом топ-дауне, простота >仿真.
    // Страйк в момент границы Windup→Recovery: урон/отброс по событию
    // (App/тест читает consume_strike), Player не знает, кто там был.
    strike_.count = 0;   // событие живёт один шаг
    if (attack_phase_ == AttackPhase::None) {
        const bool want_light = in.pressed[static_cast<std::size_t>(Action::AttackLight)];
        const bool want_heavy = in.pressed[static_cast<std::size_t>(Action::AttackHeavy)];
        // Тяжёлый приоритетнее при зажатых сразу двух — дорогая кнопка
        // важнее (и её сложнее нажать случайно).
        const WeaponProfile& profile = want_heavy
            ? tune_.attack_heavy
            : tune_.attack_light;
        if ((want_light || want_heavy) && stamina_ >= profile.stamina_cost) {
            stamina_ -= profile.stamina_cost;
            attack_phase_ = AttackPhase::Windup;
            attack_timer_ = profile.windup;
            strike_.profile = profile;
        }
    } else if (attack_phase_ == AttackPhase::Windup) {
        attack_timer_ -= dt;
        if (attack_timer_ <= 0.0f) {
            // СТРАЙК: resolve по ЦЕЛИ КУРСОРА (aim_dir), не по wishdir —
            // GDD §5.1 «направление: в сторону курсора».
            glm::vec3 dir(aim_dir);
            if (glm::dot(dir, dir) < 1e-8f) {
                dir = cam_forward_xz;   // курсор «на игроке» — бей «вперёд»
            } else {
                dir = glm::normalize(dir);
            }
            strike_.count = resolve_strike(world, render_position(), dir,
                                           strike_.profile, capsule_shape_,
                                           strike_.bodies);
            attack_phase_ = AttackPhase::Recovery;
            attack_timer_ = strike_.profile.recovery;
        }
    } else {   // Recovery
        attack_timer_ -= dt;
        if (attack_timer_ <= 0.0f) {
            attack_phase_ = AttackPhase::None;
        }
    }

    // Wishdir: camera-relative WASD. W — cam_forward_xz, D — cam_right_xz;
    // диагонали нормализуем, чтобы бег по диагонали не был быстрее бега.
    glm::vec3 wish(0.0f);
    if (in.held[static_cast<std::size_t>(Action::MoveForward)]) wish += cam_forward_xz;
    if (in.held[static_cast<std::size_t>(Action::MoveBack)])    wish -= cam_forward_xz;
    if (in.held[static_cast<std::size_t>(Action::MoveRight)])   wish += cam_right_xz;
    if (in.held[static_cast<std::size_t>(Action::MoveLeft)])    wish -= cam_right_xz;
    const bool moving = glm::length(wish) > 0.0f;
    if (moving) {
        wish = glm::normalize(wish);
    }

    // Стамина (этап 4): спринт «заслуженный», не бесконечный. Тратится
    // ТОЛЬКО когда реально бежим: Shift нажат + есть движение + не присед
    // (в приседе Shift — стелс, не ускорение, см. ниже). 4.2: спринт
    // высаживает бак ДО НУЛЯ — на нуле латчится exhausted: красная фаза
    // с медленным регеном (5/с покой, 3/с ходьба). 4.2.2 (юзер: «красная
    // до примерно середины, потом опять жёлтая и можно бегать снова»):
    // фаза гаснет на СЕРЕДИНЕ шкалы (в 7.7 — половина эффективного капа,
    // см. ниже) — не на полном баке. Частичная трата — обычные регены
    // 15/8. Мигания у порога нет: exhausted-реген 5 < дрейн 20 — из
    // середины спринт уводит вниз только к нолю, флаг снова латчится там.
    const bool sprint_held = in.held[static_cast<std::size_t>(Action::Sprint)];
    const bool sprint_active = !exhausted_ && sprint_held && moving && !crouching_;
    if (sprint_active) {
        stamina_ -= tune_.stamina_sprint_drain * dt;
        if (stamina_ <= 0.0f) {
            stamina_ = 0.0f;
            exhausted_ = true;   // выдохся до конца: красная фаза
        }
    } else {
        // Реген: покой/присед 15/с, ходьба 8/с; выдохшему — 5/с и 3/с:
        // «отдышаться» после нуля — долгий процесс до середины шкалы.
        // Этап 7.7: эффективный кап стамины и реген × множители
        // дебаффов смертей (set_vitals от App). Середина шкалы (гаснет
        // выдох) — половина ЭФФЕКТИВНОГО капа: смысл 4.2.2 сохранён на
        // любой урезанной шкале.
        const float regen = exhausted_
            ? ((!moving || crouching_)
                ? tune_.stamina_regen_idle_exhausted
                : tune_.stamina_regen_walk_exhausted)
            : ((!moving || crouching_)
                ? tune_.stamina_regen_idle    // покой и присед-отдых
                : tune_.stamina_regen_walk);  // шаг: лёгкое восстановление
        stamina_ = std::min(stamina_ + regen * regen_mul_ * dt, stamina_max_);
        if (exhausted_ && stamina_ >= stamina_max_ * 0.5f) {
            exhausted_ = false;   // дошёл до середины: бег снова честный
        }
    }

    // Целевая скорость: присед < ходьба < спринт. Спринт в приседе —
    // не спринт: GDD-стелс читается как «тихо и медленно». Спринт при
    // пустом баке — тоже не спринт: скорость ходьбы при зажатом Shift.
    // В фазах удара (этап 5) движение придушено: замах «прощупать»
    // шагом можно, рывок сквозь строй — нет.
    float target_speed = tune_.walk_speed;
    if (crouching_) {
        target_speed = tune_.crouch_speed;
    } else if (sprint_active) {
        target_speed = tune_.sprint_speed;
    }
    if (attack_phase_ != AttackPhase::None) {
        target_speed *= tune_.attack_move_factor;
    }

    // Экспоненциальный разгон: за tau скорость догоняет цель на ~63%.
    // Воздушного управления больше нет (нет прыжков), но dt-цепочка
    // одинаковая — сглаживание работает и на сходе с уступа.
    const float k = 1.0f - std::exp(-dt / tune_.accel_tau);

    b3Vec3 vel = b3Body_GetLinearVelocity(body_);
    vel.x += (wish.x * target_speed - vel.x) * k;
    vel.z += (wish.z * target_speed - vel.z) * k;
    b3Body_SetLinearVelocity(body_, vel);

    // ── Этап 7.5: куда смотрит герой + bob походки ─────────────────
    // Facing — к ПРИЦЕЛУ (aim_dir = курсор→пол от героя, App передаёт
    // каждый шаг): удар идёт туда же (этап 5, resolve по aim) — модель
    // показывает направление удара и СТОЯ (запрос юзера: «не видно,
    // куда он смотрит»). Вырожденный прицел (курсор «на герое», нулевой
    // вектор) — держим прошлый yaw: не дёргаемся на месте. Конвенция —
    // как у врагов (atan2(x, z), модель лицом +Z): общая математика,
    // общий рендер-путь draw_model_at.
    if (glm::dot(aim_dir, aim_dir) >= 1e-8f) {
        facing_yaw_ = std::atan2(aim_dir.x, aim_dir.z);
    }
    // Bob (план §6.1 «синусом»): фаза набирается ПРОЙДЕННЫМИ МЕТРАМИ —
    // герой стоит, фаза стоит (качание не «от секунд»); амплитуда
    // входит/уходит экспонентой по скорости — разгон честный, на покое
    // покачивание уходит. Скорость — фактическая (после записи): упёрся
    // в стену — скорость ~0 — не «идёт» и не качается.
    const float speed_xz = std::sqrt(vel.x * vel.x + vel.z * vel.z);
    const float bob_target =
        glm::clamp(speed_xz / tune_.walk_speed, 0.0f, 1.0f);
    bob_amount_ += (bob_target - bob_amount_) * (1.0f - std::exp(-dt / 0.18f));
    bob_phase_ += speed_xz * dt * (6.2831853f / tune_.bob_stride);
}

void Player::set_vitals(float stamina_max, float regen_mul) {
    // Этап 7.7 (GDD §4.2): новый эффективный максимум и реген. Бак
    // восстанавливаем до НОВОГО капа — смерть/сон = «проснулся»: без
    // красной фазы и с полным (пусть и урезанным) баком.
    stamina_max_ = stamina_max > 0.0f ? stamina_max : 0.0f;
    regen_mul_ = regen_mul > 0.0f ? regen_mul : 0.0f;
    stamina_ = stamina_max_;
    exhausted_ = false;
}

float Player::current_height() const {
    const float half = crouching_ ? tune_.crouch_half_height : tune_.stand_half_height;
    return 2.0f * (half + tune_.radius);
}

glm::vec3 Player::render_position() const {
    const b3Pos pos = b3Body_GetPosition(body_);
    return glm::vec3(static_cast<float>(pos.x),
                      static_cast<float>(pos.y),
                      static_cast<float>(pos.z));
}

glm::vec3 Player::render_half_extents() const {
    // Визуальный бокс по габаритам капсулы (вместо 12-гранной геометрии):
    // узкий по XZ, полный рост по Y — читается как силуэт, не как ящик.
    const float half = crouching_ ? tune_.crouch_half_height : tune_.stand_half_height;
    return glm::vec3(tune_.radius, half + tune_.radius, tune_.radius);
}

bool Player::rebuild_capsule(PhysicsWorld& world, bool crouch) {
    // Ноги должны остаться на земле: центр капсулы сидит на
    // half_height + radius над полом; при смене роста смещаем центр
    // на разницу половин, сохраняя контакт с полом без подброса.
    const float new_half = crouch ? tune_.crouch_half_height
                                  : tune_.stand_half_height;
    const float old_half = crouching_ ? tune_.crouch_half_height
                                      : tune_.stand_half_height;

    b3DestroyShape(capsule_shape_, /*updateBodyMass=*/true);

    b3Capsule capsule{};
    capsule.center1 = b3Vec3{0.0f, new_half, 0.0f};
    capsule.center2 = b3Vec3{0.0f, -new_half, 0.0f};
    capsule.radius = tune_.radius;

    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.density = 1.0f;
    shape_def.baseMaterial.friction = 0.1f;
    capsule_shape_ = b3CreateCapsuleShape(body_, &shape_def, &capsule);
    if (!b3Shape_IsValid(capsule_shape_)) {
        return false;   // Box3D отказал — остаёмся в прежнем состоянии
    }

    // Телепорт центра: ноги (низ капсулы) не двигаются, центр уходит вниз
    // на (old_half − new_half) при вставании... знак: center_new =
    // center_old − (old_half − new_half). Проверка: old=0.50, new=0.20
    // (сесть) → center −0.30: низ старой = c−0.85, новой = c−0.55−0.35.
    // Низ старой: (c−0.30) − (0.20+0.35) = c−0.85. Совпало — ноги на месте.
    b3Pos center = b3Body_GetPosition(body_);
    center.y -= (old_half - new_half);
    b3Body_SetTransform(body_, center, b3Quat_identity);

    crouching_ = crouch;
    b3Body_SetAwake(body_, true);   // новая капсула — пересчитать контакты
    return true;
}

float Player::bob_offset() const {
    // Этап 7.5: синус от фазы шагов × амплитуду тюнинга × «идём» (0..1);
    // |результат| никогда не выше bob_amplitude (кап проверяет тест).
    return std::sin(bob_phase_) * tune_.bob_amplitude * bob_amount_;
}

bool Player::can_stand(PhysicsWorld& world) const {
    // Стоячая капсула как proxy-облако из двух точек + радиус: overlap
    // с миром скажет, есть ли над головой место. origin — центр БУДУЩЕЙ
    // стоячей капсулы: ноги на месте, центр поднимается на разницу половин.
    // Проверка на числах: пол y=0, центр приседа 0.55, стоя 0.85;
    // 0.55 + (0.50 − 0.20) = 0.85 — совпало.
    //
    // Skin 2 см: соприкосновение с нулевым зазором (пол под ногами,
    // стена вплотную) НЕ должно блокировать вставание — уменьшаем радиус
    // и поднимаем origin; реальные препятствия (потолок в 30 см от
    // макушки при приседе) перекрывают Skin с запасом.
    constexpr float kStandSkin = 0.02f;
    const float stand_half = tune_.stand_half_height;
    const float crouch_half = tune_.crouch_half_height;
    const b3Pos center = b3Body_GetPosition(body_);
    const b3Pos origin{center.x,
                       static_cast<float>(center.y + (stand_half - crouch_half) + kStandSkin),
                       center.z};
    const b3Vec3 points[2] = {
        b3Vec3{0.0f, stand_half, 0.0f},
        b3Vec3{0.0f, -stand_half, 0.0f},
    };
    const b3ShapeProxy proxy{points, 2, tune_.radius - kStandSkin};

    StandQueryContext ctx{capsule_shape_, false};
    b3World_OverlapShape(world.world(), origin, &proxy,
                         b3DefaultQueryFilter(), stand_overlap_cb, &ctx);
    return !ctx.blocked;
}

bool Player::check_grounded(PhysicsWorld& world) const {
    const b3Pos pos = b3Body_GetPosition(body_);
    const float half = crouching_ ? tune_.crouch_half_height : tune_.stand_half_height;
    // Ноги капсулы — на half + radius ниже центра; рейкаст должен
    // проходить пол на запас grounded_skin, иначе на ровном полу промахнётся.
    const float dist = half + tune_.radius + tune_.grounded_skin;

    // Короткий рейкаст вниз. CastRayClosest игнорирует initial overlap,
    // поэтому собственная капсула в результат не попадает.
    const b3RayResult hit = b3World_CastRayClosest(
        world.world(), pos, b3Vec3{0.0f, -dist, 0.0f}, b3DefaultQueryFilter());
    return b3Shape_IsValid(hit.shapeId);
}

}  // namespace unav
