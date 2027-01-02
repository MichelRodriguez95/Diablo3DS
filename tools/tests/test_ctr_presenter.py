#!/usr/bin/env python3
"""Execute the production presenter with host mocks for the 3DS framebuffer API.

Checks the camera scaling and UI composition on the 800x240 top screen, native
panels, movie-only frames, GPU suspension and recovery, and that nothing is ever
drawn on a buffer that is still being displayed. Runs with and without the New
3DS worker thread. No emulator or hardware is implied.
"""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
STUBS = {
    'SDL.h': '''#pragma once
#include <cstdint>
struct SDL_Color { uint8_t r, g, b, unused; };
struct SDL_PixelFormat { uint8_t BitsPerPixel; };
struct SDL_Surface { int w, h, pitch; void *pixels; SDL_PixelFormat *format; };
''',
    '3ds.h': '''#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
using u8=uint8_t; using u16=uint16_t; using u32=uint32_t; using s64=int64_t; using u64=uint64_t; using Result=int;
#define R_SUCCEEDED(r) ((r)>=0)
enum GSPGPU_FramebufferFormat { GSP_RGBA8_OES, GSP_BGR8_OES, GSP_RGB565_OES };
enum gfxScreen_t { GFX_TOP, GFX_BOTTOM };
enum gfx3dSide_t { GFX_LEFT, GFX_RIGHT };
enum { GSP_SCREEN_TOP, GSP_SCREEN_BOTTOM };
bool gspHasGpuRight();
bool gspIsPresentPending(unsigned);
void svcSleepThread(s64);
void gfxSet3D(bool);
void gfxSetWide(bool);
u8 *gfxGetFramebuffer(gfxScreen_t, gfx3dSide_t, u16 *, u16 *);
GSPGPU_FramebufferFormat gfxGetScreenFormat(gfxScreen_t);
void gfxSetScreenFormat(gfxScreen_t, GSPGPU_FramebufferFormat);
void GSPGPU_FlushDataCache(const void *, u32);
void gfxFlushBuffers();
void gfxScreenSwapBuffers(gfxScreen_t, bool);
Result APT_CheckNew3DS(bool *);
enum { RESET_ONESHOT };
struct LightEvent { std::mutex m; std::condition_variable c; bool set=false; };
inline void LightEvent_Init(LightEvent *e,int) { e->set=false; }
inline void LightEvent_Signal(LightEvent *e) { { std::lock_guard<std::mutex> l(e->m); e->set=true; } e->c.notify_one(); }
inline void LightEvent_Wait(LightEvent *e) { std::unique_lock<std::mutex> l(e->m); e->c.wait(l,[&]{return e->set;}); e->set=false; }
constexpr u64 U64_MAX=UINT64_MAX;
using Thread=std::thread *;
inline std::atomic_int liveThreads{0};
inline Thread threadCreate(void (*fn)(void *),void *arg,size_t,int,int core,bool detached) {
    if (core!=2 || detached) return nullptr;
    return new std::thread([=]{ ++liveThreads; fn(arg); --liveThreads; });
}
inline Result threadJoin(Thread t,u64) { t->join(); return 0; }
inline void threadFree(Thread t) { delete t; }
''',
    'citro3d.h': '''#pragma once
constexpr int C3D_FRAME_SYNCDRAW=1, C3D_FRAME_NONBLOCK=4, GX_CMDLIST_FLUSH=2;
bool C3D_FrameBegin(int);
void C3D_FrameEnd(int);
''',
}
TEST = r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <3ds.h>
#include "platform/ctr/display.hpp"
#include "platform/ctr/world_view.hpp"
#include "platform/ctr/pixel_geometry.hpp"
using namespace devilution;
#define check(ok) do { if(!(ok)) { std::fprintf(stderr,"failed line %d\n",__LINE__); std::abort(); } } while(0)
bool gpu=true, failBegin=false, isNew=false, wide=false;
int beginCalls=0;
std::array<GSPGPU_FramebufferFormat,2> formats{GSP_BGR8_OES,GSP_BGR8_OES};
// Two buffers per screen. A swap is pending until the "VBlank" that shows it.
struct Screen {
    std::array<std::vector<uint16_t>,2> buffers;
    std::atomic_int back{0}, pendingPolls{0}, swaps{0};
};
Screen screens[2];
bool gspHasGpuRight() { return gpu; }
void gfxSet3D(bool value) { check(!value); wide=false; }
void gfxSetWide(bool value) { wide=value; }
bool gspIsPresentPending(unsigned s) { return screens[s].pendingPolls>0; }
void svcSleepThread(s64) { for (auto &s : screens) if (s.pendingPolls>0) --s.pendingPolls; }
u8 *gfxGetFramebuffer(gfxScreen_t s, gfx3dSide_t eye, u16 *, u16 *) {
    check(eye==GFX_LEFT && formats[s]==GSP_RGB565_OES && (s==GFX_BOTTOM || wide));
    // The buffer shown until the next VBlank must never be handed out to draw on.
    check(screens[s].pendingPolls==0);
    return reinterpret_cast<u8 *>(screens[s].buffers[screens[s].back].data());
}
GSPGPU_FramebufferFormat gfxGetScreenFormat(gfxScreen_t s) { return formats[s]; }
void gfxSetScreenFormat(gfxScreen_t s, GSPGPU_FramebufferFormat f) { formats[s]=f; }
void GSPGPU_FlushDataCache(const void *, u32) {}
void gfxFlushBuffers() {}
void gfxScreenSwapBuffers(gfxScreen_t s, bool is3D) { check(!is3D); screens[s].back=1-screens[s].back; screens[s].pendingPolls=3; ++screens[s].swaps; }
Result APT_CheckNew3DS(bool *v) { *v=isNew; return 0; }
bool C3D_FrameBegin(int flags) { ++beginCalls; check(flags==4); return !failBegin; }
void C3D_FrameEnd(int) {}
uint16_t pack(int r,int g,int b) { return uint16_t((r>>3)<<11 | (g>>2)<<5 | (b>>3)); }
std::array<SDL_Color,256> palette{};
uint16_t color(uint8_t i) { return pack(palette[i].r,palette[i].g,palette[i].b); }
uint16_t shown(int s,int x,int y) { CTR_WaitFramePresenter(); return screens[s].buffers[1-screens[s].back][x*240+239-y]; }
// Independent area average: weights of the world pixels below each screen pixel.
void checkCamera(const std::vector<uint8_t> &scene,int pitch,int x,int y) {
    const double x0=x*2/3.0,x1=x0+2/3.0,y0=y*4/3.0,y1=y0+4/3.0;
    double c[3]{};
    for(int sy=int(y0);sy<std::ceil(y1-1e-9);++sy) for(int sx=int(x0+1e-9);sx<std::ceil(x1-1e-9);++sx) {
        const double w=(std::min(x1,sx+1.0)-std::max(x0,double(sx)))*(std::min(y1,sy+1.0)-std::max(y0,double(sy)))/(x1-x0)/(y1-y0);
        const uint16_t p=color(scene[sy*pitch+sx]);
        c[0]+=w*(p>>11); c[1]+=w*((p>>5)&63); c[2]+=w*(p&31);
    }
    const uint16_t p=shown(GFX_TOP,x,y);
    // Each of the three halvings drops at most half a step.
    for (auto [got,want] : {std::pair<int,double>{p>>11,c[0]},{(p>>5)&63,c[1]},{p&31,c[2]}})
        check(got<=want+1e-6 && got>=want-1.51);
}
int main(int argc,char **) {
    isNew=argc>1;
    for (auto &b : screens[0].buffers) b.assign(800*240,0xF81F);
    for (auto &b : screens[1].buffers) b.assign(320*240,0xF81F);
    for (int i=0;i<256;++i) palette[i]={uint8_t(i),uint8_t(i*7),uint8_t(255-i),0};
    CTR_UpdateBottomPalette(palette.data());
    // Pitch padding catches accidental width-as-pitch access.
    constexpr int pitch=648, worldPitch=541, panelPitch=408;
    std::vector<uint8_t> ui(pitch*480,0), scene(worldPitch*CtrWorldHeight()), panel(panelPitch*240);
    for (size_t i=0;i<scene.size();++i) scene[i]=uint8_t(i*2654435761u>>13);
    for (size_t i=0;i<panel.size();++i) panel[i]=uint8_t(i*40503u>>5);
    for (int y=0;y<240;++y) for (int x=0;x<640;++x) ui[y*pitch+x]=CtrWorldKeyIndex;
    SDL_PixelFormat pf{8};
    SDL_Surface surface{640,480,pitch,ui.data(),&pf};
    auto &top=screens[GFX_TOP]; auto &bottom=screens[GFX_BOTTOM];
    auto present=[&]{ check(CTR_PresentFrame(&surface)); CTR_WaitFramePresenter(); };
    auto presentWorld=[&]{ CTR_SetWorldFrame({scene.data(),worldPitch}); present(); };
    CTR_ConfigureFramePresenter(true);
    // Transient startup failure is consumed, not handed to SDL_Flip.
    failBegin=true; present(); check(top.swaps==0 && beginCalls==1); failBegin=false;
    presentWorld(); check(beginCalls==2 && top.swaps==1 && bottom.swaps==1 && wide);
    for (int y=0;y<240;++y) for (int x=0;x<800;++x) checkCamera(scene,worldPitch,x,y);
    // UI pixels cover two wide columns, up to the right edge; the dim key halves the world.
    ui[50*pitch+638]=240; ui[70*pitch+320]=CtrWorldDimKeyIndex;
    const uint16_t bright=shown(GFX_TOP,400,70);
    presentWorld();
    check(shown(GFX_TOP,798,50)==color(240) && shown(GFX_TOP,799,50)==color(240));
    checkCamera(scene,worldPitch,797,50);
    check(shown(GFX_TOP,400,70)==((bright>>1)&0x7BEF));
    // Opaque 400x240 panels keep every pixel.
    CTR_SetWorldFrame({panel.data(),panelPitch,true}); present();
    for (int y=0;y<240;++y) for (int x=0;x<800;++x)
        if (!(y==50 && x>=798) && !(y==70 && x/2==200)) check(shown(GFX_TOP,x,y)==color(panel[y*panelPitch+x/2]));
    // Too narrow for the camera: ignored instead of read out of bounds.
    std::fill(ui.begin(),ui.end(),0); ui[100*pitch+320]=150;
    CTR_SetWorldFrame({panel.data(),panelPitch}); present();
    // A movie/plain UI frame cannot reuse the previous scene.
    check(shown(GFX_TOP,400,100)==color(150) && shown(GFX_TOP,401,100)==color(150) && shown(GFX_TOP,0,0)==color(0));
    for (int y=0;y<240;++y) for (int x=0;x<320;++x) check(shown(GFX_BOTTOM,x,y)==color(0));
    // Native 320-wide glyph strokes never interpolate into neighboring pixels.
    ui[300*pitch+638]=200; ui[300*pitch+639]=200; present();
    check(shown(GFX_BOTTOM,319,60)==color(200) && shown(GFX_BOTTOM,318,60)==color(0));
    // Changing the canvas after presenting must not alter the frame in flight.
    for (int i=0;i<50;++i) {
        std::fill(ui.begin(),ui.begin()+240*pitch,uint8_t(30+i)); check(CTR_PresentFrame(&surface));
        std::fill(ui.begin(),ui.begin()+240*pitch,0);
        const uint16_t expected=color(uint8_t(30+i));
        auto changed=palette; changed[30+i]={1,2,3,0}; CTR_UpdateBottomPalette(changed.data());
        for (int x : {0,399,799}) check(shown(GFX_TOP,x,i)==expected);
        CTR_UpdateBottomPalette(palette.data());
    }
    const int savedSwaps=top.swaps;
    gpu=false; present(); check(top.swaps==savedSwaps);
    gpu=true; present(); check(top.swaps==savedSwaps+1);
    CTR_InvalidateFramePresenter();
    failBegin=true; present(); check(top.swaps==savedSwaps+1);
    failBegin=false; wide=false; presentWorld(); check(top.swaps==savedSwaps+2 && wide);
    // Native bottom frame bypasses 640->320 downscale and repeats cleanly.
    std::vector<uint8_t> botNative(320*240, 120);
    CTR_SetWorldFrame({scene.data(),worldPitch}); CTR_SetBottomFrame({botNative.data(),320,true}); present();
    check(shown(GFX_BOTTOM,10,10)==color(120));
    const int bottomSwaps=bottom.swaps;
    CTR_SetWorldFrame({scene.data(),worldPitch}); CTR_RepeatBottomFrame(); present();
    check(bottom.swaps==bottomSwaps+1); // Updates second double-buffer once.
    CTR_SetWorldFrame({scene.data(),worldPitch}); CTR_RepeatBottomFrame(); present();
    check(bottom.swaps==bottomSwaps+1); // Bottom framebuffer now clean, only top swapped.
    // SDL's own route gets the normal screen mode back.
    CTR_ConfigureFramePresenter(false);
    check(!CTR_PresentFrame(&surface) && !wide);
    // The worker ends when asked to, as often as needed, and starts again with the next picture.
    for (int i=0;i<20;++i) {
        CTR_StopFramePresenter(); CTR_StopFramePresenter(); check(liveThreads==0);
        CTR_ConfigureFramePresenter(true); const int before=top.swaps; present();
        check(top.swaps==before+1 && liveThreads==(isNew ? 1 : 0));
    }
    return 0; // the exit handler ends the last one
}
'''
with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    for name, contents in STUBS.items():
        (folder/name).write_text(contents)
    (folder/'test.cpp').write_text(TEST)
    executable = folder/'presenter'
    subprocess.run([os.environ.get('CXX','c++'), '-std=c++17', '-Wall', '-Wextra',
                    '-Werror', '-Wno-unused-parameter', '-pthread', '-fsanitize=address,undefined', '-I'+str(folder),
                    '-I'+str(ROOT/'Source'), str(ROOT/'Source/platform/ctr/display.cpp'),
                    str(folder/'test.cpp'), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
    subprocess.run([str(executable), 'new3ds'], check=True)
print('PASS: camera area average, UI composition, native panels, movie routing, pixel edges, GPU recovery; never draws on the displayed buffer, with and without the worker (ASan/UBSan)')
