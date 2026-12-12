/* SPDX-License-Identifier: GPL-3.0-only
 * Optional independent SDL/Piglet context, using the installed PacBrew port.
 * No V7/libcross2d, mpv or FFmpeg. No runtime shader compiler/module patches.
 */
#include "diag.h"
#include <SDL2/SDL.h>

int piglet_control_open(void) {
    int rc;
    if (!diag_before("SDL_Init(VIDEO)")) return -1;
    rc = SDL_Init(SDL_INIT_VIDEO);
    if (!diag_after("SDL_Init(VIDEO)", rc) || rc) return -1;
    if (!diag_before("SDL_GL_SetAttribute(ES2)")) return -1;
    rc = SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    rc |= SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    rc |= SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    if (!diag_after("SDL_GL_SetAttribute(ES2)", rc) || rc) return -1;
    if (!diag_before("SDL_CreateWindow(1920x1080 OpenGL)")) return -1;
    SDL_Window *window = SDL_CreateWindow("V7 Compute Queue Piglet Control", SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED, 1920, 1080, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
    if (!diag_after("SDL_CreateWindow(1920x1080 OpenGL)", (intptr_t)window) || !window) return -1;
    if (!diag_before("SDL_GL_CreateContext")) return -1;
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    if (!diag_after("SDL_GL_CreateContext", (intptr_t)ctx) || !ctx) return -1;
    diag_log("Piglet context is current on main; no mpv context or V7 rendering engine exists");
    /* Keep the same context current while the queue is attempted, matching
     * the integration's lifetime. No GL draw/submit, buffer reuse or teardown.
     * This control isolates context creation, not concurrent rendering. */
    return 0;
}
