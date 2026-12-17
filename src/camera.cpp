// Этап 1: реализация изометрической ортокамеры. Матрицы — glm, порядок
// столбцов дефолтный (GLM_CONFIG = right-handed, +Y вверх; clip z: -1..+1 —
// GLM_FORCE_DEPTH_ZERO_TO_ONE не задаём, OpenGL-конвенция).
//
// Направление взгляда фиксируем углами: 45° по горизонтали (азимут) и
// 30° сверху (элевация). Классическая изометрия — 35.26° («настоящая»
// изометрия, где куб выглядит идеальным шестиугольником), но игровая
// изометрия традиционно мягче — берём 30°: меньше сплющивание земли,
// больше вертикальных поверхностей видно, силуэты объектов читаются.

#include "camera.h"

#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

namespace unav {

namespace {

// Элевация камеры над горизонтом, радианы (~30°).
constexpr float kElevation = glm::radians(30.0f);
// Азимут вокруг вертикали, радианы (45°).
constexpr float kAzimuth = glm::radians(45.0f);

}  // namespace

void Camera::init(float aspect, const glm::vec3& target) {
    aspect_ = aspect;
    target_ = target;
    rebuild();
}

void Camera::update_follow(float dt, const glm::vec3& target) {
    // Экспоненциальное сглаживание: за время tau камера проходит ~63%
    // пути до цели. tau = 0.12 с — «пружинисто», без фантомной инерции.
    const float tau = 0.12f;
    const float t = 1.0f - std::exp(-dt / tau);   // [0..1), доля пути за кадр
    target_ += (target - target_) * t;
    rebuild();
}

void Camera::zoom(int wheel_clicks) {
    if (wheel_clicks == 0) {
        return;
    }
    // Колесо вверх (clicks > 0) — приблизить: охват падает. Плавно
    // ограничиваем: полный диапазон ~x6 (2.5/0.4), шаг 15% за щелчок.
    zoom_ *= std::pow(1.0f - kZoomStep, static_cast<float>(wheel_clicks));
    if (zoom_ < kZoomMin) zoom_ = kZoomMin;
    if (zoom_ > kZoomMax) zoom_ = kZoomMax;
    rebuild();
}

void Camera::rebuild() {
    // Глаз на сфере радиуса r вокруг target. Для ортокамеры радиус не влияет
    // на масштаб — важно только направление; берём дальний вынос, чтобы
    // сцена гарантированно легла в [near, far].
    const float r = 50.0f;
    const float horiz = std::cos(kElevation);      // проекция радиуса на плоскость XZ
    eye_ = target_ + glm::vec3(
        r * horiz * std::sin(kAzimuth),
        r * std::sin(kElevation),
        r * horiz * std::cos(kAzimuth));

    // lookAt: up = +Y; при элевации 30° взгляд никогда не параллелен up — ок.
    view_ = glm::lookAt(eye_, target_, glm::vec3(0.0f, 1.0f, 0.0f));

    // Ортографический бокс по охвату. Ширина фиксирована (изменяется зумом),
    // высота подстраивается под aspect — на узком окне сцена не обрезается.
    const float half_w = kBaseHalfWidth * zoom_;
    const float half_h = half_w / aspect_;
    // Центр проекционного бокса — глаз: near/far симметричны относительно
    // камеры, сцена перед глазом попадает в диапазон (kNearPlane..kFarPlane).
    proj_ = glm::ortho(-half_w, half_w, -half_h, half_h, kNearPlane, kFarPlane);
}

glm::vec3 Camera::forward_xz() const {
    // Куда «смотрит» камера, спроецированное на землю (W = вверх экрана).
    // Направление взгляда — target − eye; после проецирования на XZ
    // нормализуем (при элевации 30° горизонтальная доля ~0.866, не ноль).
    glm::vec3 f = target_ - eye_;
    f.y = 0.0f;
    return glm::normalize(f);
}

glm::vec3 Camera::right_xz() const {
    // «Право экрана» — X-ось камеры в базисе lookAt: s = cross(f, up)
    // (right-handed, +Y вверх). cross(up, f) давал бы «влево» — знак
    // проверен руками: для азимута 45° right = (0.71, 0, −0.71).
    const glm::vec3 f = forward_xz();
    return glm::normalize(glm::cross(f, glm::vec3(0.0f, 1.0f, 0.0f)));
}

}  // namespace unav
