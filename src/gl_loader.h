#pragma once
// Этап 0: минимальный загрузчик функций OpenGL 3.3 core профиля.
// Системных dev-заголовков GL в целевой песочнице нет (только Mesa runtime),
// поэтому типы PFNGL* берём из vendored glcorearb.h (Mesa 25.0.7, путь задаётся
// через UNAV_GL_INCLUDE_DIR), а указатели получаем через SDL_GL_GetProcAddress —
// это штатный путь SDL3. khrplatform.h включается glcorearb.h автоматически.

// Windows: glcorearb.h включает <windows.h> БЕЗ защиты NOMINMAX (в отличие от
// SDL-заголовков, которые ставят её сами). Макросы min/max из windows.h
// разворачиваются даже после «glm::»/«std::» и ломают glm::min(vec3, vec3):
// MSVC даёт C2589 «недопустимая лексема справа от "::"» + C2676 «бинарный <».
// Guard обязан стоять ДО первого включения windows.h в TU. Этап 2.0.1.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <SDL3/SDL.h>

#include <GL/glcorearb.h>  // PFNGL* typedefs (vendored, Mesa 25.0.7)

#include <cstdint>

namespace unav::gl {

// Загруженные указатели на используемые функции GL 3.3 core (этап 0).
extern PFNGLCLEARPROC Clear;
extern PFNGLCLEARCOLORPROC ClearColor;
extern PFNGLGENBUFFERSPROC GenBuffers;
extern PFNGLDELETEBUFFERSPROC DeleteBuffers;
extern PFNGLBINDBUFFERPROC BindBuffer;
extern PFNGLBUFFERDATAPROC BufferData;
extern PFNGLGENVERTEXARRAYSPROC GenVertexArrays;
extern PFNGLBINDVERTEXARRAYPROC BindVertexArray;
extern PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer;
extern PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray;
extern PFNGLUSEPROGRAMPROC UseProgram;
extern PFNGLGETSHADERIVPROC GetShaderiv;
extern PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog;
extern PFNGLGETPROGRAMIVPROC GetProgramiv;
extern PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog;
extern PFNGLCREATESHADERPROC CreateShader;
extern PFNGLSHADERSOURCEPROC ShaderSource;
extern PFNGLCOMPILESHADERPROC CompileShader;
extern PFNGLCREATEPROGRAMPROC CreateProgram;
extern PFNGLATTACHSHADERPROC AttachShader;
extern PFNGLLINKPROGRAMPROC LinkProgram;
extern PFNGLDELETESHADERPROC DeleteShader;
extern PFNGLDELETEPROGRAMPROC DeleteProgram;
extern PFNGLENABLEPROC Enable;
extern PFNGLDISABLEPROC Disable;
extern PFNGLVIEWPORTPROC Viewport;
extern PFNGLDRAWARRAYSPROC DrawArrays;
extern PFNGLDRAWELEMENTSPROC DrawElements;
extern PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays;
extern PFNGLGETERRORPROC GetError;
extern PFNGLGETSTRINGPROC GetString;
extern PFNGLREADPIXELSPROC ReadPixels;
extern PFNGLPIXELSTOREIPROC PixelStorei;

// Этап 1: uniform'ы, текстуры, depth-тест, матрицы в шейдер.
extern PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation;
extern PFNGLUNIFORMMATRIX4FVPROC UniformMatrix4fv;
// Этап 4: HUD-полоска — mat3x2 модели NDC-квада (без proj*view).
extern PFNGLUNIFORMMATRIX3X2FVPROC UniformMatrix3x2fv;
extern PFNGLUNIFORM3FPROC Uniform3f;
extern PFNGLUNIFORM4FPROC Uniform4f;   // этап 7.2: RGBA-тинт спрайтов лута
extern PFNGLUNIFORM1FPROC Uniform1f;
extern PFNGLUNIFORM1IPROC Uniform1i;
extern PFNGLGENTEXTURESPROC GenTextures;
extern PFNGLBINDTEXTUREPROC BindTexture;
extern PFNGLACTIVETEXTUREPROC ActiveTexture;
extern PFNGLTEXIMAGE2DPROC TexImage2D;
extern PFNGLTEXPARAMETERIPROC TexParameteri;
extern PFNGLDELETETEXTURESPROC DeleteTextures;
extern PFNGLDEPTHFUNCPROC DepthFunc;
extern PFNGLDEPTHMASKPROC DepthMask;
extern PFNGLBLENDFUNCPROC BlendFunc;

// Этап 2: мипмапы GLB-текстур.
extern PFNGLGENERATEMIPMAPPROC GenerateMipmap;

// Загружает все функции. Возвращает false и печатает ошибку, если чего-то нет.
bool load_all();

}  // namespace unav::gl
