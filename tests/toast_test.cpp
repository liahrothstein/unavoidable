// Этап 7.4, тест ленты уведомлений о подборе (PickupFeed + diff_loot_taken
// из toast). Логика чистая (без GL/SDL) — headless, как hover_test/loot_test.
// Критерии PASS:
//   1) push: новый тост с предметом/счётчиком/нулёвым возрастом; мусор
//      (None, n <= 0) игнорируется; at за границей не падает;
//   2) merge: повторный подбор ТОГО ЖЕ предмета доливает живой тост
//      (счётчик суммируется, возраст сбрасывается — плашки не плодятся);
//      другой предмет — отдельный тост, порядок «старый → новый»;
//   3) лента ограничена kMaxToasts: переполнение вытесняет САМОГО СТАРОГО,
//      наверху остаётся новейший;
//   4) tick: возраст растёт, протухшие (age >= kLifetime) удаляются,
//      живой на границе остаётся, tick(0) ничего не портит;
//   5) alpha_for: 0 при рождении (fade-in с нуля), рост на fade-in,
//      1 на плато, спад на fade-out, 0 за пределами жизни;
//   6) diff_loot_taken: частичный подбор (остаток в точке), полный
//      (пустой остаток), пустые входы, «после больше, чем до» не даёт
//      отрицательных тостов, стаки одного предмета суммируются.

#include <cstdio>
#include <vector>

#include "inventory.h"
#include "toast.h"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (ok) {
        std::printf("  ok: %s\n", what);
    } else {
        std::printf("  FAIL: %s\n", what);
        ++g_failures;
    }
}

}  // namespace

int main() {
    using namespace unav;
    std::printf("toast_test: PickupFeed + diff_loot_taken\n");

    // ── 1) push: новый тост, мусор, границы at ───────────────────────────
    {
        PickupFeed f;
        check(f.size() == 0, "свежая лента пуста");
        f.push(ItemId::Ration, 1);
        check(f.size() == 1 && f.at(0).item == ItemId::Ration &&
                  f.at(0).count == 1 && f.at(0).age == 0.0f,
              "push: предмет/счётчик/возраст");
        f.push(ItemId::None, 3);
        f.push(ItemId::Bone, 0);
        f.push(ItemId::Bone, -2);
        check(f.size() == 1, "мусорный push (None, 0, отрицательный) — игнор");
        check(f.at(99).item == ItemId::None && f.at(-1).item == ItemId::None,
              "at за границей — пустой тост, без падения");
    }

    // ── 2) merge: долив живого тоста того же предмета ───────────────────
    {
        PickupFeed f;
        f.push(ItemId::Bone, 2);
        f.tick(2.0f);
        f.push(ItemId::Bone, 3);
        check(f.size() == 1 && f.at(0).item == ItemId::Bone &&
                  f.at(0).count == 5 && f.at(0).age == 0.0f,
              "merge: счётчик долит (2+3=5), возраст сброшен");
        f.push(ItemId::Rag, 1);
        check(f.size() == 2 && f.at(0).item == ItemId::Bone &&
                  f.at(1).item == ItemId::Rag,
              "другой предмет — второй тост (порядок: старый → новый)");
    }

    // ── 3) вытеснение при переполнении ─────────────────────────────────
    {
        PickupFeed f;
        f.push(ItemId::Club, 1);     // 1 (вытеснится первым)
        f.push(ItemId::Knife, 1);    // 2 (вытеснится вторым)
        f.push(ItemId::Rope, 1);      // 3
        f.push(ItemId::Leather, 1);   // 4
        f.push(ItemId::Stick, 1);    // 5 — лента полна
        check(f.size() == PickupFeed::kMaxToasts,
              "лента заполняется ровно до kMaxToasts");
        f.push(ItemId::Rag, 1);
        f.push(ItemId::Torch, 1);
        check(f.size() == PickupFeed::kMaxToasts,
              "переполнение не растит ленту");
        check(f.at(0).item == ItemId::Rope && f.at(1).item == ItemId::Leather &&
                  f.at(4).item == ItemId::Torch,
              "вытеснены САМЫЕ СТАРЫЕ (дубина, нож), новейший наверху");
    }

    // ── 4) tick: старение и удаление протухших ──────────────────────────
    {
        PickupFeed f;
        f.push(ItemId::Ration, 1);
        f.tick(PickupFeed::kLifetime);
        check(f.size() == 0, "протухший тост удалён (age == kLifetime)");
        f.push(ItemId::Ration, 1);
        f.tick(PickupFeed::kLifetime - 0.01f);
        check(f.size() == 1 && f.at(0).age > 0.0f,
              "живой на границе остаётся, возраст вырос");
        f.tick(0.0f);
        f.tick(-1.0f);
        check(f.size() == 1 && f.at(0).age > 0.0f,
              "tick(0) и отрицательный dt ничего не портят");
        f.tick(0.02f);   // доводим возраст до kLifetime
        check(f.size() == 0, "доводка до kLifetime удаляет тост");
    }

    // ── 5) alpha_for: fade-in → плато → fade-out ────────────────────────
    {
        check(PickupFeed::alpha_for(-1.0f) == 0.0f,
              "отрицательный возраст — невидим");
        check(PickupFeed::alpha_for(0.0f) == 0.0f,
              "в момент push — fade-in с нуля");
        check(PickupFeed::alpha_for(PickupFeed::kFadeIn * 0.5f) <
                  PickupFeed::alpha_for(PickupFeed::kFadeIn),
              "fade-in растёт с возрастом");
        check(PickupFeed::alpha_for(1.0f) == 1.0f,
              "плато — полная непрозрачность");
        check(PickupFeed::alpha_for(PickupFeed::kLifetime -
                                    PickupFeed::kFadeOut * 0.5f) < 1.0f,
              "последние kFadeOut — угасание");
        check(PickupFeed::alpha_for(PickupFeed::kLifetime) == 0.0f,
              "в kLifetime — ноль");
    }

    // ── 6) diff_loot_taken: что реально перешло в инвентарь ──────────────
    {
        const std::vector<ItemStack> before = {
            ItemStack{ItemId::Ration, 3},
            ItemStack{ItemId::Bone, 5},
            ItemStack{ItemId::Rag, 2},
        };
        const std::vector<ItemStack> part = {
            ItemStack{ItemId::Ration, 1},
            ItemStack{ItemId::Rag, 2},
        };
        const std::vector<PickupDiff> d1 = diff_loot_taken(before, part);
        check(d1.size() == 2, "дифф: подобраны два типа предметов");
        bool ration_ok = false;
        bool bone_ok = false;
        for (const PickupDiff& d : d1) {
            if (d.item == ItemId::Ration && d.added == 2) {
                ration_ok = true;
            }
            if (d.item == ItemId::Bone && d.added == 5) {
                bone_ok = true;
            }
        }
        check(ration_ok && bone_ok,
              "дифф: паёк 3−1=2, кость 5−0=5 (тряпка осталась — её нет)");

        const std::vector<PickupDiff> d2 = diff_loot_taken(before, {});
        check(d2.size() == 3, "остаток пуст — все типы в диффе");
        bool full_ok = true;
        for (std::size_t i = 0; i < d2.size(); ++i) {
            full_ok = full_ok && d2[i].item == before[i].item &&
                      d2[i].added == before[i].count;
        }
        check(full_ok, "полный подбор: порядок before, added = count");

        check(diff_loot_taken({}, {}).empty(), "пусто → пусто — без тостов");
        check(diff_loot_taken(part, before).empty(),
              "«после больше, чем до» — отрицательных тостов нет");
        check(diff_loot_taken(before, before).empty(),
              "ничего не забрано — без тостов");

        const std::vector<ItemStack> two_bones = {
            ItemStack{ItemId::Bone, 2},
            ItemStack{ItemId::Bone, 3},
        };
        const std::vector<PickupDiff> d3 = diff_loot_taken(two_bones, {});
        check(d3.size() == 1 && d3[0].item == ItemId::Bone && d3[0].added == 5,
              "стаки одного предмета в диффе суммируются (2+3=5)");
    }

    if (g_failures == 0) {
        std::printf("toast_test: PASS\n");
    } else {
        std::printf("toast_test: %d FAIL\n", g_failures);
    }
    return g_failures == 0 ? 0 : 1;
}
