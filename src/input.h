#pragma once
// Этап 0: карта действий (input map) из GDD. Физические клавиши и кнопки мыши
// переводятся в семантические игровые действия: игра не знает раскладку,
// переназначение клавиш в будущем = правка одной таблицы.

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>

namespace unav {

enum class Action : std::uint8_t {
    MoveForward = 0,
    MoveBack,
    MoveLeft,
    MoveRight,
    Sprint,       // Shift — бег
    Crouch,       // LCtrl — присед для стелса (GDD 2.2: прыжков нет)
    Interact,     // E — взаимодействие
    Inventory,    // I — инвентарь
    Map,          // M — карта
    AttackLight,  // ЛКМ
    AttackHeavy,  // ПКМ
    RespawnDummies,  // R — debug этапа 5: хилка манекеней (не GDD-действие)
    Count,
};

struct InputState {
    bool held[static_cast<std::size_t>(Action::Count)] = {};
    bool pressed[static_cast<std::size_t>(Action::Count)] = {};  // true только в кадр нажатия
    bool released[static_cast<std::size_t>(Action::Count)] = {};
    float mouse_x = 0.0f;  // позиция курсора в окне
    float mouse_y = 0.0f;
    int wheel = 0;        // накопленные щелчки колеса за кадр (зум из GDD)
};

class Input {
public:
    Input();

    // Обновить состояние по событию SDL. Возвращает true, если событие — ввод.
    void handle_event(const SDL_Event& ev);

    // Вызывается в конце каждого фиксированного update: сбрасывает фронты
    // pressed/released, чтобы «нажатие» не повторялось на каждом шаге.
    void end_frame();

    const InputState& state() const { return state_; }

private:
    void bind(SDL_Keycode key, Action a);
    void bind_mouse(std::uint8_t button, Action a);

    // Физическая клавиша → действие; SDL_KEYCODE_MASK отбрасываем не будем —
    // таблица маленькая, линейный поиск достаточен на этапе 0.
    struct KeyBind {
        SDL_Keycode key;
        Action action;
    };
    KeyBind key_binds_[16];
    int key_bind_count_ = 0;

    struct MouseBind {
        std::uint8_t button;
        Action action;
    };
    MouseBind mouse_binds_[4];
    int mouse_bind_count_ = 0;

    InputState state_;
};

}  // namespace unav
