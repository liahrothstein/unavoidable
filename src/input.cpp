// Этап 0: реализация карты действий. SDL3-специфика:
//  * SDL_EVENT_KEY_DOWN содержит key.repeat — игнорируем автоповтор;
//  * фаза «pressed» выставляется один раз, снимается в end_frame();
//  * Esc не в карте — это системное действие приложения (выход).

#include "input.h"

#include <cstddef>
#include <cstdio>

namespace unav {

Input::Input() {
    bind(SDLK_W, Action::MoveForward);
    bind(SDLK_A, Action::MoveLeft);
    bind(SDLK_S, Action::MoveBack);
    bind(SDLK_D, Action::MoveRight);
    bind(SDLK_LSHIFT, Action::Sprint);
    bind(SDLK_LCTRL, Action::Crouch);
    bind(SDLK_E, Action::Interact);
    bind(SDLK_I, Action::Inventory);
    bind(SDLK_M, Action::Map);
    bind(SDLK_R, Action::RespawnDummies);   // debug этапа 5: хилка манекеней
    bind_mouse(SDL_BUTTON_LEFT, Action::AttackLight);
    bind_mouse(SDL_BUTTON_RIGHT, Action::AttackHeavy);
}

void Input::bind(SDL_Keycode key, Action a) {
    if (key_bind_count_ < static_cast<int>(sizeof(key_binds_) / sizeof(key_binds_[0]))) {
        key_binds_[key_bind_count_++] = {key, a};
    }
}

void Input::bind_mouse(std::uint8_t button, Action a) {
    if (mouse_bind_count_ < static_cast<int>(sizeof(mouse_binds_) / sizeof(mouse_binds_[0]))) {
        mouse_binds_[mouse_bind_count_++] = {button, a};
    }
}

void Input::handle_event(const SDL_Event& ev) {
    const auto idx = [](Action a) { return static_cast<std::size_t>(a); };

    switch (ev.type) {
        case SDL_EVENT_KEY_DOWN: {
            if (ev.key.repeat) {
                return;  // автоповтор не должен генерить «нажатия»
            }
            for (int i = 0; i < key_bind_count_; ++i) {
                if (key_binds_[i].key == ev.key.key) {
                    state_.held[idx(key_binds_[i].action)] = true;
                    state_.pressed[idx(key_binds_[i].action)] = true;
                    return;
                }
            }
            return;
        }
        case SDL_EVENT_KEY_UP: {
            for (int i = 0; i < key_bind_count_; ++i) {
                if (key_binds_[i].key == ev.key.key) {
                    state_.held[idx(key_binds_[i].action)] = false;
                    state_.released[idx(key_binds_[i].action)] = true;
                    return;
                }
            }
            return;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            for (int i = 0; i < mouse_bind_count_; ++i) {
                if (mouse_binds_[i].button == ev.button.button) {
                    state_.held[idx(mouse_binds_[i].action)] = true;
                    state_.pressed[idx(mouse_binds_[i].action)] = true;
                    return;
                }
            }
            return;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            for (int i = 0; i < mouse_bind_count_; ++i) {
                if (mouse_binds_[i].button == ev.button.button) {
                    state_.held[idx(mouse_binds_[i].action)] = false;
                    state_.released[idx(mouse_binds_[i].action)] = true;
                    return;
                }
            }
            return;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            state_.mouse_x = ev.motion.x;
            state_.mouse_y = ev.motion.y;
            return;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            // Зум камеры (GDD: колесо — зум). y > 0 — вверх, y < 0 — вниз.
            state_.wheel += ev.wheel.y > 0 ? 1 : -1;
            return;
        }
        default:
            return;
    }
}

void Input::end_frame() {
    for (std::size_t i = 0; i < static_cast<std::size_t>(Action::Count); ++i) {
        state_.pressed[i] = false;
        state_.released[i] = false;
    }
    state_.wheel = 0;
}

}  // namespace unav
