// NG20 shader oracle: what the fake GL and the wrapped PS4 shader lookup record (see fake_gl.c, oracle.cpp)
#ifndef V7_SHADER_ORACLE_H
#define V7_SHADER_ORACLE_H

#ifdef __cplusplus
extern "C" {
#endif

#define V7_ORACLE_MAX_SHADERS 256

struct v7_oracle_shader {
    char hash[65];
    int found;           // among the console's precompiled shaders
    char *source;        // the GLSL mpv generated (malloc'd)
};

struct v7_oracle_record {
    int clears, error_blue, draws, unknown_lookups, source_calls;
    int shader_count;
    struct v7_oracle_shader shaders[V7_ORACLE_MAX_SHADERS];
};

struct v7_oracle_record *v7_oracle(void);
void *v7_oracle_get_proc_address(void *ctx, const char *name);

#ifdef __cplusplus
}
#endif
#endif
