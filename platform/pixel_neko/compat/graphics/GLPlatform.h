#ifndef PVZP_SEXYAPPFRAMEWORK_GRAPHICS_GLPLATFORM_H
#define PVZP_SEXYAPPFRAMEWORK_GRAPHICS_GLPLATFORM_H

#include <cstdint>

/* Pixel Neko OS software/SSE2 rendering backend — no OpenGL/GLES required. */
typedef uint32_t GLuint;
typedef int32_t  GLint;
typedef uint32_t GLenum;

#define GL_SRC_ALPHA           0x0302u
#define GL_ONE_MINUS_SRC_ALPHA 0x0303u
#define GL_ONE                 1u
#define GL_NEAREST             0x2600
#define GL_LINEAR              0x2601
#define GL_RGBA                0x1908
#define GL_RGB                 0x1907
#define GL_UNSIGNED_BYTE       0x1401
#define GL_TEXTURE_2D          0x0DE1

inline bool gDesktopGLFallback = false;

inline void glDeleteProgram(GLuint) {}
inline void glDeleteBuffers(GLint, const GLuint*) {}
inline void glDeleteFramebuffers(GLint, const GLuint*) {}

#endif
