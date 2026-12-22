import sys,time,struct,json,collections,bisect,ctypes
sys.path.insert(0,"C:/Users/edusc/AppData/Local/hermes/cache/scratch/fx-medicao2")
import h
W=h.W;k=h.k
exe=W+"/wj/build_m2/BrickSmash.exe"
# imagem inicial (.data do arquivo)
pe=open(exe,"rb").read()
DATA_VMA=0x140013000;DATA_SZ=0x1800;DATA_OFF=0x12000;BSS_VMA=0x140019000
init_data=pe[DATA_OFF:DATA_OFF+DATA_SZ]
def ctx_regs(ht):
    raw=ctypes.create_string_buffer(1232+32);addr=(ctypes.addressof(raw)+15)&~15
    struct.pack_into("<I",(ctypes.c_char*1232).from_address(addr),0x30,0x10001F)  # CONTEXT_FULL-ish (control|integer)
    k.GetThreadContext(ht,ctypes.c_void_p(addr))
    c=(ctypes.c_char*1232).from_address(addr).raw
    return dict(r13=struct.unpack_from("<Q",c,0xE0)[0],r14=struct.unpack_from("<Q",c,0xE8)[0],rip=struct.unpack_from("<Q",c,0xF8)[0])
def decode(buf):
    for i in range(0,len(buf)-15,16):
        a,v=struct.unpack_from("<QQ",buf,i);yield a&((1<<56)-1),a>>56,v
def apply(mem,recs,base):
    """mem: bytearray da imagem [base, base+len); recs: iteravel (addr,tag,val). devolve contagem fora de faixa"""
    out=0;pend=None
    for a,tag,v in recs:
        kind=tag>>5;sz=tag&31
        if kind==2:
            pend=(a,v);continue          # rep stos: (rdi, rcx)
        if tag==0x7F:
            ra,rc=pend;fill=a&0xFF
            o=ra-base
            if 0<=o and o+rc<=len(mem):mem[o:o+rc]=bytes([fill])*rc
            else:out+=1
            pend=None;continue
        n=min(sz,8);o=a-base
        if 0<=o and o+n<=len(mem):mem[o:o+n]=struct.pack("<Q",v)[:n]
        else:out+=1
    return out
def kinds(recs):
    c=collections.Counter()
    for a,tag,v in recs:
        kind=tag>>5
        if tag==0x7F:continue
        c[['direct','indirect','rep'][kind]]+=1
    return c
def main():
    res={}
    g=h.G(exe)
    try:
        d=g.d;delta=g.delta
        lo=BSS_VMA;hi=d['bb_ring']  # .bss do jogo = [BSS_VMA, bb_ring)
        # .data tambem tem bb_* (contadores do runtime): excluidos da comparacao
        span_lo=DATA_VMA;span_hi=hi
        res['bss_game_bytes']=hi-BSS_VMA;res['data_bytes']=DATA_SZ
        def w64(name,v):
            b=ctypes.c_uint64(v);k.WriteProcessMemory(g.h,g.a(name),ctypes.byref(b),8,None)
        def snap():
            w64('bb_pause_req',1)
            for _ in range(2000):
                if g.r64('bb_paused')==1:break
                time.sleep(0.001)
            else:raise Exception('sem pausa')
            try:
                rg=dict(r13=g.a('bb_ring'),rip=0)
                nfr=g.r64('bb_frames');pos=g.r64('bb_arch_pos');wr=g.r64('bb_arch_wraps')
                hist=struct.unpack("<4096I",g.rs('bb_hist',16384))
                arch=g.rd(g.a('bb_arch'),pos) if pos else b''
                ring=b'';real=g.rd(span_lo+delta,span_hi-span_lo);state=g.r32('current_state')
            finally:w64('bb_pause_req',0)
            return dict(rg=rg,nfr=nfr,pos=pos,wr=wr,hist=hist,arch=arch,ring=ring,real=real,state=state,cur=0)
        def snap_suspend():
            for tries in range(5000):
                ht=k.OpenThread(0x1FFFFF,False,g.tid);k.SuspendThread(ht)
                rg=ctx_regs(ht)
                tl=g.a('bb_ring')
                if 0x140001000+delta<=rg['rip']<0x140001000+delta+0x118f0 and 0<=rg['r13']-tl<8*1024*1024:break
                k.ResumeThread(ht);k.CloseHandle(ht);time.sleep(0.0003)
            else:raise Exception('nao parou em codigo do jogo')
            try:
                nfr=g.r64('bb_frames');pos=g.r64('bb_arch_pos');wr=g.r64('bb_arch_wraps')
                hist=struct.unpack("<4096I",g.rs('bb_hist',16384))
                arch=g.rd(g.a('bb_arch'),pos) if pos else b''
                cur=rg['r13']-tl;ring=g.rd(tl,cur)
                real=g.rd(span_lo+delta,span_hi-span_lo);state=g.r32('current_state')
            finally:k.ResumeThread(ht)
            return dict(rg=rg,nfr=nfr,pos=pos,wr=wr,hist=hist,arch=arch,ring=ring,real=real,state=state,cur=cur,tries=tries)
        def snap_old():
            ht=k.OpenThread(0x1FFFFF,False,g.tid);k.SuspendThread(ht)
            try:
                rg=ctx_regs(ht)
                nfr=g.r64('bb_frames');pos=g.r64('bb_arch_pos');wr=g.r64('bb_arch_wraps')
                hist=struct.unpack("<4096I",g.rs('bb_hist',16384))
                arch=g.rd(g.a('bb_arch'),pos) if pos else b''
                ring_base=g.a('bb_ring');cur=rg['r13']-ring_base
                ring=g.rd(ring_base,cur) if 0<=cur<8*1024*1024 else b''
                real=g.rd(span_lo+delta,span_hi-span_lo)
                state=g.r32('current_state')
            finally:k.ResumeThread(ht)
            return dict(rg=rg,nfr=nfr,pos=pos,wr=wr,hist=hist,arch=arch,ring=ring,real=real,state=state,cur=cur)
        time.sleep(3.0)
        s=snap();res['menu']=analyze_kinds(s)
        st=g.enter_game();res['state_after_enter']=st
        # amostragem por polling: (f1,x,y,speed,counter,f2)
        sd=g.d
        ax=g.a('balls')+4;ay=g.a('balls')+8;asp=g.a('balls')+32;abc=g.a('ball_counter')
        samples=[];t0=time.time();buf=ctypes.create_string_buffer(4);fa=g.a('bb_frames');bf=ctypes.create_string_buffer(8)
        def rb(a,b,n):k.ReadProcessMemory(g.h,a,b,n,None);return b.raw
        while time.time()-t0<3.0:
            f1=struct.unpack("<Q",rb(fa,bf,8))[0]
            x=struct.unpack("<I",rb(ax,buf,4))[0];y=struct.unpack("<I",rb(ay,buf,4))[0]
            sp=struct.unpack("<I",rb(asp,buf,4))[0];bc=struct.unpack("<I",rb(abc,buf,4))[0]
            f2=struct.unpack("<Q",rb(fa,bf,8))[0]
            samples.append((f1,f2,x,y,sp,bc))
        # varias pausas
        snaps=[]
        for i in range(5):
            time.sleep(0.4);snaps.append(snap())
        res['game']=analyze_kinds(snaps[-1])
        res['validation']=[validate(g,sn) for sn in snaps]
        res['validation_midframe']=[]
        for i in range(12):
            time.sleep(0.25)
            try:
                sn=snap_suspend();v=validate(g,sn);v['tries']=sn['tries'];v['partial_ring_records']=sn['cur']//16;res['validation_midframe'].append(v)
            except AssertionError as e:res['validation_midframe'].append(dict(assert_err=str(e)))
            except Exception as e:res['validation_midframe'].append(dict(err=str(e)))
        res['samples']=check_samples(g,samples,snaps[-1])
        res['entry_state']=snaps[-1]['state']
    finally:g.kill()
    return res
def chunks(s):
    nfr=s['nfr'];hist=s['hist'];pos=0;out=[]
    arch=s['arch']
    for kf in range(nfr):
        n=hist[kf&4095];out.append(arch[pos:pos+n]);pos+=n
    assert pos==len(arch),(pos,len(arch))
    out.append(s['ring'])   # frame em andamento
    return out
def analyze_kinds(s):
    ch=chunks(s);nfr=s['nfr']
    last=ch[max(1,nfr-120):nfr]   # ~120 frames completos mais recentes
    cnt=collections.Counter();sizes=collections.Counter();per=[]
    for c in last:
        recs=list(decode(c));per.append(len(recs));cnt.update(kinds(recs))
        for a,tag,v in recs:
            if tag!=0x7F:sizes[tag&31]+=1
    n=len(last)
    return dict(frames=n,rec_per_frame_mean=sum(per)/n,rec_min=min(per),rec_max=max(per),by_kind_per_frame={k2:v/n for k2,v in cnt.items()},by_size_per_frame={str(k2):v/n for k2,v in sizes.items()},bytes_per_frame=16*sum(per)/n,nfr=nfr,arch_wraps=s['wr'])
def symname(g,a):
    names=sorted((v+g.delta,k2) for k2,v in g.d.items());ad=[x for x,_ in names]
    j=bisect.bisect_right(ad,a)-1;return "%s+%d"%(names[j][1],a-names[j][0])
def validate(g,s):
    base=DATA_VMA+g.delta
    span=len(s['real']);mem=bytearray(span)
    mem[0:DATA_SZ]=init_data
    # relocacoes: valores absolutos em .data iniciais precisam do delta; aplicamos delta em qwords que apontam p/ imagem 0x1400xxxxx
    for o in range(0,DATA_SZ-7,4):
        q=struct.unpack_from("<Q",mem,o)[0]
        if 0x140000000<=q<0x150000000:struct.pack_into("<Q",mem,o,q+g.delta)
    oor=0
    for c in chunks(s):oor+=apply(mem,decode(c),base)
    real=s['real']
    # excluir regioes do proprio runtime (bb_*) e nao-jogo
    skip=[]
    for nme in ('bb_total_bytes','bb_frames','bb_arch_pos','bb_max_bytes','bb_arch_wraps','bb_start_bytes'):skip.append((g.d[nme]+g.delta-base,8))
    def skipped(o):return any(a<=o<a+n for a,n in skip)
    rngs=[(0,DATA_SZ),(BSS_VMA-DATA_VMA,span)]
    inr=lambda o:any(a<=o<b for a,b in rngs)
    diff=[o for o in range(span) if inr(o) and mem[o]!=real[o] and not skipped(o)]
    detail={}
    for o in diff:
        sn=symname(g,base+o)
        if sn.split('+')[0] not in detail or len(detail[sn.split('+')[0]])<3:detail.setdefault(sn.split('+')[0],[]).append((sn,mem[o],real[o]))
    grp=collections.Counter()
    for o in diff:grp[symname(g,base+o).split('+')[0]]+=1
    sym=lambda n:g.d[n]+g.delta-base
    def rdv(b,n,ln=4):return struct.unpack("<I",b[sym(n):sym(n)+4])[0]
    bo=sym('balls')
    out=dict(detail={k2:v for k2,v in list(detail.items())[:14]},ndiff=len(diff),syms_diff=dict(grp.most_common(12)),oor=oor,rip=hex(s['rg']['rip']),
      ball_counter_rec=rdv(mem,'ball_counter'),ball_counter_real=rdv(real,'ball_counter'),
      speed_rec=struct.unpack("<I",mem[bo+32:bo+36])[0],speed_real=struct.unpack("<I",real[bo+32:bo+36])[0],
      x_rec=struct.unpack("<f",mem[bo+4:bo+8])[0],x_real=struct.unpack("<f",real[bo+4:bo+8])[0],
      y_rec=struct.unpack("<f",mem[bo+8:bo+12])[0],y_real=struct.unpack("<f",real[bo+8:bo+12])[0],
      balls_total_equal=bytes(mem[bo:bo+60])==bytes(real[bo:bo+60]),span=span,nfr=s['nfr'],pos=s['pos'])
    out['speed_rec']=struct.unpack("<f",struct.pack("<I",out['speed_rec']))[0];out['speed_real']=struct.unpack("<f",struct.pack("<I",out['speed_real']))[0]
    return out
def check_samples(g,samples,s):
    # reconstroi, por frame, o conjunto de valores de balls[0].x/y/speed/ball_counter durante o frame
    base=DATA_VMA+g.delta;span=len(s['real']);mem=bytearray(span);mem[0:DATA_SZ]=init_data
    for o in range(0,DATA_SZ-7,4):
        q=struct.unpack_from("<Q",mem,o)[0]
        if 0x140000000<=q<0x150000000:struct.pack_into("<Q",mem,o,q+g.delta)
    sym=lambda n:g.d[n]+g.delta-base
    tr={'x':sym('balls')+4,'y':sym('balls')+8,'sp':sym('balls')+32,'bc':sym('ball_counter')}
    vals={n:{} for n in tr}   # frame idx -> set de valores (inicio do frame + escritas)
    ch=chunks(s)
    for kf,c in enumerate(ch):
        for n,o in tr.items():vals[n][kf]={bytes(mem[o:o+4])}
        for a,tag,v in decode(c):
            if tag>>5==2 or tag==0x7F:
                apply(mem,[(a,tag,v)],base);continue   # (rep nao rastreado individualmente)
            apply(mem,[(a,tag,v)],base)
            for n,o in tr.items():
                if base+o<=a<base+o+4 or a<=base+o<a+8 and a+min(tag&31,8)>base+o:vals[n][kf].add(bytes(mem[o:o+4]))
    ok=collections.Counter();tot=0;miss=[]
    for f1,f2,x,y,sp,bc in samples:
        if f1!=f2 or f1>=len(ch):continue
        tot+=1;kf=f1
        for n,v in (('x',x),('y',y),('sp',sp),('bc',bc)):
            if struct.pack("<I",v) in vals[n].get(kf,()):ok[n]+=1
            elif len(miss)<8:miss.append((n,f1,hex(v),[x_.hex() for x_ in vals[n].get(kf,())]))
    nv=lambda n:sum(len(vals[n][kf]) for kf in range(len(ch)))
    return dict(samples_total=len(samples),usable=tot,match=dict(ok),miss=miss,xchg_values_total=nv('x'))
if __name__=="__main__":
    r=main();json.dump(r,open(W+"/val_result.json","w"),indent=1);print(json.dumps(r,indent=1)[:6000])
