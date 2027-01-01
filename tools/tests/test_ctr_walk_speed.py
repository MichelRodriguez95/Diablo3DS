#!/usr/bin/env python3
"""Steps cross the screen at a similar speed in every direction; multiplayer keeps the original timing."""
from pathlib import Path
import subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
CODE=r'''
#include <cassert>
#include <cmath>
#include "platform/ctr/walk_speed.hpp"
using namespace devilution;
int main(){
 for(bool run:{false,true})for(int d=0;d<8;d++){const auto dir=static_cast<Direction>(d);
  const bool side=dir==Direction::East||dir==Direction::West,up=dir==Direction::North||dir==Direction::South;
  const double px=side?64:up?32:std::hypot(32,16);const int base=run?4:8;
  assert(CtrEvenWalkSkippedFrames(dir,run,true)==0);
  const int ticks=base-CtrEvenWalkSkippedFrames(dir,run,false);assert(ticks>=2);
  const double ratio=(px/ticks)/(64.0/base);assert(ratio>=0.89&&ratio<=1.13);}
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'t.cpp').write_text(CODE)
 subprocess.run(['c++','-std=c++17','-I'+str(ROOT/'Source'),str(p/'t.cpp'),'-o',str(p/'t')],check=True)
 subprocess.run([str(p/'t')],check=True)
print('PASS: screen speed within 13% in all eight directions, walking and running; multiplayer unchanged')
