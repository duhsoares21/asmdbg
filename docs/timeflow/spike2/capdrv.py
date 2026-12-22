import sys,time,subprocess,json,os
sys.path.insert(0,"C:/Users/edusc/AppData/Local/hermes/cache/scratch/fx-medicao2")
import h
W=h.W
def run(method,scene="game",uncap=False,secs=6.0,K=60,tag=None,rate=0,build='m1'):
    g=h.G(W+"/wj/build_%s/BrickSmash.exe"%build)
    try:
        if scene=="game":g.enter_game()
        if uncap:g.w32('target_framerate',10_000_000)
        time.sleep(0.8)
        base=h.fps_poll(g,2.0) if method=="none" else None
        if method=="none":return dict(method="none",scene=scene,uncap=uncap,fps_game=base)
        pre=W+"/cap/%s_%s_%s%s"%(method,scene,"u" if uncap else "c","_r%d"%rate if rate else "")
        p=subprocess.Popen([W+"/cap/cap.exe",str(g.hw),method,str(secs),str(g.pid),"%x"%g.a('bb_frames'),pre,str(K),str(rate)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        time.sleep(1.0)
        fps=h.fps_poll(g,secs-2.0)
        out=p.communicate(timeout=120)[0]
        return dict(method=method,scene=scene,uncap=uncap,rate=rate,fps_game_during=fps,out=out.strip().splitlines(),state=g.r32('current_state'))
    finally:g.kill()
if __name__=="__main__":
    scene=sys.argv[1];uncap=sys.argv[2]=="u";rate=int(sys.argv[3])
    for m in sys.argv[4:]:
        r=run(m,scene,uncap,rate=rate);print(json.dumps(r),flush=True)
        open(W+"/results_cap.jsonl","a").write(json.dumps(r)+"\n")
