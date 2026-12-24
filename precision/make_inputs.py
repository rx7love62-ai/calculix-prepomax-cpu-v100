# SPDX-License-Identifier: GPL-2.0-only
"""Generate the 29 additional input decks. Use a fresh directory."""
from pathlib import Path
import hashlib, math, json, sys
def generate(label,nx,ny,nz,length,width,depth,nu=0.30):
    q=decks/(label+'.inp')
    if q.exists():return
    def node(i,j,k):return 1+(i*(ny+1)+j)*(nz+1)+k
    with q.open('x',encoding='ascii',newline='\n') as f:
        w=f.write
        w(f'*HEADING\nTwisted cantilever {label}\n*NODE\n')
        for i in range(nx+1):
            t=i/nx
            ang=t*.14
            c,s=math.cos(ang),math.sin(ang)
            for j in range(ny+1):
                y=(j/ny-.5)*width*(1-.08*t)
                for k in range(nz+1):
                    z=(k/nz-.5)*depth
                    w(f'{node(i,j,k)},{t*length:.10f},{c*y-s*z+.03*width*t*t:.10f},{s*y+c*z:.10f}\n')
        w('*ELEMENT,TYPE=C3D8,ELSET=BODY\n')
        eid=0
        for i in range(nx):
            for j in range(ny):
                for k in range(nz):
                    eid+=1
                    ns=[node(i+a,j+b,k+d) for d in [0,1] for a,b in [(0,0),(1,0),(1,1),(0,1)]]
                    w(','.join(map(str,[eid,*ns]))+'\n')
        for i,side in [(0,'SUPPORT'),(nx,'LAND')]:
            w('*NSET,NSET='+side+'\n')
            ids=[str(node(i,j,k)) for j in range(ny+1) for k in range(nz+1)]
            for k in range(0,len(ids),12):w(','.join(ids[k:k+12])+'\n')
        w('*SOLID SECTION,ELSET=BODY,MATERIAL=STEEL\n*MATERIAL,NAME=STEEL\n*ELASTIC\n')
        w(f'210000.,{nu}\n*BOUNDARY\nSUPPORT,1,3,0\n*STEP\n*STATIC,SOLVER=PARDISO\n1,1,1.e-5,1\n')
        w('*CLOAD\nLAND,3,-0.001\n*NODE PRINT,NSET=SUPPORT,TOTALS=ONLY\nRF\n*NODE FILE\nU,RF\n*EL FILE\nS\n*END STEP\n')
def part(name,L,width,H,twist,*,tet=False,axial=False,rot=False,pin=False,tube=False,bow=.025,scale=1.,nu=.30):
    nx,ny,nz=(30,8,6) if tet else (100,13,9)
    if tube:nx,ny,nz=106,16,12
    f=2 if tet else 1
    nodes={};elements=[]
    def node(i,j,k):
        key=(i,j,k)
        if key not in nodes:nodes[key]=len(nodes)+1
        return nodes[key]
    def co(i,j,k):
        t=i/(nx*f)
        y=(j/(ny*f)-.5)*width*(1-.27*t)
        z=(k/(nz*f)-.5)*H*(1-.15*t)
        a=twist*t
        x=L*t
        y,z=y*math.cos(a)-z*math.sin(a)+width*bow*t*t,y*math.sin(a)+z*math.cos(a)
        if rot:
            a=.528
            x,y=x*math.cos(a)-y*math.sin(a)+23,x*math.sin(a)+y*math.cos(a)-17
            z=z+9
        return [scale*v for v in (x,y,z)]
    for i in range(nx):
        for j in range(ny):
            for k in range(nz):
                if tube and 2<=j<ny-2 and 2<=k<nz-2:continue
                h=[(f*(i+a),f*(j+b),f*(k+d)) for d in (0,1) for a,b in ((0,0),(1,0),(1,1),(0,1))]
                if not tet:
                    elements.append([node(*u) for u in h])
                else:
                    ring=[1,2,3,7,4,5,1]
                    for r,s in zip(ring,ring[1:]):
                        cell=[h[jj] for jj in (0,r,s,6)]
                        for m,n in ((0,1),(1,2),(2,0),(0,3),(1,3),(2,3)):
                            cell.append(tuple((a+b)//2 for a,b in zip(cell[m],cell[n])))
                        elements.append([node(*u) for u in cell])
    p=decks/(name+'.inp')
    with p.open('x',encoding='ascii',newline='\n') as output:
        w=output.write
        w('*HEADING\nPreselection validation '+name+'\n*NODE\n')
        for key,id in nodes.items():w(str(id)+','+','.join(f'{v:.12g}' for v in co(*key))+'\n')
        w('*ELEMENT,TYPE='+('C3D10' if tet else 'C3D8')+',ELSET=SOLID\n')
        for eid,row in enumerate(elements,1):w(','.join(map(str,[eid,*row]))+'\n')
        for edge,nset in ((0,'ROOT'),(nx*f,'TIP')):
            members=[str(id) for (i,j,k),id in nodes.items() if i==edge]
            w('*NSET,NSET='+nset+'\n')
            for k in range(0,len(members),12):w(','.join(members[k:k+12])+'\n')
        w('*SOLID SECTION,ELSET=SOLID,MATERIAL=M\n*MATERIAL,NAME=M\n*ELASTIC\n')
        w(f'70000.,{nu}\n*BOUNDARY\nROOT,1,3,0.\n')
        if pin:w(f'{nodes[(nx*f,0,0)]},2,2,0.\n')
        w('*STEP\n*STATIC,SOLVER=PARDISO\n1.,1.,1.e-5,1.\n*CLOAD\n')
        w(f'TIP,{1 if axial else 3},-0.001\n*NODE PRINT,NSET=ROOT,TOTALS=ONLY\nRF\n*NODE FILE\nU,RF\n*EL FILE\nS\n*END STEP\n')
    print(name,len(nodes),len(elements))

def make(folder, names=None):
    global decks
    decks=Path(folder)
    decks.mkdir(parents=True,exist_ok=False)
    def need(label):return names is None or label in names
    for length in (48,72,96,120,144,168,192,216,240,288,336):
        if need('Rod'+str(length)):generate('Rod'+str(length),156,10,6,length,10,6)
    for depth in (10,7,5,4,3,2):
        if need('Sheet'+str(depth)):generate('Sheet'+str(depth),56,36,5,90,49,depth)
    if need('LongBend'):generate('LongBend',240,16,10,380,16,10)
    if need('WideBend'):generate('WideBend',88,60,8,140,76,4)
    if need('ShortTaper'):part('ShortTaper',52,20,12,.34)
    if need('LongTaper'):part('LongTaper',220,18,7,.28)
    if need('RotatedTaper'):part('RotatedTaper',220,18,7,.28,rot=True)
    if need('ScaleTaper'):part('ScaleTaper',220,18,7,.28,scale=.2)
    if need('Hollow'):part('Hollow',190,20,12,.26,tube=True)
    if need('ThinWing'):part('ThinWing',120,53,3,.11,bow=.045,nu=.33)
    if need('Axial'):part('Axial',115,17,12,.0,axial=True,bow=0.)
    if need('ExtraSupport'):part('ExtraSupport',66,13,12,.24,pin=True)
    if need('TetStub'):part('TetStub',48,20,15,.18,tet=True)
    if need('TetTaper'):part('TetTaper',185,20,7,.18,tet=True)
    expected=json.loads(Path(__file__).with_name("inputs.json").read_bytes())
    actual={p.stem:hashlib.sha256(p.read_bytes()).hexdigest() for p in decks.glob("*.inp")}
    if actual != {k:h for k,h in expected.items() if need(k)}:raise ValueError("Input mismatch. Check platform math and input hashes.")
    print(len(actual),"generated input hashes matched")
if __name__=="__main__":
    if len(sys.argv)!=2:raise SystemExit("Usage: python make_inputs.py NEW_FOLDER")
    make(sys.argv[1])
