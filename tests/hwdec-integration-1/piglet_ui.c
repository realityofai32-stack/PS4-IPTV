/* SPDX-License-Identifier: GPL-3.0-only
 * Exact CORE/Piglet progress UI, precompiled pPlay shaders. The appended hooks
 * allow V7's existing libmpv renderer to draw YUV frames in this SAME context. */
#include "../hwdec-suite-1/ui.c"
#include "platform.h"
void hwi_piglet_prepare(void){pBindFramebuffer(GL_FRAMEBUFFER,0);pViewport(0,0,1920,1080);pDisable(GL_BLEND);}
void hwi_piglet_swap(void){draw_text(last_title,20);draw_text(last_footer,930);pFinish();SDL_GL_SwapWindow(window);}

void*hwi_capture(void){void*p=malloc(1920u*1080*4);if(!p)return NULL;pFinish();pReadPixels(0,0,1920,1080,GL_RGBA,GL_UNSIGNED_BYTE,p);if(pGetError()!=GL_NO_ERROR){free(p);return NULL;}return p;}

void hwi_piglet_progress(const char*t,const char*f){snprintf(last_title,sizeof(last_title),"%s",t);snprintf(last_footer,sizeof(last_footer),"%s",f);}
