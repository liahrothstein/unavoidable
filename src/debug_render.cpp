// Этап 0: отладочный рендер — треугольник. Проверяет весь конвейер:
// шейдеры → VAO/VBO → uniform → draw call. Никаких зависимостей от GLM
// (он появится на этапе 1 вместе с камерами), MVP тут — константные
// clip-space координаты.

#include "debug_render.h"

#include <cstdio>

namespace unav {

namespace {

// GL_* enum values come from the vendored glcorearb.h (included via gl_loader.h).

// Вершины в clip space; цвет — «кислотно»-зелёный, чтобы ловился в скриншотах.
const char* kVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 a_pos;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

const char* kFragSrc = R"GLSL(#version 330 core
out vec4 frag_color;
void main() {
    frag_color = vec4(0.20, 0.85, 0.25, 1.0);
}
)GLSL";

}  // namespace

unsigned DebugRender::compile_shader(unsigned type, const char* src) {
    unsigned shader = gl::CreateShader(type);
    gl::ShaderSource(shader, 1, &src, nullptr);
    gl::CompileShader(shader);
    int status = 0;
    gl::GetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == 0) {
        char log[1024];
        gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "unavoidable: shader compile error:\n%s\n", log);
        gl::DeleteShader(shader);
        return 0;
    }
    return shader;
}

bool DebugRender::init(std::size_t width, std::size_t height) {
    unsigned vs = compile_shader(GL_VERTEX_SHADER, kVertSrc);
    if (vs == 0) return false;
    unsigned fs = compile_shader(GL_FRAGMENT_SHADER, kFragSrc);
    if (fs == 0) {
        gl::DeleteShader(vs);
        return false;
    }

    program_ = gl::CreateProgram();
    gl::AttachShader(program_, vs);
    gl::AttachShader(program_, fs);
    gl::LinkProgram(program_);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);

    int status = 0;
    gl::GetProgramiv(program_, GL_LINK_STATUS, &status);
    if (status == 0) {
        char log[1024];
        gl::GetProgramInfoLog(program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "unavoidable: program link error:\n%s\n", log);
        return false;
    }

    // Треугольник по центру.
    const float verts[] = {
        -0.5f, -0.5f,
         0.5f, -0.5f,
         0.0f,  0.5f,
    };
    gl::GenVertexArrays(1, &vao_);
    gl::GenBuffers(1, &vbo_);
    gl::BindVertexArray(vao_);
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo_);
    gl::BufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    gl::VertexAttribPointer(0, 2, GL_FLOAT, 0, 2 * sizeof(float), nullptr);
    gl::EnableVertexAttribArray(0);
    gl::BindVertexArray(0);

    resize(width, height);
    std::printf("unavoidable: debug triangle ready (program=%u)\n", program_);
    return true;
}

void DebugRender::resize(std::size_t width, std::size_t height) {
    if (width == 0 || height == 0) {
        return;  // окно свёрнуто — не делим на ноль
    }
    gl::Viewport(0, 0, static_cast<int>(width), static_cast<int>(height));
}

void DebugRender::draw() {
    if (program_ == 0) {
        return;
    }
    gl::UseProgram(program_);
    gl::BindVertexArray(vao_);
    gl::DrawArrays(GL_TRIANGLES, 0, 3);
    gl::BindVertexArray(0);
}

}  // namespace unav
