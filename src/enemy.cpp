// Этап 6: реализация врага (GDD раздел 5.3). Ключевые решения:
//  * тело — та же капсула Box3D, что у манекена: удары игрока (этап 5)
//    работают без изменений, hit — через resolve_strike;
//  * ФСМ — 5 состояний (патруль/агр/атака/возврат + Search-память
//    цели), зрение/слух GDD-концепт упрощён до сфер: агро-радиус
//    у лучника длиннее — он «зорче»);
//  * удар по игроку: враг НЕ тратит стамину (это боёвка игрока),
//    таймеры — cooldown (между) и windup (замах, читается стойкой);
//  * смерть = деспаун тела + кость-дроп на месте смерти (валюта
//    бартера этапа 8: GDD «дроп: кости 100%»).

#include "enemy.h"

#include <cmath>

namespace unav {

bool Enemy::init(PhysicsWorld& world, const EnemyProfile& profile,
                 const glm::vec3& pos, const glm::vec3* patrol, int patrol_len) {
    prof_ = profile;
    hp_ = prof_.max_hp;
    home_ = pos;
    patrol_len_ = patrol_len < 8 ? patrol_len : 8;
    for (int i = 0; i < patrol_len_; ++i) {
        patrol_[i] = patrol[i];
    }
    render_pos_ = pos;
    // Память цели: старт LKP = своё место (пока не видел — «искать
    // вокруг дома»); первый же чистый LOS перезапишет.
    last_seen_ = pos;

    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_dynamicBody;
    def.position.x = pos.x;
    def.position.y = pos.y + 0.95f;   // центр капсулы над полом
    def.position.z = pos.z;
    def.motionLocks.angularX = true;
    def.motionLocks.angularY = true;
    def.motionLocks.angularZ = true;
    body_ = b3CreateBody(world.world(), &def);
    if (!b3Body_IsValid(body_)) {
        return false;
    }
    b3Capsule capsule{};
    capsule.center1 = b3Vec3{0.0f, 0.50f, 0.0f};
    capsule.center2 = b3Vec3{0.0f, -0.50f, 0.0f};
    capsule.radius = prof_.render_half.x;
    b3ShapeDef shape_def = b3DefaultShapeDef();
    shape_def.density = 2.0f;
    // 0.6 запирал капсулу об грань камня при обходе (тангенс-скорость
    // гасилась трением о контакт — враг «замирал» в контакте). Игрок
    // со своими 0.1 скользит вдоль камней свободно: враг движется
    // той же velocity-моделью — ставим тоже низкое трение.
    shape_def.baseMaterial.friction = 0.1f;
    const b3ShapeId shape = b3CreateCapsuleShape(body_, &shape_def, &capsule);
    return b3Shape_IsValid(shape);
}

void Enemy::fixed_update(PhysicsWorld& world, float dt,
                          const glm::vec3& player_pos,
                          const glm::vec3& player_vel,
                          float& out_player_damage, bool& out_player_kick) {
    if (!alive_ || !has_body()) {
        return;
    }
    out_player_damage = 0.0f;
    out_player_kick = false;

    const glm::vec3 me = render_position();
    const float dist = glm::length(glm::vec2(me.x - player_pos.x, me.z - player_pos.z));
    const float aggro = prof_.ranged ? prof_.aggro_radius_ranged : prof_.aggro_radius;
    // Слух: бег игрока в агро-радиусе ×1.5 тоже будит (GDD §2.4).
    const bool heard_running =
        glm::length(glm::vec2(player_vel.x, player_vel.z)) > 4.5f && dist < aggro * 1.5f;
    // Зрение (ревью юзера: «видят сквозь стены»): агр только при
    // чистом луче глаза-врага → груди игрока. Слышно и сквозь стену
    // (звук огибает), но бег будит ЛИШЬ на близкой дистанции ×1.5.
    const bool can_see = line_of_sight(world, me, player_pos);

    // ПАМЯТЬ ЦЕЛИ: пока луч зрения чист — каждый шаг запоминаем,
    // ГДЕ игрок. Потеряем зрение (спрятался за камнем) — Search
    // идёт к этой позиции, а не «мгновенно забывает» (ревью юзера).
    // Слух позицию НЕ пишет: звук не пеленг — только «рядом возня».
    if (can_see) {
        last_seen_ = player_pos;
    }

    switch (state_) {
    case EnemyState::Patrol: {
        if ((dist < aggro && can_see) || heard_running) {
            // Слух будит: позиция шума = «где слышал» — Search после
            // потери зрения стартует оттуда (идти разбираться к месту
            // шума); при чистом зрении тут же перезапишется по LOS.
            last_seen_ = player_pos;
            state_ = EnemyState::Aggro;
            break;
        }
        // Ревью юзера: «патруль = А→Б и всё» — три корня и фиксы:
        // 1) ПИНГ-ПОНГ, не кольцо: дошёл до Б — разворот к А
        //    (туда-обратно, как живой обходчик территории).
        // 2) ПАУЗА на точке: осматривается kPause секунд (не
        //    дёргается разворотом мгновенно).
        // 3) ЗАСТОЙ: если к точке не пробиться (порог 0.5 м
        //    недостижим из-за камня/стены) — kStuck сек и переключить
        //    точку: раньше враг вечно «дошёл почти до Б и замер».
        if (patrol_len_ > 0) {
            const glm::vec3& target = patrol_[patrol_idx_];
            const float to_target =
                glm::length(glm::vec2(target.x - me.x, target.z - me.z));
            if (pause_timer_ > 0.0f) {
                // Стоим на точке, «осматриваемся».
                pause_timer_ -= dt;
                stop_moving();
            } else if (to_target < 0.5f) {
                // Точка достигнута: пауза и разворот (пинг-понг).
                pause_timer_ = kPatrolPause;
                advance_patrol();
            } else {
                // Сторона обхода — к СЛЕДУЮЩЕЙ точке патруля (ревью:
                // «обходить в сторону следующей точки»): знак креста
                // (текущая цель → следующая) подсказывает рулению.
                const glm::vec3 next = patrol_[next_patrol_index()];
                const glm::vec2 to_t(target.x - me.x, target.z - me.z);
                const glm::vec2 to_n(next.x - me.x, next.z - me.z);
                const float cross = to_t.x * to_n.y - to_t.y * to_n.x;
                const bool avoiding =
                    move_towards(world, target, prof_.walk_speed, dt,
                                 cross != 0.0f ? glm::sign(cross) : 0.0f);
                // «Почти у точки» с обходом: 0.5-м порог недостижим
                // (камень НА точке), но враг рядом в 1.5 м и кружит.
                // kNear сек орбиты → считаем точку «посещённой».
                // В САМОМ обходе не тикает: обход = движение живо,
                // мимо «орбиты» враг как раз и проходит камень.
                if (to_target < 1.5f && !avoiding) {
                    near_timer_ += dt;
                    if (near_timer_ > kPatrolNear) {
                        advance_patrol();
                        pause_timer_ = kPatrolPause;
                        break;
                    }
                } else {
                    near_timer_ = 0.0f;
                }
                // Застой: расстояние к точке не падает — путь
                // перегорожен. kPatrolStuck сек → следующая точка.
                // ПОКА ИДЁТ ОБХОД не тикает: кружение вокруг камня
                // временно ОТДАЛЯЕТ от точки (обход ≠ застой — иначе
                // stuck саботировал честный обход через 2.5 с).
                if (!avoiding && to_target > stuck_dist_ - 0.05f) {
                    stuck_timer_ += dt;
                    if (stuck_timer_ > kPatrolStuck) {
                        advance_patrol();
                    }
                } else {
                    stuck_timer_ = 0.0f;
                }
                stuck_dist_ = to_target;
            }
        }
        break;
    }
    case EnemyState::Aggro: {
        // Поводок: игрок сбежал за радиус ×1.6 — домой.
        if (dist > aggro * 1.6f) {
            state_ = EnemyState::Return;
            break;
        }
        // Потеря зрения (спрятался за камнем/стеной) — НЕ «мгновенное
        // забывание» (ревью юзера: «лучник сразу же забывает»):
        // kAggroMemory секунд ПОМНИМ — Search идёт к последней
        // виденной позиции и осматривается; увидели снова — мгновенно
        // сюда же (Search проверяет зрение каждый шаг).
        if (!can_see) {
            memory_timer_ = kAggroMemory;
            state_ = EnemyState::Search;
            break;
        }
        if (in_range(player_pos)) {
            state_ = EnemyState::Attack;
            attack_timer_ = 0.0f;   // сразу замах
            break;
        }
        move_towards(world, player_pos, prof_.chase_speed, dt);
        break;
    }
    case EnemyState::Attack: {
        // Выстрел/удар требует ЧИСТОГО ПУТИ (ревью: «за препятствием
        // лучник всё равно достаёт»): LOS-глаз мог видеть игрока над
        // камнем, но выстрел из руки в грудь валун перехватывает.
        // can_see — зрение (глаз 1.6 м), shot_clear — путь пули
        // (рука → грудь). Укрытие блокирует ОБА: урон не проходит.
        if (!in_range(player_pos) || !can_see ||
            !shot_line_clear(world, me, player_pos)) {
            state_ = EnemyState::Aggro;
            windup_timer_ = 0.0f;
            break;
        }
        // Стоим на месте: скорость в ноль — иначе капсула «плыла»
        // после выхода из погони (ревью: «преследуют как-то странно»).
        stop_moving();
        face_to(player_pos);
        if (windup_timer_ > 0.0f) {
            windup_timer_ -= dt;
            if (windup_timer_ <= 0.0f) {
                // Удар дошёл: урон игроку (замах кончился, игрок мог
                // успеть отойти — тогда промах, GDD «цена ошибки»).
                // ПУТЬ СНОВА проверяем: за время замаха (0.5-0.7 с)
                // игрок мог спрятаться за камень — стреляем «в стену».
                if (in_range(player_pos) &&
                    shot_line_clear(world, me, player_pos)) {
                    out_player_damage = prof_.attack_damage;
                    out_player_kick = prof_.kick_speed > 0.0f;
                }
                attack_timer_ = prof_.attack_cooldown;
            }
        } else if (attack_timer_ > 0.0f) {
            attack_timer_ -= dt;
        } else {
            windup_timer_ = prof_.attack_windup;
        }
        break;
    }
    case EnemyState::Search: {
        // ПАМЯТЬ ЦЕЛИ (ревью юзера: «за камнем лучник сразу же
        // забывает»): kAggroMemory секунд после потери зрения идём
        // к ПОСЛЕДНЕЙ виденной позиции (last_seen_), дойдя — стоим
        // и осматриваемся. Увидели снова (луч чист) — мгновенно в
        // погоню. Память истекла / игрок убежал за поводок aggro×1.6 —
        // домой. Бег игрока рядом «подзаряжает» память (слышу возню —
        // подозрительность держится), но позицию по звуку НЕ пишем.
        if (dist < aggro && can_see) {
            state_ = EnemyState::Aggro;
            break;
        }
        if (dist > aggro * 1.6f) {   // поводок и тут
            state_ = EnemyState::Return;
            break;
        }
        if (heard_running && dist < aggro * 1.5f) {
            memory_timer_ = kAggroMemory;   // слышу возню — помню
        } else {
            memory_timer_ -= dt;
        }
        if (memory_timer_ <= 0.0f) {
            state_ = EnemyState::Return;   // память истекла — домой
            break;
        }
        const glm::vec2 to_lkp(last_seen_.x - me.x, last_seen_.z - me.z);
        if (glm::length(to_lkp) > kSearchArrive) {
            // Бегом к последней виденной позиции (охота, не прогулка).
            move_towards(world, last_seen_, prof_.chase_speed, dt);
        } else {
            // Дошли: стоим, «осматриваемся» остаток памяти.
            stop_moving();
        }
        break;
    }
    case EnemyState::Return: {
        // Снова увидел (чистый луч) по пути домой — новая погоня.
        if (dist < aggro && can_see) {
            state_ = EnemyState::Aggro;
            break;
        }
        if (glm::length(glm::vec2(home_.x - me.x, home_.z - me.z)) < 0.6f) {
            state_ = EnemyState::Patrol;
            break;
        }
        move_towards(world, home_, prof_.walk_speed, dt);
        break;
    }
    }
}

bool Enemy::take_hit(PhysicsWorld& world, float damage) {
    if (!alive_) {
        return false;
    }
    hp_ -= damage;
    if (hp_ <= 0.0f) {
        hp_ = 0.0f;
        alive_ = false;
        // Дроп: кость на месте смерти (GDD: кости 100%).
        drop_ = BoneDrop{render_position(), false};
        has_drop_ = true;
        b3DestroyBody(body_);
        return true;
    }
    // Удар по врагу возвращает его в погоню (если патрулировал/искал/
    // возвращался): «разбудили» — агриться, GDD-ФСМ без отдельного
    // stun-состояния. Search тут же уйдёт в погоню, если увидит.
    if (state_ == EnemyState::Patrol || state_ == EnemyState::Return ||
        state_ == EnemyState::Search) {
        state_ = EnemyState::Aggro;
    }
    return false;
}

glm::vec3 Enemy::render_position() const {
    if (!has_body()) {
        return render_pos_;
    }
    const b3Pos pos = b3Body_GetPosition(body_);
    render_pos_ = glm::vec3(static_cast<float>(pos.x), static_cast<float>(pos.y),
                             static_cast<float>(pos.z));
    return render_pos_;
}

void Enemy::face_to(const glm::vec3& target) {
    // Yaw «лицом к цели» — рендеру (atan2 xz) задаёт App; тут ничего.
    (void)target;
}

bool Enemy::move_towards(PhysicsWorld& world, const glm::vec3& target,
                         float speed, float dt, float sign_hint) {
    // Ходьба к цели С ОБХОДОМ препятствий (ревью юзера: «камень или
    // стена на пути — обходить в сторону следующей точки патруля»).
    // Возвращает true, если начали обход (прямой ус занят) — Patrol
    // тогда не тикает stuck/near (кружение вокруг камня временно
    // ОТДАЛЯЕТ от точки: обход ≠ застой).
    // НЕ трогаем Y (ревью: «преследуют как-то странно»): старый код
    // задавал vel.y = 0 каждый шаг — «замораживал» капсулу в воздухе.
    const glm::vec3 me = render_position();
    const glm::vec2 to(target.x - me.x, target.z - me.z);
    const float len = glm::length(to);
    if (len < 1e-4f) {
        stop_moving();
        return false;
    }
    const glm::vec2 want = glm::normalize(to);
    // Режим «вдоль стены» (широкая плита: усы 45°/90° чисты у
    // центра стены, но цель тянет обратно к стене — враг «плавал»
    // по z без края). Ключение: прямой ус занят 1.2 с (путь к цели
    // блокирован, но усы «почти чисты» — это стена, не камень).
    // Выход: прямой ус чист (обошли край) или таймаут kWallFollow.
    const bool straight_blocked = feeler_blocked(world, me, want, kAvoidAhead);
    if (wall_follow_ > 0.0f) {
        if (!straight_blocked || wall_follow_ > kWallFollow) {
            wall_follow_ = 0.0f;   // край стены пройден (или надоело)
            avoid_side_ = 0.0f;
        }
    } else if (straight_blocked && follow_timer_ > 1.2f) {
        // Слишком долго «почти у стены»: включаем обход вдоль.
        wall_follow_ = 0.01f;   // активен
        follow_timer_ = 0.0f;
    }
    if (!straight_blocked && follow_timer_ > 0.0f) {
        follow_timer_ = 0.0f;   // чисто — сбрасываем накопление
    } else if (straight_blocked) {
        follow_timer_ += dt;
    }
    // Направление хода:
    glm::vec2 dir;
    if (wall_follow_ > 0.0f) {
        // Вдоль стены: 90° от цели, сторона гистерезисом (или hint).
        const glm::vec2 left(-want.y, want.x);
        const float side = avoid_side_ != 0.0f ? avoid_side_
                          : (sign_hint >= 0.0f ? 1.0f : -1.0f);
        avoid_side_ = side;
        dir = left * side;
        wall_follow_ += dt;
    } else {
        const AvoidDir av = avoid_direction(world, me, want, sign_hint);
        dir = av.dir;
        if (av.dead_end) {
            // Тупик по всем усам: отступаем — пол скорости назад (не
            // втискиваться в препятствие; капсула отходит, усы чистят).
            dir = -want;
        }
    }
    const glm::vec2 v = dir * speed;
    // Текущий Y сохраняем: гравитация/осадка продолжают жить.
    const b3Vec3 cur = b3Body_GetLinearVelocity(body_);
    b3Body_SetLinearVelocity(body_, b3Vec3{v.x, cur.y, v.y});
    b3Body_SetAwake(body_, true);
    (void)dt;
    return straight_blocked;
}

bool Enemy::feeler_blocked(PhysicsWorld& world, const glm::vec3& from,
                           const glm::vec2& dir, float len) const {
    // «Ус»: луч из ПОЯСА — НА 0.35 НИЖЕ центра капсулы (≈0.5 м над
    // полом): ниже валуна ростом 1 м (луч на 1.4 «перепрыгивал»
    // камень — капсула упиралась, ус не видел), выше пола. Собственная
    // капсула не мешает (CastRayClosest игнорирует initial overlap).
    const b3Pos origin{from.x, from.y - 0.35f, from.z};
    const b3Vec3 delta{dir.x * len, 0.0f, dir.y * len};
    const b3RayResult hit =
        b3World_CastRayClosest(world.world(), origin, delta, b3DefaultQueryFilter());
    return hit.hit && hit.fraction < kAvoidGiveUp;
}

Enemy::AvoidDir Enemy::avoid_direction(PhysicsWorld& world, const glm::vec3& from,
                                        const glm::vec2& want, float sign_hint) {
    // Порядок обхода: сперва «ус» прямо; занято → веер по сторонам.
    // ГИСТЕРЕЗИС: если сторона уже выбрана (avoid_side_) и её усы
    // чисты — идём ей; знак креста к след. точке патруля лишь
    // ПРЕДЛАГАЕТ сторону при первом выборе (на коллинеарном A↔B
    // он шумит ±ε каждый шаг — сторона мигала, враг вибрировал на
    // месте: vel ±1.7 попеременно при стоящей позе).
    if (!feeler_blocked(world, from, want, kAvoidAhead)) {
        avoid_side_ = 0.0f;   // прямо чисто — сторона сброшена
        return {want, false};
    }
    const glm::vec2 left(-want.y, want.x);
    // Сторона выбора: гистерезис, иначе hint, иначе право.
    float side = avoid_side_;
    if (side == 0.0f) {
        side = sign_hint >= 0.0f ? 1.0f : -1.0f;
    }
    // Прежде чем искать: может, «прямо вбок» (90°) выбранной стороны
    // чисто — тангенс к грани камня, самый естественный обход.
    for (int tier = 0; tier < 3; ++tier) {
        const float a = glm::radians(static_cast<float>(kAvoidAngles[tier]));
        const float sa = glm::sin(a);
        const float ca = glm::cos(a);
        // Сначала выбранная сторона, потом противоположная.
        for (int s = 0; s < 2; ++s) {
            const float this_side = (s == 0 ? side : -side);
            const glm::vec2 dir = glm::normalize(
                want * ca + left * (sa * this_side));
            if (!feeler_blocked(world, from, dir, kAvoidSide)) {
                avoid_side_ = this_side;   // закрепить сторону
                return {dir, false};
            }
        }
        // Обе стороны этого угла заняты — круче.
    }
    // Полный тупик: сброс стороны (после ухода от камня выберем заново).
    avoid_side_ = 0.0f;
    return {{}, true};
}

void Enemy::advance_patrol() {
    patrol_idx_ = next_patrol_index();
    if (patrol_len_ > 1) {
        if (!patrol_backward_ && patrol_idx_ == patrol_len_ - 1) {
            patrol_backward_ = true;
        } else if (patrol_backward_ && patrol_idx_ == 0) {
            patrol_backward_ = false;
        }
    }
    stuck_timer_ = 0.0f;
    stuck_dist_ = 1e9f;
    near_timer_ = 0.0f;
    follow_timer_ = 0.0f;
    wall_follow_ = 0.0f;
    // Сторона обхода — заново (новая цель, старая сторона может
    // вести в тупик; выбор по кресту к СЛЕДУЮЩЕЙ точке).
    avoid_side_ = 0.0f;
}

void Enemy::stop_moving() {
    // Горизонталь в ноль, вертикаль — как есть (гравитация дальше).
    const b3Vec3 cur = b3Body_GetLinearVelocity(body_);
    b3Body_SetLinearVelocity(body_, b3Vec3{0.0f, cur.y, 0.0f});
    b3Body_SetAwake(body_, true);
}

int Enemy::next_patrol_index() const {
    // Пинг-понг (ревью юзера: «ходили туда и обратно»): на краях
    // маршрута разворот направления. A→B→A→B… — не кольцо A→B→C→A.
    // 1 точка = «стойка на посту» (index 0 всегда).
    if (patrol_len_ <= 1) {
        return 0;
    }
    if (patrol_backward_) {
        return patrol_idx_ > 0 ? patrol_idx_ - 1 : patrol_idx_ + 1;
    }
    if (patrol_idx_ + 1 < patrol_len_) {
        return patrol_idx_ + 1;
    }
    return patrol_idx_ - 1;
}

bool Enemy::line_of_sight(const PhysicsWorld& world, const glm::vec3& from,
                          const glm::vec3& to) const {
    // Зрение (ревью юзера: «видят игрока через стены»): луч глаз
    // врага (центр капсулы, «рост» ~1.7) → грудь игрока (на 1.0 м
    // над полом). Статические стены/пропы перекрывают луч → не видим.
    // Собственная капсула в miss не попадает: CastRayClosest игнорирует
    // initial overlap (начало внутри своей формы — как grounded-чек
    // игрока в player.cpp).
    const glm::vec3 eye(from.x, from.y + 0.75f, from.z);
    const glm::vec3 chest(to.x, to.y + 1.0f, to.z);
    const b3Vec3 delta{chest.x - eye.x, chest.y - eye.y, chest.z - eye.z};
    const b3Pos origin{eye.x, eye.y, eye.z};
    const b3RayResult hit =
        b3World_CastRayClosest(world.world(), origin, delta, b3DefaultQueryFilter());
    // Промах луча = чисто; попадание = стена/проп на пути.
    // Регрессия ревью-5 («враги не бьют»): луч мог чиркнуть
    // ДИНАМИЧЕСКУЮ капсулу ИГРОКА (цель!) или соседа-врага и
    // «ослепнуть» — это не стена. Статика = блок, динамика = сквозь.
    if (!hit.hit) {
        return true;
    }
    const b3BodyId body = b3Shape_GetBody(hit.shapeId);
    return b3Body_GetType(body) == b3_dynamicBody;
}

bool Enemy::shot_line_clear(const PhysicsWorld& world, const glm::vec3& from,
                            const glm::vec3& to) const {
    // Луч выстрела (ревью юзера: «за препятствием лучник всё равно
    // достаёт»): ПЛОСКИЙ коридор на высоте 1.0 м над полом — торс
    // стоящего. Почему плоский: сегмент «рука 1.2 → грудь 1.5» нигде
    // не опускается ниже 1.2 — валун в 1 м ростом его НЕ перехватывает,
    // укрытие не работало бы. Плоский луч на 1.0 м: валун/плита/стена
    // ЛЮБОЙ высоты ≥1 м на отрезке блокирует попадание — спрятался,
    // стрела бьёт в камень. LOS-глаз (1.6 м) жив — враг ВИДИТ макушку
    // игрока над камнем и целится, но урона нет: честное укрытие.
    //
    // РЕГРЕССИЯ (ревью: «враги только преследуют и не бьют»): луч
    // упирался в ДИНАМИЧЕСКУЮ КАПСУЛУ ИГРОКА — цель и есть конец
    // отрезка, луч считал её «препятствием» и Attack вечно
    // откатывался в Aggro. Фикс: попадание в ДИНАМИЧЕСКОЕ тело —
    // не препятствие (игрок = «попал в цель», сосед-враг = «мимо,
    // тела заслоняют» — не важно, удар идёт по радиусу, а не по
    // лучу); блокирует ТОЛЬКО статика (валун/стена/плита).
    const glm::vec3 hand(from.x, kShotRayY, from.z);
    const glm::vec3 chest(to.x, kShotRayY, to.z);
    const b3Vec3 delta{chest.x - hand.x, 0.0f, chest.z - hand.z};
    const b3Pos origin{hand.x, hand.y, hand.z};
    const b3RayResult hit =
        b3World_CastRayClosest(world.world(), origin, delta, b3DefaultQueryFilter());
    if (!hit.hit) {
        return true;   // чисто
    }
    // Кто на пути? Статика (стена/валун/плита) = укрытие, динамика
    // (капсула игрока/соседа) = «не стена»: пробиваем мимо/сквозь.
    const b3BodyId body = b3Shape_GetBody(hit.shapeId);
    const b3BodyType body_type = b3Body_GetType(body);
    return body_type == b3_dynamicBody;
}

bool Enemy::in_range(const glm::vec3& player_pos) const {
    const glm::vec3 me = render_pos_;
    const float d = glm::length(glm::vec2(me.x - player_pos.x, me.z - player_pos.z));
    return d <= prof_.attack_range;
}

}  // namespace unav
