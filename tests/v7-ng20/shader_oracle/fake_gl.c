// NG20, PC: a stand-in OpenGL ES 2.0 for mpv 0.34.1's ra_gl.c as PacBrew patched it for the PS4 (precompiled shaders
// looked up by the SHA-256 of their source, ra_ps4.c). Nothing is drawn. What it keeps:
//   - every shader mpv compiles: its type, source and whether the console's lookup found a binary for it
//     (glShaderBinary was called for it, as ra_gl.c does on the PS4 when ps4_mpv_get_shader() finds the hash);
//   - a compile status that is true only for those shaders: on the console a shader without a binary has no source
//     and fails, which is what makes mpv fill the picture with its error blue (video.c, gl_video_render_frame);
//   - every clear colour (mpv's error blue is 0, 0.05, 0.5, 1).
// The version and extension strings come from V7_GL_VERSION / V7_GL_EXTENSIONS (defaults: plain ES 2.0).
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "video/out/opengl/gl_headers.h"

#include "oracle.h"

#define MAX_OBJ 4096
static struct {
    GLenum type;
    int binary;      // a precompiled binary was loaded (console lookup found the hash)
    int compiled;
} shaders[MAX_OBJ];
static GLuint next_id = 1;
static struct v7_oracle_record rec;

struct v7_oracle_record *v7_oracle(void) { return &rec; }

static GLuint new_id(void) { return next_id < MAX_OBJ ? next_id++ : MAX_OBJ - 1; }

static void noop(void) {}

static const GLubyte *GLAPIENTRY get_string(GLenum name) {
    const char *v = NULL;
    switch (name) {
    case GL_VERSION: v = getenv("V7_GL_VERSION"); if (!v) v = "OpenGL ES 2.0 V7 shader oracle"; break;
    case GL_SHADING_LANGUAGE_VERSION: v = "OpenGL ES GLSL ES 1.00"; break;
    case GL_EXTENSIONS: v = getenv("V7_GL_EXTENSIONS"); if (!v) v = ""; break;
    case GL_VENDOR: v = "V7"; break;
    case GL_RENDERER: v = "shader oracle"; break;
    }
    return (const GLubyte *) v;
}

static void GLAPIENTRY get_integerv(GLenum pname, GLint *data) {
    switch (pname) {
    case GL_MAX_TEXTURE_SIZE: *data = 8192; break;
    case 0x8872 /* GL_MAX_TEXTURE_IMAGE_UNITS */: *data = 16; break;
    case 0x8869 /* GL_MAX_VERTEX_ATTRIBS */: *data = 16; break;
    case GL_VIEWPORT: data[0] = data[1] = 0; data[2] = 1920; data[3] = 1080; break;
    case 0x8CA6 /* GL_FRAMEBUFFER_BINDING */: *data = 0; break;
    default: *data = 0; break;
    }
}

static GLenum GLAPIENTRY get_error(void) { return 0; }
static void GLAPIENTRY gen_objects(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = new_id(); }
static GLuint GLAPIENTRY create_program(void) { return new_id(); }
static GLuint GLAPIENTRY create_shader(GLenum type) {
    GLuint id = new_id();
    shaders[id].type = type;
    shaders[id].binary = 0;
    shaders[id].compiled = 0;
    return id;
}
// not reached on the console path (ra_gl.c uses glShaderBinary there); kept as a record if it ever is
static void GLAPIENTRY shader_source(GLuint shader, GLsizei count, const char *const *src, const GLint *len) {
    (void) shader; (void) count; (void) src; (void) len;
    rec.source_calls++;
}
static void GLAPIENTRY compile_shader(GLuint shader) { shaders[shader].compiled = shaders[shader].binary; }
static void GLAPIENTRY get_shaderiv(GLuint shader, GLenum pname, GLint *v) {
    if (pname == GL_COMPILE_STATUS) *v = shaders[shader].compiled;
    else if (pname == GL_INFO_LOG_LENGTH) *v = 0;
    else *v = 0;
}
static void GLAPIENTRY get_programiv(GLuint program, GLenum pname, GLint *v) {
    (void) program;
    *v = pname == GL_LINK_STATUS ? 1 : 0;
}
static void GLAPIENTRY get_info_log(GLuint o, GLsizei size, GLsizei *len, char *log) {
    (void) o;
    if (len) *len = 0;
    if (size > 0) log[0] = '\0';
}
static GLint GLAPIENTRY get_location(GLuint program, const char *name) { (void) program; (void) name; return 1; }
static GLenum GLAPIENTRY check_framebuffer(GLenum target) { (void) target; return GL_FRAMEBUFFER_COMPLETE; }
static GLfloat clear_color[4];
static void GLAPIENTRY clear_colorf(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    clear_color[0] = r; clear_color[1] = g; clear_color[2] = b; clear_color[3] = a;
}
static void GLAPIENTRY clear(GLbitfield mask) {
    (void) mask;
    rec.clears++;
    if (clear_color[0] == 0.0f && clear_color[1] > 0.049f && clear_color[1] < 0.051f && clear_color[2] == 0.5f)
        rec.error_blue++;
}
static void GLAPIENTRY draw_arrays(GLenum mode, GLint first, GLsizei count) { (void) mode; (void) first; (void) count; rec.draws++; }
static void GLAPIENTRY read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *data) {
    (void) x; (void) y; (void) f; (void) t;
    memset(data, 0, (size_t) w * h * 4);
}

// direct calls in PacBrew's ra_gl.c (not through mpv's function table)
void glShaderBinary(GLsizei count, const GLuint *ids, GLenum format, const void *binary, GLsizei length) {
    (void) format; (void) binary; (void) length;
    for (GLsizei i = 0; i < count; i++)
        shaders[ids[i]].binary = 1;
}
void glPigletGetShaderBinarySCE(GLuint program, GLsizei bufSize, GLsizei *length, GLenum *format, void *binary) {
    (void) program; (void) bufSize; (void) format; (void) binary;
    *length = 0;
}
int sceKernelDebugOutText(int channel, const char *text) { (void) channel; (void) text; return 0; }

void *v7_oracle_get_proc_address(void *ctx, const char *name) {
    (void) ctx;
    static const struct { const char *name; void *fn; } table[] = {
        {"glGetString", (void *) get_string}, {"glGetIntegerv", (void *) get_integerv}, {"glGetError", (void *) get_error},
        {"glGenTextures", (void *) gen_objects}, {"glGenBuffers", (void *) gen_objects},
        {"glGenFramebuffers", (void *) gen_objects}, {"glCreateProgram", (void *) create_program},
        {"glCreateShader", (void *) create_shader}, {"glShaderSource", (void *) shader_source},
        {"glCompileShader", (void *) compile_shader}, {"glGetShaderiv", (void *) get_shaderiv},
        {"glGetProgramiv", (void *) get_programiv}, {"glGetShaderInfoLog", (void *) get_info_log},
        {"glGetProgramInfoLog", (void *) get_info_log}, {"glGetUniformLocation", (void *) get_location},
        {"glGetAttribLocation", (void *) get_location}, {"glCheckFramebufferStatus", (void *) check_framebuffer},
        {"glClearColor", (void *) clear_colorf}, {"glClear", (void *) clear}, {"glDrawArrays", (void *) draw_arrays},
        {"glReadPixels", (void *) read_pixels},
    };
    // ES 2.0 core entry points that only need to exist
    static const char *const plain[] = {
        "glActiveTexture", "glAttachShader", "glBindAttribLocation", "glBindBuffer", "glBindFramebuffer",
        "glBindTexture", "glBlendFuncSeparate", "glBufferData", "glBufferSubData", "glDeleteBuffers",
        "glDeleteFramebuffers", "glDeleteProgram", "glDeleteShader", "glDeleteTextures", "glDisable",
        "glDisableVertexAttribArray", "glEnable", "glEnableVertexAttribArray", "glFinish", "glFlush",
        "glFramebufferTexture2D", "glLinkProgram", "glPixelStorei", "glScissor", "glTexImage2D", "glTexParameteri",
        "glTexSubImage2D", "glUniform1f", "glUniform1i", "glUniform2f", "glUniform3f", "glUniformMatrix2fv",
        "glUniformMatrix3fv", "glUseProgram", "glVertexAttribPointer", "glViewport", "glGetFramebufferAttachmentParameteriv",
        "glGetTexLevelParameteriv",
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        if (strcmp(table[i].name, name) == 0) return table[i].fn;
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++)
        if (strcmp(plain[i], name) == 0) return (void *) noop;
    rec.unknown_lookups++;
    return NULL;
}
