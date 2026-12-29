"""Lumo smart-switch enclosure: 120 x 100 x 60 mm outer. Run: python make_enclosure.py
Outputs enclosure_base.stl and enclosure_lid.stl (print base open-side up, lid flat side down)."""
import trimesh, numpy as np
from trimesh.creation import box, cylinder
W, D, H = 120, 100, 60      # outer X, Y, Z
T = 2.5                     # wall
BASE_H = 42                 # base height, lid = 18
LID_H = H - BASE_H
def bx(x0,y0,z0,x1,y1,z1):
    return box(extents=[x1-x0,y1-y0,z1-z0], transform=trimesh.transformations.translation_matrix([(x0+x1)/2,(y0+y1)/2,(z0+z1)/2]))
def cyl(x,y,z0,z1,r,axis='z'):
    c = cylinder(radius=r, height=z1-z0, sections=48)
    if axis=='x': c.apply_transform(trimesh.transformations.rotation_matrix(np.pi/2,[0,1,0]))
    if axis=='y': c.apply_transform(trimesh.transformations.rotation_matrix(np.pi/2,[1,0,0]))
    c.apply_translation([x,y,(z0+z1)/2] if axis=='z' else [x,y,z0])
    return c
def U(*m):
    return trimesh.boolean.union(list(m), engine='manifold')
def S(a,*m):
    return trimesh.boolean.difference([a]+list(m), engine='manifold')

# ---------- BASE ----------
shell = S(bx(0,0,0,W,D,BASE_H), bx(T,T,T,W-T,D-T,BASE_H+1))
posts=[]; post_holes=[]
for px,py in [(7,7),(W-7,7),(7,D-7),(W-7,D-7)]:   # M3 corner posts
    posts.append(cyl(px,py,T,BASE_H,5)); post_holes.append(cyl(px,py,BASE_H-12,BASE_H+1,1.3))
# 2-ch relay HW-383 (73 x 50): mounting holes ~65 x 42, board centred at (45,38); header edge faces back (+Y)
rx, ry = 45, 38
stand=[]; pins=[]
for dx in (-32.5,32.5):
    for dy in (-21,21):
        stand.append(cyl(rx+dx,ry+dy,T,T+5,3.5)); pins.append(cyl(rx+dx,ry+dy,T+5,T+9,1.4))
# HLK-3M05B (34 x 20 x 15) cradle, centre (27,82)
hx,hy=27,82; hlk=[]
for sx in (-1,1):
    hlk.append(bx(hx+sx*17.4-(0.0 if sx>0 else 2.0), hy-12, T, hx+sx*17.4+(2.0 if sx>0 else 0.0), hy+12, T+6))
for sy in (-1,1):
    hlk.append(bx(hx-10, hy+sy*10.4-(0 if sy>0 else 2), T, hx+10, hy+sy*10.4+(2 if sy>0 else 0), T+4))
# ESP32-C3 SuperMini (22.5 x 18) cradle, centre (62,84), USB-C toward back wall
ex,ey=62,84; esp=[]
for sx in (-1,1): esp.append(bx(ex+sx*11.6-(0 if sx>0 else 1.6), ey-9, T, ex+sx*11.6+(1.6 if sx>0 else 0), ey+9, T+8))
esp.append(bx(ex-9,ey-9.0-1.6,T,ex+9,ey-9.0,T+8))
# mains terminal blocks (2x 2-pin 5.08) pads at right side, two screw posts each
tb=[]
for ty in (50,70):
    for dy in (-5,5): tb.append(cyl(97,ty+dy,T,T+4,3.2)); 
base = U(shell,*posts,*stand,*pins,*hlk,*esp,*tb)
# right wall (x=W): glands for AC-in and light-out, fuse holder
def hole_x(y,z,r): 
    c=cylinder(radius=r,height=T*3,sections=48); c.apply_transform(trimesh.transformations.rotation_matrix(np.pi/2,[0,1,0])); c.apply_translation([W,y,z]); return c
def hole_y(x,z,r,y=0):
    c=cylinder(radius=r,height=T*3,sections=48); c.apply_transform(trimesh.transformations.rotation_matrix(np.pi/2,[1,0,0])); c.apply_translation([x,y,z]); return c
cuts=[c for c in post_holes]
cuts += [hole_x(18,22,6.5), hole_x(40,22,6.5),   # AC-in / light-out cable glands (PG7-style, 12-13 mm)
         hole_x(80,22,6.3)]                       # panel fuse holder (12.5 mm)
cuts += [hole_y(105-5,22,3.5,0)]                  # low-voltage wall-switch cable (front wall)
cuts += [bx(ex-5.5,D-T*2,T+2,ex+5.5,D+1,T+8)]     # USB-C slot (back wall)
base = S(base,*cuts)
base.export('enclosure_base.stl')

# ---------- LID (hollow cap, open side down) ----------
lid = S(bx(0,0,0,W,D,LID_H), bx(T,T,-1,W-T,D-T,LID_H-T))
cp=[(7,7),(W-7,7),(7,D-7),(W-7,D-7)]
lid = U(lid,*[cyl(px,py,0,LID_H-T+0.5,5) for px,py in cp])
holes=[cyl(px,py,-1,LID_H+1,1.7) for px,py in cp]            # M3 clearance, screw from top
holes += [cyl(px,py,LID_H-1.2,LID_H+0.1,3.2) for px,py in cp] # countersink-ish recess
for i in range(8):
    holes.append(bx(14+i*5,40,LID_H-T-1,17+i*5,62,LID_H+1))   # vent slots
lid = S(lid,*holes)
lid.export('enclosure_lid.stl')
for n,m in (('base',base),('lid',lid)): print(n, m.bounds.round(1).tolist(), 'watertight', m.is_watertight)
