#pragma once
// Этап 1: изометрическая камера. Фиксированный ортографический взгляд:
// 45° по горизонтали, ~30° сверху (классика изометрии 2:1). Камера не
// вращается (GDD этого не требует), только следует за целью и зумит
// колесом. «Слабая перспектива» осознанно не вводится: ортографический
// взгляд даёт стабильные силуэты и проще в отладке.

#include <cstddef>

#include <glm/glm.hpp>

namespace unav {

class Camera {
public:
    // zoom_ — множитель орто-полуширины: 1.0 = базовый охват. Меньше = ближе.
    static constexpr float kZoomMin = 0.4f;
    static constexpr float kZoomMax = 2.5f;
    static constexpr float kZoomStep = 0.15f;   // за щелчок колеса
    static constexpr float kBaseHalfWidth = 12.0f;   // орто-полуширина при zoom=1, м
    static constexpr float kNearPlane = -60.0f;  // ортокамера: центр в target
    static constexpr float kFarPlane = 120.0f;

    // aspect = w/h окна; target — точка, за которой следим (метры, +Y вверх).
    void init(float aspect, const glm::vec3& target);

    // Плавное следование: камера догоняет цель с экспоненциальным сглаживанием.
    // dt — время с прошлого кадра (сек). После init() следует вызвать один раз.
    void update_follow(float dt, const glm::vec3& target);

    // Щелчки колеса: > 0 — приблизить (zoom уменьшается), < 0 — отдалить.
    void zoom(int wheel_clicks);

    // Пересчитать матрицы (вызывать после resize и на каждом кадре — дёшево).
    void rebuild();

    void set_aspect(float aspect) { aspect_ = aspect; }

    const glm::mat4& view() const { return view_; }
    const glm::mat4& projection() const { return proj_; }
    const glm::vec3& eye() const { return eye_; }
    const glm::vec3& target() const { return target_; }
    float zoom_level() const { return zoom_; }

    // Базис камеры в плоскости XZ (unit-векторы, y=0) — для camera-relative
    // движения: W двигает «вверх экрана» (в сторону взгляда), D — «вправо
    // экрана». Этап 2.2: WASD больше не привязан к мировым осям.
    glm::vec3 forward_xz() const;
    glm::vec3 right_xz() const;

private:
    float aspect_ = 16.0f / 9.0f;
    float zoom_ = 1.0f;           // множитель охвата
    glm::vec3 target_{0.0f};      // точка взгляда (плавно догоняет цель)
    glm::vec3 eye_{0.0f};
    glm::mat4 view_{1.0f};
    glm::mat4 proj_{1.0f};
};

}  // namespace unav
