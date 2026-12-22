import re,os,sys,json,shutil,collections
W="C:/Users/edusc/AppData/Local/hermes/cache/scratch/fx-medicao2"
SRC=W+"/bs/src";OUT=W+"/wj/src"
WRITE={'mov','movss','movsd','movq','movd','movdqa','movdqu','movaps','movups','inc','dec','add','sub','and','or','xor','neg','not','shl','shr','sar'}
NOWRITE={'cmp','test','ucomiss','comiss','push','call','jmp','mul','div','idiv','imul','cvtsi2ss','cvttss2si','lea','pxor'}
SZ={'byte':1,'word':2,'dword':4,'qword':8,'xmmword':16,'oword':16}
R8={'al','bl','cl','dl','sil','dil','r8b','r9b','r10b','r11b','r12b','r13b','r14b','r15b','ah','bh','ch','dh'}
R16={'ax','bx','cx','dx','si','di','r8w','r9w','r10w','r11w','r12w','r13w','r14w','r15w'}
R32={'eax','ebx','ecx','edx','esi','edi','r8d','r9d','r10d','r11d','r12d','r13d','r14d','r15d'}
R64={'rax','rbx','rcx','rdx','rsi','rdi','r8','r9','r10','r11','r12','r13','r14','r15'}
REGW=re.compile(r'\b(r[a-ds]x|r[sd]i|r[sb]p|r(?:8|9|1[0-5])[dwb]?|e[a-ds]x|e[sd]i|e[sb]p|[a-d]x|[sd]i|[a-d]l)\b')
def split_ops(s):
    ops=[];d=0;cur=''
    for c in s:
        if c=='[':d+=1
        if c==']':d-=1
        if c==',' and d==0:ops.append(cur.strip());cur=''
        else:cur+=c
    if cur.strip():ops.append(cur.strip())
    return ops
def regsize(o):
    o=o.lower()
    if o.startswith('xmm'):return 'x'
    if o in R8:return 1
    if o in R16:return 2
    if o in R32:return 4
    if o in R64:return 8
    return None
stats=collections.Counter();sites=[];log=[]
def process(fn):
    out=[];sec=None;lines=open(SRC+"/"+fn,encoding='utf8',errors='replace').read().split('\n')
    out.append('%include "bbinc.inc"')
    for ln,l in enumerate(lines,1):
        out.append(l)
        code=l.split(';')[0].rstrip()
        s=code.strip()
        m=re.match(r'section\s+(\S+)',s)
        if m:sec=m.group(1);continue
        if sec!='.text' or not s or s.startswith('%') or s.startswith('extern') or s.startswith('global'):continue
        s=re.sub(r'^[.\w$@]+:\s*','',s)
        if not s:continue
        mn,_,rest=s.partition(' ');mn=mn.lower();rest=rest.strip()
        if fn=='window.asm' and s=='' :continue
        if mn=='rep':
            assert rest.startswith('stosb'),rest
            out.pop();out.append('    BWREP');out.append(l)
            stats['rep']+=1;sites.append((fn,ln,'rep',s));continue
        ops=split_ops(rest)
        if not ops or '[' not in ops[0] or mn in('call','jmp','push'):
            if len(ops)>1 and '[' in ops[1] and mn in('xchg','cmpxchg','xadd'):raise Exception('xchg '+fn+str(ln))
            continue
        if mn in NOWRITE and mn not in WRITE:continue
        if mn not in WRITE:raise Exception('mnemonico desconhecido %s %s:%d'%(mn,fn,ln))
        mo=re.match(r'(?:(byte|word|dword|qword|xmmword|oword)\s+)?\[(.*)\]\s*$',ops[0],re.I)
        assert mo,(fn,ln,ops[0])
        inner=mo.group(2).strip();size=SZ.get((mo.group(1) or '').lower())
        if size is None:
            if len(ops)>1:
                r=regsize(ops[1]) if True else None
                if r=='x':
                    size={'movss':4,'movsd':8,'movq':8,'movd':4}.get(mn,16)
                else:size=r
            assert size,(fn,ln,s)
        if mn=='movss':size=4
        regs=set(x.lower() for x in REGW.findall(inner))
        if regs&{'rsp','rbp','esp','ebp'}:
            stats['stack']+=1;stats['stack:'+mn]+=1;sites.append((fn,ln,'stack',s));continue
        kind=1 if regs else 0
        assert not (regs&{'r13','r14'})
        stats['direct' if kind==0 else 'indirect']+=1
        stats[('direct' if kind==0 else 'indirect')+':'+mn+str(size)]+=1
        out.append('    BW %d, %d, %s'%(size,kind,inner));sites.append((fn,ln,'direct' if kind==0 else 'indirect',s))
    txt='\n'.join(out)
    if fn=='main.asm':
        txt=txt.replace('    call create_window','    extern bb_init\n    call bb_init\n    call create_window',1)
    if fn=='window.asm':
        assert '.main_loop:\n' in txt
        txt=txt.replace('.main_loop:\n','.main_loop:\n    extern bb_frame\n    BBFRAME\n',1)
    open(OUT+"/"+fn,"w",encoding='utf8').write(txt)
for fn in sorted(os.listdir(SRC)):
    if fn.endswith('.asm'):process(fn)
shutil.copytree(W+"/bs/includes",W+"/wj/includes",dirs_exist_ok=True)
json.dump(dict(stats=stats,sites=sites),open(W+"/static_sites.json","w"),indent=1)
for k,v in sorted(stats.items()):print(k,v)
