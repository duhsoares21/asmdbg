import sys,time,struct,subprocess,json,ctypes
sys.path.insert(0,"C:/Users/edusc/AppData/Local/hermes/cache/scratch/fx-medicao2")
import h,val
W=h.W;k=h.k
def run(rate=0,uncap=False):
    g=h.G(W+"/wj/build_m2/BrickSmash.exe")
    try:
        g.enter_game();time.sleep(1.0)
        if uncap:g.w32('target_framerate',10_000_000);time.sleep(0.5)
        pre=W+"/cap/sync_%s"%("u" if uncap else "c")
        p=subprocess.Popen([W+"/cap/cap.exe",str(g.hw),"pwfull","2.0",str(g.pid),"%x"%g.a('bb_frames'),pre,"90",str(rate)],stdout=subprocess.PIPE,text=True)
        out=p.communicate(timeout=60)[0]
        # pausa cooperativa e snapshot do diario
        def w64(name,v):
            b=ctypes.c_uint64(v);k.WriteProcessMemory(g.h,g.a(name),ctypes.byref(b),8,None)
        w64('bb_pause_req',1)
        for _ in range(3000):
            if g.r64('bb_paused')==1:break
            time.sleep(0.001)
        nfr=g.r64('bb_frames');pos=g.r64('bb_arch_pos');hist=struct.unpack("<4096I",g.rs('bb_hist',16384));arch=g.rd(g.a('bb_arch'),pos)
        w64('bb_pause_req',0)
        return out,nfr,pos,hist,arch,g
    finally:g.kill()
def analyze(out,nfr,pos,hist,arch,g,uncap):
    d=g.d;base=0x140013000+g.delta
    s=dict(nfr=nfr,hist=hist,arch=arch,ring=b'')
    ch=val.chunks(s)[:-1]
    mem=bytearray(0x140019000-0x140013000+0x3000);mem[0:val.DATA_SZ]=val.init_data
    ox=d['balls']+g.delta-base+4;oy=ox+4
    traj=[]  # estado apos cada chunk
    for kf,c in enumerate(ch):
        val.apply(mem,val.decode(c),base)
        traj.append((struct.unpack("<f",mem[ox:ox+4])[0],struct.unpack("<f",mem[oy:oy+4])[0]))
    raw=open(W+"/cap/sync_%s_frames.raw"%("u" if uncap else "c"),"rb").read();sz=540*800*4
    meta=[l.split() for l in open(W+"/cap/sync_%s_frames.txt"%("u" if uncap else "c"))]
    res=[]
    for i,(idx,f0,f1) in enumerate(meta):
        f0=int(f0);f1=int(f1);fr=raw[i*sz:(i+1)*sz]
        sx=sy=n=0
        for yy in range(300,800):   # regiao abaixo dos blocos
            row=fr[yy*2160:(yy+1)*2160]
            for xx in range(540):
                b,g_,r=row[xx*4],row[xx*4+1],row[xx*4+2]
                if abs(r-62)<6 and abs(g_-164)<6 and abs(b-219)<6:sx+=xx;sy+=yy;n+=1
        if n<10:res.append((i,f0,f1,None));continue
        cx,cy=sx/n,sy/n
        res.append((i,f0,f1,(cx,cy,n)))
    # calibra offset constante (centro do desenho - x,y do jogo) usando a mediana de (cx - x[k]) com k=f1 (suposicao), depois avalia k que minimiza erro
    import statistics
    best=[]
    for i,f0,f1,m in res:
        if not m:continue
        cx,cy,n=m;cand=[]
        for kf in range(max(0,f0-12),min(len(traj),f1+4)):
            x,y=traj[kf];cand.append((kf,x,y))
        best.append((i,f0,f1,cx,cy,cand))
    return res,traj,best
if __name__=="__main__":
    uncap=sys.argv[1]=="u"
    out,nfr,pos,hist,arch,g=run(0,uncap);print(out[-300:])
    res,traj,best=analyze(out,nfr,pos,hist,arch,g,uncap)
    # offset: usa kf=f0..f1: estima o offset (cx-x) escolhendo o menor desvio; 2 passes
    import statistics
    offs=[]
    for i,f0,f1,cx,cy,cand in best:
        for kf,x,y in cand:
            if kf==f0-1:offs.append((cx-x,cy-y))
    ox=statistics.median(o[0] for o in offs);oy=statistics.median(o[1] for o in offs)
    rows=[]
    for i,f0,f1,cx,cy,cand in best:
        errs=[(((cx-ox-x)**2+(cy-oy-y)**2)**.5,kf) for kf,x,y in cand]
        e,kf=min(errs);rows.append(dict(i=i,f_before=f0,f_after=f1,k_img=kf,err_px=round(e,2),lag_vs_after=f1-kf,lag_vs_before=f0-kf))
    json.dump(dict(offset=(ox,oy),rows=rows,nfr=nfr),open(W+"/sync_result_%s.json"%("u" if uncap else "c"),"w"))
    import collections
    print("offset",ox,oy,"n",len(rows))
    print("lag_vs_after",collections.Counter(r['lag_vs_after'] for r in rows))
    print("lag_vs_before",collections.Counter(r['lag_vs_before'] for r in rows))
    print("err max",max(r['err_px'] for r in rows),"med",statistics.median(r['err_px'] for r in rows))
    print("window frames (f_after-f_before)",collections.Counter(r['f_after']-r['f_before'] for r in rows))
