#!/usr/bin/env python3
"""Execute real HUD touch handlers: casting, choosing, D-pad use, swaps and safe cancellation."""
from pathlib import Path
import subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
s=(ROOT/'Source/controls/game_controls.cpp').read_text()
def fn(signature):
 a=s.index(signature);b=s.index('{',a);d=1;c=b+1
 while d:d+=(s[c]=='{')-(s[c]=='}');c+=1
 return s[a:c]
pre=r'''
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "platform/ctr/ui_geometry.hpp"
#include "platform/ctr/belt_gesture.hpp"
#include "platform/ctr/touch_geometry.hpp"
using namespace devilution;
using Uint32=uint32_t;using Uint8=uint8_t;
constexpr int SDL_EVENT_MOUSE_BUTTON_DOWN=1,SDL_EVENT_MOUSE_MOTION=2,SDL_EVENT_MOUSE_BUTTON_UP=3,SDL_BUTTON_LEFT=1;
constexpr int MaxBeltItems=8,CMD_DELBELTITEMS=10;
struct Item {int _iSeed=0,IDidx=0,_iCreateInfo=0,_iMiscId=0,_iSpell=0;bool isEmpty()const{return IDidx==0;}bool isScroll()const{return _iMiscId==2;}};
struct Player{Item SpdList[8],HoldItem;void CalcScrolls(){}}player;
Player *MyPlayer=&player;
bool MyPlayerIsDead=false,invflag=false,CharFlag=false,SpellbookFlag=false,QuestLogIsOpen=false;
bool IsStashOpen=false,qtextflag=false,ChatFlag=false,DropGoldFlag=false,SpellSelectFlag=false,menu=false,store=false;
int PauseMode=0,gnScreenWidth=640;
bool gmenu_is_active(){return menu;}bool IsPlayerInStore(){return store;}
Point MousePosition;uint32_t now=0;uint32_t SDL_GetTicks(){return now;}
enum class ControlTypes{KeyboardAndMouse,Gamepad};ControlTypes ControlMode=ControlTypes::KeyboardAndMouse;
CtrBeltGesture HudBeltGesture;Item HudBeltOriginal;bool HudTouchDown=false;int SelectedBeltSlot=-1;
int casts=0,used=0,targets=0,last=-1;std::vector<int> changed,removed;
void CastCtrSpellShortcut(int slot){casts++;last=slot;}
void UseBeltSlot(int slot){used++;last=slot;player.SpdList[slot]={};}
void UpdateSpellTarget(int){targets++;}
void RedrawEverything(){}
int zooms=0;void CycleHudMapZoom(){zooms++;}
void NetSendCmdChBeltItem(bool,int slot){changed.push_back(slot);}
void NetSendCmdParam1(bool,int,int slot){removed.push_back(slot);}
void check(bool v){if(!v)std::abort();}
void point(Point p){MousePosition={p.x*2,p.y+240};}
'''
code=pre+'\n'.join(fn(x) for x in ['bool CtrHudTouchAllowed()', 'Point CtrHudTouchPoint()', 'int CtrHudBeltHit(', 'bool CtrHudBeltUnchanged()', 'void Update3DSHudTouch()', 'int CtrSelectedBeltSlot()', 'void UseSelectedBeltItem()', 'int CtrHudDraggedBeltSlot()', 'bool Handle3DSHudTouch('])+r'''
void down(int slot){point(CtrBottomBeltSlot(slot).Center());check(Handle3DSHudTouch(1,1));}
void up(){check(Handle3DSHudTouch(3,1));}
int main(){
 // What the stylus touches is what the game sees, edges included. SDL centers the 320 columns in 640.
 for(int px=0;px<320;px++){const int x=CtrTouchToCanvasX(px+160);MousePosition={x,300};check(x>=0&&x<640);check(std::abs(CtrHudTouchPoint().x-px)<=1);}
 for(int slot=0;slot<8;slot++){const Rectangle r=CtrBottomBeltSlot(slot);for(int px=r.position.x;px<r.position.x+r.size.width;px++){MousePosition={CtrTouchToCanvasX(px+160),240+r.position.y+r.size.height/2};check(CtrHudBeltHit(CtrHudTouchPoint())==slot);}}
 point(CtrBottomInfoBox.Center());check(Handle3DSHudTouch(1,1));up();check(zooms==1&&used==0&&casts==0);
 for(int i=0;i<4;i++){point(CtrHudSpellSlot(i).Center());check(Handle3DSHudTouch(1,1));up();check(casts==i+1&&last==i);}
 UseSelectedBeltItem();check(used==0&&CtrSelectedBeltSlot()==-1); // empty belt
 // Touching chooses, however long it lasts. Only D-pad Down uses the item.
 player.SpdList[2]={1,1};player.SpdList[5]={2,1};player.SpdList[6]={3,4,0,7};
 UseSelectedBeltItem();check(used==0&&CtrSelectedBeltSlot()==2); // the first press with nothing chosen only chooses
 down(5);check(CtrSelectedBeltSlot()==5);now+=5000;Update3DSHudTouch();up();check(used==0&&!player.SpdList[5].isEmpty());
 UseSelectedBeltItem();check(used==1&&last==5&&player.SpdList[5].isEmpty()&&CtrSelectedBeltSlot()==2); // next one of the same kind
 UseSelectedBeltItem();check(used==2&&last==2&&CtrSelectedBeltSlot()==-1&&!player.SpdList[6].isEmpty()); // never moves on to another kind
 player.SpdList[6]={};
 player.SpdList[0]={10,1};player.SpdList[1]={11,2};
 down(0);point(CtrBottomBeltSlot(1).Center());Handle3DSHudTouch(2,0);check(CtrHudDraggedBeltSlot()==0);Update3DSHudTouch();up();check(used==2);
 check(player.SpdList[0]._iSeed==11&&player.SpdList[1]._iSeed==10);check(changed.size()==2&&CtrSelectedBeltSlot()==1);
 down(1);point(CtrBottomBeltSlot(7).Center());Handle3DSHudTouch(2,0);up();check(player.SpdList[1].isEmpty()&&player.SpdList[7]._iSeed==10);check(removed.back()==1);
 down(7);point({0,150});Handle3DSHudTouch(2,0);up();check(player.SpdList[7]._iSeed==10);
 down(7);player.SpdList[7]._iSeed=99;Update3DSHudTouch();check(HudBeltGesture.slot==-1);up();check(used==2&&player.SpdList[7]._iSeed==99);
 player.SpdList[2]={20,3,0,2,42};down(2);up();UseSelectedBeltItem();check(used==3&&targets==1);
 invflag=true;point(CtrBottomBeltSlot(0).Center());check(!Handle3DSHudTouch(1,1));UseSelectedBeltItem();check(used==3);invflag=false;
 down(0);menu=true;Update3DSHudTouch();up();UseSelectedBeltItem();check(used==3);menu=false;
 // Tremor tolerance and a drag that returns to origin.
 CtrBeltGesture g;g.Begin(0,{20,20});g.Update({22,21});check(!g.dragging);g.Update({30,20});check(g.dragging);g.Update({20,20});check(g.dragging);
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'t.cpp').write_text(code)
 subprocess.run(['c++','-std=c++17','-fsanitize=address,undefined','-I'+str(ROOT/'Source'),str(p/'t.cpp'),'-o',str(p/'t')],check=True)
 subprocess.run([str(p/'t')],check=True)
print('PASS: touch matches the stylus on every column, map tap zoom, four touch casts, touch only chooses, D-pad Down uses, scroll targeting, occupied/empty belt swaps, cancel and item mutation (ASan/UBSan)')
