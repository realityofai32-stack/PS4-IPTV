/* SPDX-License-Identifier: GPL-3.0-only
 * SDL/Piglet setup follows the physical control. Unchanged precompiled GPL
 * pPlay texture shaders avoid runtime GLSL compilation and module patches. */
#include "ui.h"
#include "cpu_transfer.h"
#include <stddef.h>
#ifdef HWDIAG_HOST_TEST
#include <stdlib.h>
#include <string.h>
uint64_t ui_confirmed_flips(void){return UINT64_MAX;}uint64_t ui_graphics_memory(void){return UINT64_MAX;}
int ui_open(void){return 0;}int ui_poll(void){return 0;}
int ui_status(const char*a,const char*b,const char*c){return 0;}
int ui_video_open(unsigned w,unsigned h,int m,int check){return 0;}
int ui_video_frame(const uint8_t*a,unsigned p,unsigned rows,const uint8_t*b,int m){return getenv("HWDIAG_FAULT")&&!strcmp(getenv("HWDIAG_FAULT"),"render-error")?-1:0;}
int ui_video_compare(const uint8_t*a,unsigned p,unsigned r){return getenv("HWDIAG_FAULT")&&!strcmp(getenv("HWDIAG_FAULT"),"RGB-mismatch")?-1:0;}
void ui_video_close(void){}int ui_close(void){return 0;}const char *ui_extensions(void){return "host mock, no physical GPU validation";}
#else
#include "../hwdec-standalone/diag.h"
#include <SDL2/SDL.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define GL_FUNCTIONS(X) \
 X(GENBUFFERS,GenBuffers) X(BINDBUFFER,BindBuffer) X(BUFFERDATA,BufferData) X(DELETEBUFFERS,DeleteBuffers) X(SHADERBINARY,ShaderBinary) X(GETATTRIBLOCATION,GetAttribLocation) X(VERTEXATTRIB4F,VertexAttrib4f) X(DISABLEVERTEXATTRIBARRAY,DisableVertexAttribArray) X(UNIFORMMATRIX4FV,UniformMatrix4fv) X(GETBOOLEANV,GetBooleanv) X(CREATESHADER,CreateShader) X(GETSHADERIV,GetShaderiv) X(GETSHADERINFOLOG,GetShaderInfoLog) X(DELETESHADER,DeleteShader) \
 X(CREATEPROGRAM,CreateProgram) X(ATTACHSHADER,AttachShader) X(LINKPROGRAM,LinkProgram) X(GETPROGRAMIV,GetProgramiv) X(DELETEPROGRAM,DeleteProgram) X(USEPROGRAM,UseProgram) \
 X(GENTEXTURES,GenTextures) X(DELETETEXTURES,DeleteTextures) X(BINDTEXTURE,BindTexture) X(TEXIMAGE2D,TexImage2D) X(TEXSUBIMAGE2D,TexSubImage2D) X(TEXPARAMETERI,TexParameteri) X(ACTIVETEXTURE,ActiveTexture) \
 X(GETUNIFORMLOCATION,GetUniformLocation) X(UNIFORM1I,Uniform1i) X(VERTEXATTRIBPOINTER,VertexAttribPointer) X(ENABLEVERTEXATTRIBARRAY,EnableVertexAttribArray) X(DRAWARRAYS,DrawArrays) \
 X(VIEWPORT,Viewport) X(CLEARCOLOR,ClearColor) X(CLEAR,Clear) X(ENABLE,Enable) X(DISABLE,Disable) X(BLENDFUNC,BlendFunc) X(PIXELSTOREI,PixelStorei) X(GETERROR,GetError) X(FINISH,Finish) X(GETSTRING,GetString) X(GETINTEGERV,GetIntegerv) \
 X(GENFRAMEBUFFERS,GenFramebuffers) X(DELETEFRAMEBUFFERS,DeleteFramebuffers) X(BINDFRAMEBUFFER,BindFramebuffer) X(FRAMEBUFFERTEXTURE2D,FramebufferTexture2D) X(CHECKFRAMEBUFFERSTATUS,CheckFramebufferStatus) X(READPIXELS,ReadPixels)
#define DECL(upper,name) static PFNGL##upper##PROC p##name;
GL_FUNCTIONS(DECL)
#undef DECL
static SDL_Window *window;static SDL_GLContext context;static SDL_GameController *controller;
static GLuint font,ui_program,video_program,fbo,rgb,vbo;static unsigned vw,vh;static int vmode;
static uint8_t *cpu_nv,*cpu_rgba,*cpu_staged,*display_capture;static int capture_next;static size_t staging_bytes;static char extension_text[4096],last_title[128],last_footer[256];
static GLuint program(void){
 GLuint sh[2]={pCreateShader(GL_VERTEX_SHADER),pCreateShader(GL_FRAGMENT_SHADER)};
 for(unsigned i=0;i<2;i++){
  char path[128];snprintf(path,sizeof(path),"/app0/assets/ui_%c.bin",i?'f':'v');
  FILE *file=fopen(path,"rb");if(!file)return 0;
  unsigned char binary[16384];size_t n=fread(binary,1,sizeof(binary),file);int extra=fgetc(file);fclose(file);
  if(!n || extra!=EOF)return 0;pShaderBinary(1,&sh[i],0,binary,(GLsizei)n);
  GLint ok=0;pGetShaderiv(sh[i],GL_COMPILE_STATUS,&ok);if(!ok){char msg[256];pGetShaderInfoLog(sh[i],sizeof(msg),NULL,msg);diag_log("precompiled pPlay shader failed %s",msg);pDeleteShader(sh[0]);pDeleteShader(sh[1]);return 0;}
 }
 GLuint p=pCreateProgram();pAttachShader(p,sh[0]);pAttachShader(p,sh[1]);pLinkProgram(p);GLint ok=0;pGetProgramiv(p,GL_LINK_STATUS,&ok);pDeleteShader(sh[0]);pDeleteShader(sh[1]);if(!ok){pDeleteProgram(p);return 0;}return p;
}
static void stock_state(void){
 static const float identity[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
 pUseProgram(ui_program);pUniformMatrix4fv(pGetUniformLocation(ui_program,"MVPMatrix"),1,GL_FALSE,identity);pUniform1i(pGetUniformLocation(ui_program,"tex"),0);
 GLint color=pGetAttribLocation(ui_program,"COLOR");if(color>=0){pDisableVertexAttribArray((GLuint)color);pVertexAttrib4f((GLuint)color,1,1,1,1);}
}
static void texture(GLuint t,unsigned w,unsigned h,GLenum format,const void *data){pBindTexture(GL_TEXTURE_2D,t);pTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);pTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);pTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);pTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);pTexImage2D(GL_TEXTURE_2D,0,format,(GLsizei)w,(GLsizei)h,0,format,GL_UNSIGNED_BYTE,data);}
static void vertices(const float *v,unsigned n){GLint pos=pGetAttribLocation(ui_program,"VertexCoord"),uv=pGetAttribLocation(ui_program,"TexCoord");if(pos<0 || uv<0)return;pBindBuffer(GL_ARRAY_BUFFER,vbo);pBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)n*4*sizeof(float),v,GL_STREAM_DRAW);pVertexAttribPointer((GLuint)pos,2,GL_FLOAT,GL_FALSE,4*sizeof(float),(const void*)0);pVertexAttribPointer((GLuint)uv,2,GL_FLOAT,GL_FALSE,4*sizeof(float),(const void*)(2*sizeof(float)));pEnableVertexAttribArray((GLuint)pos);pEnableVertexAttribArray((GLuint)uv);pDrawArrays(GL_TRIANGLES,0,(GLsizei)n);}
static void draw_text(const char *text,float y){
 static float v[24576];unsigned n=0;float x=80;
 for(const unsigned char*s=(const unsigned char*)text;*s && n<6000;s++){
  if(*s=='\n'){x=80;y+=54;continue;}unsigned c=*s;if(c<32 || c>126)c='?';c-=32;
  float u=(float)(c%16)/16,t=(float)(c/16)/6,u1=u+1.0f/16,t1=t+1.0f/6;
  float l=x/960-1,r=(x+36)/960-1,top=1-y/540,b=1-(y+54)/540;
  float q[]={l,top,u,t,r,top,u1,t,l,b,u,t1,r,top,u1,t,r,b,u1,t1,l,b,u,t1};memcpy(v+n*4,q,sizeof(q));n+=6;x+=36;
 }
 stock_state();pActiveTexture(GL_TEXTURE0);pBindTexture(GL_TEXTURE_2D,font);pEnable(GL_BLEND);pBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);vertices(v,n);pDisable(GL_BLEND);
}
int ui_open(void){
 if(!diag_before("suite SDL/Piglet progress initialization"))return -1;
 if(SDL_Init(SDL_INIT_VIDEO))return -1;
 SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_ES);SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,2);SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,0);
 window=SDL_CreateWindow("V7 Hardware Validation",SDL_WINDOWPOS_UNDEFINED,SDL_WINDOWPOS_UNDEFINED,1920,1080,SDL_WINDOW_OPENGL|SDL_WINDOW_SHOWN);if(!window)return -1;
 context=SDL_GL_CreateContext(window);if(!context)return -1;
#define LOAD(upper,name) p##name=(PFNGL##upper##PROC)SDL_GL_GetProcAddress("gl"#name);if(!p##name)return -1;
 GL_FUNCTIONS(LOAD)
#undef LOAD
 SDL_GL_SetSwapInterval(0);pPixelStorei(GL_UNPACK_ALIGNMENT,1);pPixelStorei(GL_PACK_ALIGNMENT,1);
 const GLubyte*e=pGetString(GL_EXTENSIONS);snprintf(extension_text,sizeof(extension_text),"%s",e?(const char*)e:"");
 ui_program=program();if(!ui_program)return -1;
 if(pGetAttribLocation(ui_program,"VertexCoord")<0 || pGetAttribLocation(ui_program,"TexCoord")<0 || pGetAttribLocation(ui_program,"COLOR")<0 || pGetUniformLocation(ui_program,"MVPMatrix")<0 || pGetUniformLocation(ui_program,"tex")<0)return -1;
 pGenBuffers(1,&vbo);
 GLboolean compiler=GL_FALSE;pGetBooleanv(GL_SHADER_COMPILER,&compiler);diag_log("Piglet runtime_shader_compiler=%d; unchanged pPlay binary shaders used",compiler==GL_TRUE);
 unsigned char*atlas=malloc(384*216*4);if(!atlas)return -1;FILE*f=fopen("/app0/assets/font.bin","rb");if(!f){free(atlas);return -1;}size_t n=fread(atlas,1,384*216*4,f);fclose(f);if(n!=384*216*4){free(atlas);return -1;}pGenTextures(1,&font);texture(font,384,216,GL_RGBA,atlas);free(atlas);
 if(!SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER))for(int i=0;i<SDL_NumJoysticks();i++)if(SDL_IsGameController(i)){controller=SDL_GameControllerOpen(i);if(controller)break;}
 int err=pGetError();return diag_after("suite SDL/Piglet progress initialization",err) && err==GL_NO_ERROR?0:-1;
}
int ui_poll(void){int flags=0;SDL_Event e;while(SDL_PollEvent(&e)){
 if(e.type==SDL_QUIT)flags|=2;
 if(e.type==SDL_CONTROLLERBUTTONDOWN){if(e.cbutton.button==SDL_CONTROLLER_BUTTON_X)flags|=1;if(e.cbutton.button==SDL_CONTROLLER_BUTTON_B)flags|=2;}
 if(e.type==SDL_JOYBUTTONDOWN && e.jbutton.button==2)flags|=1;
 if(e.type==SDL_KEYDOWN){if(e.key.keysym.sym==SDLK_x || e.key.keysym.sym==SDLK_SPACE)flags|=1;if(e.key.keysym.sym==SDLK_ESCAPE)flags|=2;}
 }return flags;}
int ui_status(const char *title,const char *body,const char *footer){if(!window)return -1;snprintf(last_title,sizeof(last_title),"%s",title);snprintf(last_footer,sizeof(last_footer),"%s",footer);pBindFramebuffer(GL_FRAMEBUFFER,0);pViewport(0,0,1920,1080);pClearColor(.02f,.03f,.06f,1);pClear(GL_COLOR_BUFFER_BIT);draw_text(title,70);draw_text(body,180);draw_text(footer,880);SDL_GL_SwapWindow(window);return pGetError()==GL_NO_ERROR?0:-1;}
const char *ui_extensions(void){return extension_text;}
uint64_t ui_confirmed_flips(void){return UINT64_MAX;}
uint64_t ui_graphics_memory(void){return UINT64_MAX;}
int ui_video_open(unsigned w,unsigned h,int mode,int check){
 ui_video_close();vw=w;vh=h;vmode=mode;capture_next=check;
 if(check){display_capture=malloc(1920u*1080*4);if(!display_capture)return -1;}
 /* Custom NV12 shader compilation is not available on stock firmware Piglet.
  * Native GPU NV12/zero-copy is isolated in the OpenGNM companion package. */
 if(mode!=3 && mode!=4 && mode!=5 && mode!=6)return -2;
 GLint limit=0;pGetIntegerv(GL_MAX_TEXTURE_SIZE,&limit);if(w>(unsigned)limit || h>(unsigned)limit)return -1;
 cpu_nv=malloc((size_t)w*h*3/2);cpu_rgba=malloc((size_t)w*h*4);if(!cpu_nv || !cpu_rgba){ui_video_close();return -1;}
 video_program=ui_program;pGenTextures(1,&rgb);texture(rgb,w,h,GL_RGBA,NULL);pGenFramebuffers(1,&fbo);pBindFramebuffer(GL_FRAMEBUFFER,fbo);pFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,rgb,0);int ok=pCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;pBindFramebuffer(GL_FRAMEBUFFER,0);return ok && pGetError()==GL_NO_ERROR?0:-1;
}
static int channel(int x){x=(x+128)>>8;return x<0?0:x>255?255:x;}
int ui_video_frame(const uint8_t *nv,unsigned pitch,unsigned rows,const uint8_t *i420,int mode){
 (void)i420;if(!video_program || mode!=vmode || pitch<vw || rows<vh || pitch>8192)return -1;
 if(mode==5 || mode==6){
  size_t need=(size_t)pitch*rows*3/2;
  if(need>64u*1024*1024)return -1;
  if(need>staging_bytes){uint8_t *p=NULL;if(posix_memalign((void**)&p,64,need))return -1;free(cpu_staged);cpu_staged=p;staging_bytes=need;}
  if(cpu_stage_nv12(cpu_staged,nv,need,1))return -1;
  CpuNv12Layout layout={vw,vh,pitch,0,(size_t)pitch*rows};
  if(cpu_nv12_rgba(cpu_rgba,(size_t)vw*vh*4,cpu_staged,need,&layout))return -1;
 }else{
 for(unsigned y=0;y<vh;y++)memcpy(cpu_nv+(size_t)y*vw,nv+(size_t)y*pitch,vw);
 for(unsigned y=0;y<vh/2;y++)memcpy(cpu_nv+(size_t)vw*vh+(size_t)y*vw,nv+(size_t)pitch*rows+(size_t)y*pitch,vw);
 for(unsigned y=0;y<vh;y++)for(unsigned x=0;x<vw;x++){
  int Y=cpu_nv[(size_t)y*vw+x]-16;const uint8_t *uv=cpu_nv+(size_t)vw*vh+(size_t)(y/2)*vw+(x/2)*2;int U=uv[0]-128,V=uv[1]-128;uint8_t *p=cpu_rgba+((size_t)y*vw+x)*4;
  p[0]=(uint8_t)channel(298*Y+459*V);p[1]=(uint8_t)channel(298*Y-55*U-136*V);p[2]=(uint8_t)channel(298*Y+541*U);p[3]=255;
 }
 }
 pBindFramebuffer(GL_FRAMEBUFFER,fbo);pActiveTexture(GL_TEXTURE0);pBindTexture(GL_TEXTURE_2D,rgb);pTexSubImage2D(GL_TEXTURE_2D,0,0,0,(GLsizei)vw,(GLsizei)vh,GL_RGBA,GL_UNSIGNED_BYTE,cpu_rgba);pFinish();
 pBindFramebuffer(GL_FRAMEBUFFER,0);pViewport(0,0,1920,1080);stock_state();pActiveTexture(GL_TEXTURE0);pBindTexture(GL_TEXTURE_2D,rgb);
 float blit[]={-1,1,0,0,1,1,1,0,-1,-1,0,1,1,1,1,0,1,-1,1,1,-1,-1,0,1};vertices(blit,6);
 if(capture_next){pFinish();pReadPixels(0,0,1920,1080,GL_RGBA,GL_UNSIGNED_BYTE,display_capture);capture_next=0;}else{draw_text(last_title,20);draw_text(last_footer,930);}
 pFinish();SDL_GL_SwapWindow(window);return pGetError()==GL_NO_ERROR?0:-1;
}
static int rounded(float x){if(x<0)return 0;if(x>255)return 255;return (int)floorf(x+.5f);}
int ui_video_compare(const uint8_t *nv,unsigned pitch,unsigned rows){
 if(!display_capture || capture_next)return -1;unsigned bad=0,maxdiff=0;
 for(unsigned y=0;y<1080;y++)for(unsigned x=0;x<1920;x++){
  unsigned sx=(unsigned)(((uint64_t)x*2+1)*vw/(1920*2)),sy=(unsigned)(((uint64_t)y*2+1)*vh/(1080*2));
  float Y=(nv[(size_t)sy*pitch+sx]-16)*1.16438356f;const uint8_t *uv=nv+(size_t)pitch*rows+(size_t)(sy/2)*pitch+(sx/2)*2;float U=uv[0]-128,V=uv[1]-128;
  int expected[3]={rounded(Y+1.79274107f*V),rounded(Y-.21324861f*U-.53290933f*V),rounded(Y+2.11240179f*U)};
  for(unsigned c=0;c<3;c++){int diff=abs((int)display_capture[((size_t)(1079-y)*1920+x)*4+c]-expected[c]);if((unsigned)diff>maxdiff)maxdiff=(unsigned)diff;if(diff>3)bad++;}
 }
 diag_log("PIGLET DISPLAY RGB CORRECTNESS full_pixels=2073600 channels_above_3=%u max_error=%u; one-frame default-framebuffer capture, not just upload texture",bad,maxdiff);
 return bad?-1:0;
}
void ui_video_close(void){if(!context)return;pFinish();if(fbo)pDeleteFramebuffers(1,&fbo);if(rgb)pDeleteTextures(1,&rgb);fbo=rgb=video_program=0;free(cpu_nv);free(cpu_rgba);free(cpu_staged);free(display_capture);display_capture=NULL;capture_next=0;cpu_staged=NULL;staging_bytes=0;cpu_nv=cpu_rgba=NULL;}
int ui_close(void){if(!window)return 0;if(!diag_before("suite GL finish and SDL teardown"))return -1;ui_video_close();pFinish();if(font)pDeleteTextures(1,&font);if(ui_program)pDeleteProgram(ui_program);if(vbo)pDeleteBuffers(1,&vbo);if(controller)SDL_GameControllerClose(controller);SDL_GL_DeleteContext(context);SDL_DestroyWindow(window);window=NULL;context=NULL;SDL_Quit();return diag_after("suite GL finish and SDL teardown",0)?0:-1;}
#endif
