// Этап 0: загрузка функций OpenGL через SDL_GL_GetProcAddress.
// Почему не системные gl.h заголовки: dev-пакетов в целевой песочнице нет;
// типы PFNGL* взяты из vendored glcorearb.h (Mesa 25.0.7) — он включён через
// UNAV_GL_INCLUDE_DIR. Значения GL_* enum'ов продублированы литералами, чтобы
// не тащить весь glcorearb.h в каждый файл.

#include "gl_loader.h"

#include <cstdio>
#include <cstring>

namespace unav::gl {

PFNGLCLEARPROC Clear = nullptr;
PFNGLCLEARCOLORPROC ClearColor = nullptr;
PFNGLGENBUFFERSPROC GenBuffers = nullptr;
PFNGLDELETEBUFFERSPROC DeleteBuffers = nullptr;
PFNGLBINDBUFFERPROC BindBuffer = nullptr;
PFNGLBUFFERDATAPROC BufferData = nullptr;
PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer = nullptr;
PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
PFNGLUSEPROGRAMPROC UseProgram = nullptr;
PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog = nullptr;
PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog = nullptr;
PFNGLCREATESHADERPROC CreateShader = nullptr;
PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
PFNGLCOMPILESHADERPROC CompileShader = nullptr;
PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
PFNGLATTACHSHADERPROC AttachShader = nullptr;
PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
PFNGLDELETESHADERPROC DeleteShader = nullptr;
PFNGLDELETEPROGRAMPROC DeleteProgram = nullptr;
PFNGLENABLEPROC Enable = nullptr;
PFNGLDISABLEPROC Disable = nullptr;
PFNGLVIEWPORTPROC Viewport = nullptr;
PFNGLDRAWARRAYSPROC DrawArrays = nullptr;
PFNGLDRAWELEMENTSPROC DrawElements = nullptr;
PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays = nullptr;
PFNGLGETERRORPROC GetError = nullptr;
PFNGLGETSTRINGPROC GetString = nullptr;
PFNGLREADPIXELSPROC ReadPixels = nullptr;
PFNGLPIXELSTOREIPROC PixelStorei = nullptr;

// Этап 1.
PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
PFNGLUNIFORMMATRIX4FVPROC UniformMatrix4fv = nullptr;
// Этап 4: HUD-полоска (mat3x2).
PFNGLUNIFORMMATRIX3X2FVPROC UniformMatrix3x2fv = nullptr;
PFNGLUNIFORM3FPROC Uniform3f = nullptr;
PFNGLUNIFORM4FPROC Uniform4f = nullptr;   // этап 7.2: RGBA-тинт спрайтов лута
PFNGLUNIFORM1FPROC Uniform1f = nullptr;
PFNGLUNIFORM1IPROC Uniform1i = nullptr;
PFNGLGENTEXTURESPROC GenTextures = nullptr;
PFNGLBINDTEXTUREPROC BindTexture = nullptr;
PFNGLACTIVETEXTUREPROC ActiveTexture = nullptr;
PFNGLTEXIMAGE2DPROC TexImage2D = nullptr;
PFNGLTEXPARAMETERIPROC TexParameteri = nullptr;
PFNGLDELETETEXTURESPROC DeleteTextures = nullptr;
PFNGLDEPTHFUNCPROC DepthFunc = nullptr;
PFNGLDEPTHMASKPROC DepthMask = nullptr;
PFNGLBLENDFUNCPROC BlendFunc = nullptr;

// Этап 2: мипмапы GLB-текстур (изометрия видит модели под углом —
// min-filter без мипов мерцает на дистанции).
PFNGLGENERATEMIPMAPPROC GenerateMipmap = nullptr;

namespace {

template <typename T>
bool load(T& dst, const char* name, bool& ok) {
    // SDL_GL_GetProcAddress возвращает SDL_FunctionPointer (void*), как и GLAD.
    auto proc = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    if (proc == nullptr) {
        std::fprintf(stderr, "unavoidable: GL function missing: %s\n", name);
        ok = false;
    }
    dst = proc;
    return proc != nullptr;
}

}  // namespace

bool load_all() {
    bool ok = true;
    load(Clear, "glClear", ok);
    load(ClearColor, "glClearColor", ok);
    load(GenBuffers, "glGenBuffers", ok);
    load(DeleteBuffers, "glDeleteBuffers", ok);
    load(BindBuffer, "glBindBuffer", ok);
    load(BufferData, "glBufferData", ok);
    load(GenVertexArrays, "glGenVertexArrays", ok);
    load(BindVertexArray, "glBindVertexArray", ok);
    load(VertexAttribPointer, "glVertexAttribPointer", ok);
    load(EnableVertexAttribArray, "glEnableVertexAttribArray", ok);
    load(UseProgram, "glUseProgram", ok);
    load(GetShaderiv, "glGetShaderiv", ok);
    load(GetShaderInfoLog, "glGetShaderInfoLog", ok);
    load(GetProgramiv, "glGetProgramiv", ok);
    load(GetProgramInfoLog, "glGetProgramInfoLog", ok);
    load(CreateShader, "glCreateShader", ok);
    load(ShaderSource, "glShaderSource", ok);
    load(CompileShader, "glCompileShader", ok);
    load(CreateProgram, "glCreateProgram", ok);
    load(AttachShader, "glAttachShader", ok);
    load(LinkProgram, "glLinkProgram", ok);
    load(DeleteShader, "glDeleteShader", ok);
    load(DeleteProgram, "glDeleteProgram", ok);
    load(Enable, "glEnable", ok);
    load(Disable, "glDisable", ok);
    load(Viewport, "glViewport", ok);
    load(DrawArrays, "glDrawArrays", ok);
    load(DrawElements, "glDrawElements", ok);
    load(DeleteVertexArrays, "glDeleteVertexArrays", ok);
    load(GetError, "glGetError", ok);
    load(GetString, "glGetString", ok);
    load(ReadPixels, "glReadPixels", ok);
    load(PixelStorei, "glPixelStorei", ok);
    // Этап 1: uniform'ы, текстуры, depth.
    load(GetUniformLocation, "glGetUniformLocation", ok);
    load(UniformMatrix4fv, "glUniformMatrix4fv", ok);
    load(UniformMatrix3x2fv, "glUniformMatrix3x2fv", ok);   // HUD этапа 4
    load(Uniform3f, "glUniform3f", ok);
    load(Uniform4f, "glUniform4f", ok);   // этап 7.2: RGBA-тинт спрайтов лута
    load(Uniform1f, "glUniform1f", ok);
    load(Uniform1i, "glUniform1i", ok);
    load(GenTextures, "glGenTextures", ok);
    load(BindTexture, "glBindTexture", ok);
    load(ActiveTexture, "glActiveTexture", ok);
    load(TexImage2D, "glTexImage2D", ok);
    load(TexParameteri, "glTexParameteri", ok);
    load(DeleteTextures, "glDeleteTextures", ok);
    load(DepthFunc, "glDepthFunc", ok);
    load(DepthMask, "glDepthMask", ok);
    load(BlendFunc, "glBlendFunc", ok);
    // Этап 2: мипмапы GLB-текстур.
    load(GenerateMipmap, "glGenerateMipmap", ok);
    return ok;
}

}  // namespace unav::gl
