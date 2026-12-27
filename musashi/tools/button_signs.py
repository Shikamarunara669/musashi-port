#!/usr/bin/env python3
"""Button signs for controllers other than the PS2's: button_signs.py <out.png>. 1024 x 1024, cells of 128 x 128.
Row 0 / 4: the four face buttons by place (bottom, right, left, top), then select and start, left and right stick (Xbox / Nintendo).
Row 1 / 5: L1, R1, L2, R2 by place, two cells each; row 2 / 6: L3, R3. Our own drawing: plain letters on dark buttons, no logos."""
import sys, math, cairocffi as cairo
S=128; X=4                       # drawn 4 times as large, made smaller at the end
import numpy as np, cv2
sur=cairo.ImageSurface(cairo.FORMAT_ARGB32,1024*2,1024*2); c=cairo.Context(sur); c.scale(2,2)
FACE='Poppins'
def text(t,x,y,size,col,face=FACE,bold=True):
    c.select_font_face(face,cairo.FONT_SLANT_NORMAL,cairo.FONT_WEIGHT_BOLD if bold else cairo.FONT_WEIGHT_NORMAL); c.set_font_size(size)
    bx,by,w,h,_,_=c.text_extents(t); c.move_to(x-w/2-bx,y-h/2-by); c.set_source_rgba(*col); c.show_text(t)
def body(path,top=(.27,.27,.31),low=(.09,.09,.12),y0=0,y1=128,rim=(1,1,1,.85)):
    path(0); c.set_source_rgba(0,0,0,.95); c.set_line_width(13); c.set_line_join(cairo.LINE_JOIN_ROUND); c.stroke()     # dark outline: readable on every ground
    path(0); g=cairo.LinearGradient(0,y0,0,y1); g.add_color_stop_rgba(0,*top,1); g.add_color_stop_rgba(1,*low,1); c.set_source(g); c.fill()
    path(1); c.set_source_rgba(*rim); c.set_line_width(4.5); c.stroke()
def disc(cx,cy,r,col,t,tc=(1,1,1,1),size=None):
    def p(i): c.new_path(); c.arc(cx,cy,r-(i and 3),0,2*math.pi)
    body(p,y0=cy-r,y1=cy+r,rim=(*col,1)); text(t,cx,cy,size or r*1.45,tc)
def rrect(x,y,w,h,rs):
    a,b,d,e=rs; c.new_path(); c.arc(x+w-b,y+b,b,-math.pi/2,0); c.arc(x+w-d,y+h-d,d,0,math.pi/2); c.arc(x+e,y+h-e,e,math.pi/2,math.pi); c.arc(x+a,y+a,a,math.pi,1.5*math.pi); c.close_path()
def shoulder(col,row,t,left,trigger):
    x=col*S+26; y=row*S+14; w=204; h=100
    big,small=(48,18) if not trigger else (72,18); r=(49,)*4 if left is None else (big,small,small,small) if left else (small,big,small,small)
    def p(i): k=3 if i else 0; rrect(x+k,y+k,w-2*k,h-2*k,[max(4,q-k) for q in r])
    body(p,y0=y,y1=y+h,rim=(.92,.92,.95,.9)); text(t,x+w/2,y+h/2+1,67,(1,1,1,1))
W=(1,1,1,1)
def small(col,row,draw):
    cx,cy=col*S+64,row*S+64
    def p(i): c.new_path(); c.arc(cx,cy,50-(i and 3),0,2*math.pi)
    body(p,y0=cy-50,y1=cy+50,rim=(.92,.92,.95,.9)); c.set_source_rgba(*W); draw(cx,cy)
def bars(cx,cy):
    for k in(-1,0,1): rrect(cx-25,cy+k*16-4,50,8,(4,)*4); c.fill()
def views(cx,cy):
    c.set_line_width(6); c.set_line_join(cairo.LINE_JOIN_ROUND); c.rectangle(cx-24,cy-20,32,26); c.stroke(); c.rectangle(cx-8,cy-6,32,26); c.set_source_rgba(.17,.17,.2,1); c.fill_preserve(); c.set_source_rgba(*W); c.stroke()
def plus(cx,cy): rrect(cx-28,cy-6,56,12,(5,)*4); c.fill(); rrect(cx-6,cy-28,12,56,(5,)*4); c.fill()
def minus(cx,cy): rrect(cx-28,cy-6,56,12,(5,)*4); c.fill()
def stick(t):
    def d(cx,cy): text(t,cx,cy,48,W)
    return d
G,R,B,Y=(.42,.80,.25),(.94,.30,.26),(.30,.58,.98),(.98,.80,.18)
for i,(t,col) in enumerate((('A',G),('B',R),('X',B),('Y',Y))): disc(i*S+64,64,52,col,t,(*col,1))
small(4,0,views); small(5,0,bars); small(6,0,stick('LS')); small(7,0,stick('RS'))
for i,t in enumerate(('LB','RB','LT','RT')): shoulder(i*2,1,t,i%2==0,i>1)
for i,t in enumerate(('LS','RS')): shoulder(i*2,2,t,None,False)
N=(.93,.93,.96)
for i,t in enumerate('BAYX'): disc(i*S+64,4*S+64,52,N,t,(1,1,1,1))
small(4,4,minus); small(5,4,plus); small(6,4,stick('LS')); small(7,4,stick('RS'))
for i,t in enumerate(('L','R','ZL','ZR')): shoulder(i*2,5,t,i%2==0,i>1)
for i,t in enumerate(('LS','RS')): shoulder(i*2,6,t,None,False)
a=np.frombuffer(sur.get_data(),np.uint8).reshape(2048,2048,4).astype(np.float32)
a=cv2.resize(a,(1024,1024),interpolation=cv2.INTER_AREA); al=a[...,3:]; a[...,:3]=np.where(al>0,a[...,:3]*255/np.maximum(al,1),0)   # straight colors
m=(al[...,0]<1).astype(np.uint8)
cv2.imwrite(sys.argv[1],np.clip(a+.5,0,255).astype(np.uint8))
