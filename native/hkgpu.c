// HK dual-screen native GPU blit: a second EGL window surface on the Thor's bottom
// panel, sharing Unity's GLES context. Each frame we composite onto it:
//   1) the dimmed main-screen frame (bgTex, a copy of the main CameraTarget) as a
//      centre-cropped, darkened backdrop  -- option 1: reuse the already-rendered frame
//   2) the HUD RenderTexture (tex, transparent background) alpha-blended on top
// No CPU readback. Driven from Unity's render thread via GL.IssuePluginEvent.
#include <jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <dlfcn.h>
#include "IUnityInterface.h"
#include "IUnityGraphics.h"
#include "rp_log.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "HKGPU", __VA_ARGS__)
#define GTAG "HKGPU-RPDUO"

// The original plugin exported this Unity native-plugin GUID.  Keep the exact
// bytes in the rebuilt .so as well as matching its libGLESv3 dependency, so
// dropping in the rebuilt library does not change how Unity loads it.
__attribute__((visibility("default"), used))
const unsigned char IUnityGraphics_GUID[16] = {
  0x44,0xb5,0xdd,0xa4,0x9c,0x0a,0xba,0x7c,
  0x11,0x7b,0xb1,0x6e,0x92,0xd4,0x5a,0x8c
};

static ANativeWindow* g_window = 0;
static ANativeWindow* g_pending = 0;
static volatile int g_swap = 0;
static volatile GLuint g_texId = 0;
// Logical size of the HUD RenderTexture. The bottom panel may have a different
// aspect ratio from the 1240x1080 layout, so preserve this aspect in the blit.
static volatile int g_texW = 0, g_texH = 0;
// Geometry of the last presented frame, in the auxiliary surface's pixels.
// The Java getters use this to report touch positions in HUD-render-texture
// coordinates rather than stretched full-screen coordinates.
static volatile int g_surfW = 0, g_surfH = 0;
static volatile int g_viewX = 0, g_viewY = 0, g_viewW = 0, g_viewH = 0;
static volatile GLuint g_bgTexId = 0;
static volatile int g_flip = 1;
static volatile int g_bgFlip = 1;
static volatile float g_dim = 0.25f;      // main-frame backdrop brightness (0=black,1=full)
// centre-crop the 16:9 main frame into the 8:7 bottom panel (no distortion, fills height)
static volatile float g_bgUvScaleX = 0.6458f;   // 1240/1920
static volatile float g_bgUvOffX = 0.1771f;     // (1920-1240)/2/1920
static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLSurface g_auxSurf = EGL_NO_SURFACE;
static GLuint g_prog = 0;
static GLint uT=-1, uFlip=-1, uScale=-1, uOff=-1, uTint=-1;
static int g_lastLogW = -1, g_lastLogH = -1, g_lastLogTw = -1, g_lastLogTh = -1;
static int g_lastLogMode = -1, g_lastLogZoom = -1, g_lastLogDx = -9999, g_lastLogDy = -9999;
static int g_lastLogAspect = -1;
static int g_renderEvents = 0;
static void *g_cfg_handle;
static int g_cfg_lookup_done;
typedef void (*get_display_config_t)(int *, int *, int *, int *);
static get_display_config_t g_get_display_config;
typedef void (*get_display_config2_t)(int *, int *, int *, int *, int *);
static get_display_config2_t g_get_display_config2;

static const char* VS =
 "#version 300 es\n"
 "out vec2 uv;\n"
 "void main(){ vec2 p = vec2(float((gl_VertexID<<1)&2), float(gl_VertexID&2));\n"
 " uv = p; gl_Position = vec4(p*2.0-1.0, 0.0, 1.0); }\n";
static const char* FS =
 "#version 300 es\n"
 "precision mediump float;\n"
 "in vec2 uv; out vec4 o; uniform sampler2D t; uniform int flip;\n"
 "uniform vec2 uvScale; uniform vec2 uvOff; uniform float tint;\n"
 "void main(){ vec2 c = uv;\n"
 " if((flip & 1) != 0) c.y = 1.0 - c.y;\n"
 " if((flip & 2) != 0) c.x = 1.0 - c.x;\n"
 " c = c * uvScale + uvOff;\n"
 " vec4 s = texture(t, c);\n"
 " o = vec4(s.rgb * tint, s.a); }\n";

static GLuint compile(GLenum type, const char* src){
  GLuint s = glCreateShader(type);
  glShaderSource(s,1,&src,0); glCompileShader(s);
  GLint ok=0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
  if(!ok){ char log[512]; glGetShaderInfoLog(s,512,0,log); LOG("shader compile err: %s", log); }
  return s;
}
static void ensureGL(){
  if(g_prog) return;
  GLuint vs=compile(GL_VERTEX_SHADER,VS), fs=compile(GL_FRAGMENT_SHADER,FS);
  g_prog=glCreateProgram();
  glAttachShader(g_prog,vs); glAttachShader(g_prog,fs); glLinkProgram(g_prog);
  GLint ok=0; glGetProgramiv(g_prog,GL_LINK_STATUS,&ok);
  if(!ok){ char log[512]; glGetProgramInfoLog(g_prog,512,0,log); LOG("link err: %s", log); }
  glDeleteShader(vs); glDeleteShader(fs);
  uT=glGetUniformLocation(g_prog,"t");
  uFlip=glGetUniformLocation(g_prog,"flip");
  uScale=glGetUniformLocation(g_prog,"uvScale");
  uOff=glGetUniformLocation(g_prog,"uvOff");
  uTint=glGetUniformLocation(g_prog,"tint");
}

static void drawTex(GLuint tex, int flip, float sx, float ox, float tint){
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, tex);
  glUniform1i(uT,0); glUniform1i(uFlip, flip);
  glUniform2f(uScale, sx, 1.0f); glUniform2f(uOff, ox, 0.0f);
  glUniform1f(uTint, tint);
  glDrawArrays(GL_TRIANGLES,0,3);
}

static void OnRenderEvent(int eventId){
  (void)eventId;
  ++g_renderEvents;
  EGLDisplay dpy = eglGetCurrentDisplay();
  EGLContext ctx = eglGetCurrentContext();
  if(dpy==EGL_NO_DISPLAY || ctx==EGL_NO_CONTEXT) return;

  if(g_swap){
    if(g_auxSurf!=EGL_NO_SURFACE){ eglDestroySurface(dpy,g_auxSurf); g_auxSurf=EGL_NO_SURFACE; }
    if(g_window){ ANativeWindow_release(g_window); }
    g_window = g_pending; g_pending = 0; g_swap = 0;
  }
  ANativeWindow* w = g_window; GLuint tex = g_texId;
  if(!w || !tex) return;

  EGLSurface mainDraw = eglGetCurrentSurface(EGL_DRAW);
  EGLSurface mainRead = eglGetCurrentSurface(EGL_READ);

  if(g_auxSurf==EGL_NO_SURFACE){
    const EGLint attribs[]={
      EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
      EGL_NONE };
    EGLConfig cfg; EGLint n=0; eglChooseConfig(dpy,attribs,&cfg,1,&n);
    if(n<1){ LOG("eglChooseConfig found none 0x%x", eglGetError()); return; }
    g_auxSurf=eglCreateWindowSurface(dpy,cfg,w,0);
    if(g_auxSurf==EGL_NO_SURFACE){ LOG("aux surface create failed 0x%x", eglGetError()); return; }
    g_dpy=dpy;
    LOG("aux surface created");
  }

  // save the GL state we touch
  GLint pProg=0,pVBO=0,pTex=0,pActive=0,pVP[4],pFBO=0;
  glGetIntegerv(GL_CURRENT_PROGRAM,&pProg);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&pVBO);
  glGetIntegerv(GL_ACTIVE_TEXTURE,&pActive);
  glActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_2D,&pTex);
  glGetIntegerv(GL_VIEWPORT,pVP);
  glGetIntegerv(GL_FRAMEBUFFER_BINDING,&pFBO);
  GLboolean bBlend=glIsEnabled(GL_BLEND),bDepth=glIsEnabled(GL_DEPTH_TEST),bCull=glIsEnabled(GL_CULL_FACE),bScis=glIsEnabled(GL_SCISSOR_TEST);

  eglMakeCurrent(dpy,g_auxSurf,g_auxSurf,ctx);
  ensureGL();
  int sw=0,sh=0; eglQuerySurface(dpy,g_auxSurf,EGL_WIDTH,&sw); eglQuerySurface(dpy,g_auxSurf,EGL_HEIGHT,&sh);
  glBindFramebuffer(GL_FRAMEBUFFER,0);
  glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
  glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
  // The logical RenderTexture stays 1240x1080.  Fit/cover/stretch, zoom and
  // offsets only change the output viewport on the physical panel.  Android
  // touch coordinates are mapped back through this same viewport.  The only
  // writer of the shared config is RpDuoDisplaySettings.nativeConfigure().
  int vx=0, vy=0, vw=sw, vh=sh;
  int tw=g_texW, th=g_texH;
  int mode=0, zoom=100, dx=0, dy=0, aspect=0;
  if(!g_cfg_lookup_done){
    g_cfg_lookup_done=1;
    // libhkrpduo is loaded by UnityPlayerActivity before Unity starts.  Use
    // its handle rather than relying on cross-namespace RTLD_DEFAULT lookup.
    g_cfg_handle=dlopen("libhkrpduo.so", RTLD_NOW);
    if(g_cfg_handle) {
      g_get_display_config2=(get_display_config2_t)dlsym(g_cfg_handle,"hkrpduo_get_display_config2");
      g_get_display_config=(get_display_config_t)dlsym(g_cfg_handle,"hkrpduo_get_display_config");
    }
    if(!g_get_display_config2 && !g_get_display_config){
      const char *why=dlerror();
      rp_log(GTAG,"display settings: hkrpduo_get_display_config unavailable (handle=%p: %s)",g_cfg_handle,why?why:"unknown");
    }
  }
  if(g_get_display_config2) g_get_display_config2(&mode,&zoom,&dx,&dy,&aspect);
  else if(g_get_display_config) g_get_display_config(&mode,&zoom,&dx,&dy);
  if(mode<0 || mode>2) mode=0;
  if(zoom<50 || zoom>200) zoom=100;
  if(dx<-500 || dx>500) dx=0;
  if(dy<-500 || dy>500) dy=0;
  if(aspect<0 || aspect>4) aspect=0;
  if(sw>0 && sh>0 && tw>0 && th>0){
    // r5 output aspect presets.  "Automatic" preserves the original logical
    // 1240x1080 HUD ratio.  The other values let the user fit the same HUD
    // into a selected wider shape; Fit always keeps everything inside the
    // panel, Cover fills it and crops overflow, Stretch ignores the ratio.
    double ratio = (double)tw / (double)th;
    switch(aspect){
      case 1: ratio=4.0/3.0; break;
      case 2: ratio=3.0/2.0; break;
      case 3: ratio=16.0/10.0; break;
      case 4: ratio=16.0/9.0; break;
      default: break;
    }
    int panelWider = ((double)sw/(double)sh) > ratio;
    if(mode==2){
      // Stretch: the legacy full-panel mapped image.
      vw=sw; vh=sh;
    } else if(panelWider){
      // Surface is wider than the chosen output shape.
      if(mode==0){
        // Fit: complete picture, pillarbox on the left/right.
        vh=sh;
        vw=(int)lround((double)sh*ratio);
        if(vw>sw) vw=sw;
      } else {
        // Cover: keep ratio, fill width, crop the top/bottom overflow.
        vw=sw;
        vh=(int)lround((double)sw/ratio);
        if(vh<sh) vh=sh;
      }
    } else {
      // Surface is taller/narrower than the chosen output shape.
      if(mode==0){
        vw=sw;
        vh=(int)lround((double)sw/ratio);
        if(vh>sh) vh=sh;
      } else {
        vh=sh;
        vw=(int)lround((double)sh*ratio);
        if(vw<sw) vw=sw;
      }
    }
    // Zoom around the centre, then shift the finished image by signed panel
    // pixels.  GL's lower-left origin is the opposite of Android's Y axis.
    if(zoom!=100){
      vw=(int)lroundf((float)vw*(float)zoom/100.0f);
      vh=(int)lroundf((float)vh*(float)zoom/100.0f);
      if(vw<1) vw=1;
      if(vh<1) vh=1;
    }
    vx=(sw-vw)/2+dx;
    vy=(sh-vh)/2-dy;
  }
  glViewport(vx,vy,vw,vh);
  g_surfW=sw; g_surfH=sh; g_viewX=vx; g_viewY=vy; g_viewW=vw; g_viewH=vh;
  if (sw != g_lastLogW || sh != g_lastLogH || tw != g_lastLogTw || th != g_lastLogTh ||
      mode != g_lastLogMode || zoom != g_lastLogZoom || dx != g_lastLogDx || dy != g_lastLogDy ||
      aspect != g_lastLogAspect) {
    g_lastLogW = sw; g_lastLogH = sh; g_lastLogTw = tw; g_lastLogTh = th;
    g_lastLogMode=mode; g_lastLogZoom=zoom; g_lastLogDx=dx; g_lastLogDy=dy;
    g_lastLogAspect=aspect;
    rp_log(GTAG, "present #%d: surface=%dx%d hud=%dx%d mode=%d aspect=%d zoom=%d dx=%d dy=%d viewport=(%d,%d %dx%d) flip=%d bgFlip=%d",
           g_renderEvents, sw, sh, tw, th, mode, aspect, zoom, dx, dy, vx, vy, vw, vh, g_flip, g_bgFlip);
  }
  glUseProgram(g_prog);
  glBindBuffer(GL_ARRAY_BUFFER,0);

  // 1) dimmed main-screen backdrop (opaque, centre-cropped)
  if(g_bgTexId){
    glDisable(GL_BLEND);
    drawTex(g_bgTexId, g_bgFlip, g_bgUvScaleX, g_bgUvOffX, g_dim);
  }
  // 2) HUD + overlays (transparent bg) alpha-blended on top
  glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  drawTex(tex, g_flip, 1.0f, 0.0f, 1.0f);
  glDisable(GL_BLEND);

  eglSwapBuffers(dpy,g_auxSurf);

  // restore Unity's surface + the state we changed
  eglMakeCurrent(dpy,mainDraw,mainRead,ctx);
  glBindFramebuffer(GL_FRAMEBUFFER,pFBO);
  glViewport(pVP[0],pVP[1],pVP[2],pVP[3]);
  glUseProgram(pProg);
  glBindBuffer(GL_ARRAY_BUFFER,pVBO);
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,pTex);
  glActiveTexture((GLenum)pActive);
  if(bBlend)glEnable(GL_BLEND); if(bDepth)glEnable(GL_DEPTH_TEST);
  if(bCull)glEnable(GL_CULL_FACE); if(bScis)glEnable(GL_SCISSOR_TEST);
}

UNITY_INTERFACE_EXPORT UnityRenderingEvent UNITY_INTERFACE_API hkGetRenderEventFunc(void){ return OnRenderEvent; }
UNITY_INTERFACE_EXPORT void UNITY_INTERFACE_API hkSetTexture(int texId, int w, int h){
  if (g_texW != w || g_texH != h) rp_log(GTAG, "hkSetTexture: tex=%d %dx%d", texId, w, h);
  g_texId=(GLuint)texId; g_texW=w; g_texH=h;
}
UNITY_INTERFACE_EXPORT void UNITY_INTERFACE_API hkSetBgTexture(int texId){ g_bgTexId=(GLuint)texId; }
UNITY_INTERFACE_EXPORT void UNITY_INTERFACE_API hkSetFlip(int f){ g_flip=f; }
UNITY_INTERFACE_EXPORT void UNITY_INTERFACE_API hkSetBgFlip(int f){ g_bgFlip=f; }
UNITY_INTERFACE_EXPORT void UNITY_INTERFACE_API hkSetDim(float d){ g_dim=d; }

JNIEXPORT void JNICALL Java_com_radit_hkaux_HKAux_nativeSetSurface(JNIEnv* env, jclass c, jobject surface){
  (void)c;
  ANativeWindow* nw = surface ? ANativeWindow_fromSurface(env, surface) : 0;
  if(g_pending){ ANativeWindow_release(g_pending); }
  g_pending = nw; g_swap = 1;
  rp_log(GTAG, "nativeSetSurface window=%p", nw);
}
JNIEXPORT void JNICALL Java_com_radit_hkaux_HKAux_nativeClearSurface(JNIEnv* env, jclass c){
  (void)env;(void)c;
  if(g_pending){ ANativeWindow_release(g_pending); g_pending=0; }
  g_swap = 1;
}

// RP Duo adaptation: the unmodified launcher bytecode reports Android touch
// coordinates divided by the full SurfaceView size.  Map those values through
// the same aspect-preserving box used above.  Negative values are the
// launcher's "no touch" sentinel and must remain negative.  Clamp touches in
// the bars to the nearest edge, as in HKAux.java.
static inline float remap01(float value, int surface, int origin, int span){
  if(value < 0.0f || surface <= 0 || span <= 0) return value;
  float t = (value * (float)surface - (float)origin) / (float)span;
  if(t < 0.0f) t = 0.0f;
  if(t > 1.0f) t = 1.0f;
  return t;
}
JNIEXPORT jfloat JNICALL Java_com_radit_hkaux_HKAux_nativeRemapTouchX(JNIEnv* env, jclass c, jfloat x){
  (void)env; (void)c;
  return remap01(x, g_surfW, g_viewX, g_viewW);
}
JNIEXPORT jfloat JNICALL Java_com_radit_hkaux_HKAux_nativeRemapTouchY(JNIEnv* env, jclass c, jfloat y){
  (void)env; (void)c;
  // GL viewports have their origin at bottom-left; Android MotionEvent Y is
  // top-left.  Convert the bottom-left offset to the top letterbox offset.
  int top = g_surfH - g_viewH - g_viewY;
  return remap01(y, g_surfH, top, g_viewH);
}

// RP Duo Chinese-tab input: the unmodified HKDualScreen hit-tests the actual
// text renderer bounds with only a very small tolerance.  The three Chinese
// labels are narrower than their English counterparts, leaving unresponsive
// gaps between them.  Only HKAux.getTouchX/Y (used solely by HKDualScreen's
// bottom-tab tap polling) call these variants.  Preserve the left fps/gear
// controls and right battery readout, plus all vertical gesture handling.
static inline int remap_tab_glyph_x(float nx, float ny, float *result){
  if (nx < 0.0f || ny < 0.0f) return 0;
  if (ny < 0.85f || nx < 0.14f || nx > 0.855f) return 0;
  // Midpoints between the measured glyph centres in the 1280x960 panel:
  // 物品栏 x=382, 地图 x=637, 护符 x=893.5.  Snap the tap to a label centre
  // so the existing renderer-bounds hit test accepts the whole bottom strip.
  if (nx < 0.398f) *result = 0.29844f;
  else if (nx < 0.598f) *result = 0.49766f;
  else *result = 0.69805f;
  return 1;
}
JNIEXPORT jfloat JNICALL Java_com_radit_hkaux_HKAux_nativeRemapTabTouchX(JNIEnv* env, jclass c, jfloat x, jfloat y){
  (void)env; (void)c;
  float nx = remap01(x, g_surfW, g_viewX, g_viewW);
  float ny = remap01(y, g_surfH, g_surfH - g_viewH - g_viewY, g_viewH);
  float tabX;
  return remap_tab_glyph_x(nx, ny, &tabX) ? tabX : nx;
}
JNIEXPORT jfloat JNICALL Java_com_radit_hkaux_HKAux_nativeRemapTabTouchY(JNIEnv* env, jclass c, jfloat x, jfloat y){
  (void)env; (void)c;
  float nx = remap01(x, g_surfW, g_viewX, g_viewW);
  float ny = remap01(y, g_surfH, g_surfH - g_viewH - g_viewY, g_viewH);
  float tabX;
  remap_tab_glyph_x(nx, ny, &tabX);
  return ny;
}

// Mod-menu touch targets, in bottom-screen viewport-normalised coordinates.
// hkrpduo refreshes this small table from the actual TMP renderer bounds after
// PositionHudStrip.  HKAux.getCleanTapX/Y consult it only for single taps;
// drag coordinates and the three bottom-tab hit columns are left untouched.
// The table is deliberately tiny and lock-free: a frame is either the old or
// the new complete table in practice, never a persistent inconsistent state.
typedef struct { float cx, cy, hw, hh, tx, ty; } HkMenuTouchHit;
static HkMenuTouchHit g_menu_hits[64];
static volatile int g_menu_hit_count;

__attribute__((visibility("default"))) void hkMenuTouchReset(void) {
  g_menu_hit_count = 0;
}
__attribute__((visibility("default"))) void hkMenuTouchAdd(float cx, float cy, float hw, float hh, float tx, float ty) {
  int n = g_menu_hit_count;
  if (n < 0 || n >= 64) return;
  HkMenuTouchHit *h = &g_menu_hits[n];
  h->cx = cx; h->cy = cy; h->hw = hw; h->hh = hh; h->tx = tx; h->ty = ty;
  g_menu_hit_count = n + 1;
}
static int remap_menu_tap(float nx, float ny, float *tx, float *ty) {
  int n = g_menu_hit_count;
  if (n < 0) n = 0;
  if (n > 64) n = 64;
  for (int i = 0; i < n; ++i) {
    const HkMenuTouchHit *h = &g_menu_hits[i];
    if (nx >= h->cx - h->hw && nx <= h->cx + h->hw &&
        ny >= h->cy - h->hh && ny <= h->cy + h->hh) {
      *tx = h->tx; *ty = h->ty;
      return 1;
    }
  }
  return 0;
}
JNIEXPORT jfloat JNICALL Java_com_radit_hkaux_HKAux_nativeRemapMenuTapX(JNIEnv* env, jclass c, jfloat x, jfloat y){
  (void)env; (void)c;
  float nx = remap01(x, g_surfW, g_viewX, g_viewW);
  float ny = remap01(y, g_surfH, g_surfH - g_viewH - g_viewY, g_viewH);
  float tx, ty;
  return remap_menu_tap(nx, ny, &tx, &ty) ? tx : nx;
}
JNIEXPORT jfloat JNICALL Java_com_radit_hkaux_HKAux_nativeRemapMenuTapY(JNIEnv* env, jclass c, jfloat x, jfloat y){
  (void)env; (void)c;
  float nx = remap01(x, g_surfW, g_viewX, g_viewW);
  float ny = remap01(y, g_surfH, g_surfH - g_viewH - g_viewY, g_viewH);
  float tx, ty;
  return remap_menu_tap(nx, ny, &tx, &ty) ? ty : ny;
}

__attribute__((constructor)) static void hkgpu_rpduo_init(void) {
  rp_log(GTAG, "libhkgpu loaded (RP Duo adaptive display r21: Mod touch targets)");
}
