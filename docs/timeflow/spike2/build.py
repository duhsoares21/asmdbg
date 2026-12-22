import subprocess,os,sys,shutil
exec(open("C:/Users/edusc/AppData/Local/hermes/cache/scratch/fx-medicao2/_env.py").read().replace("fx-medicao","fx-medicao2"))
mode=sys.argv[1]
B=W+"/wj/build_m"+mode
os.makedirs(B+"/obj",exist_ok=True)
for f in os.listdir(W+"/bs/build"):
    if f.endswith(".dll"):shutil.copy(W+"/bs/build/"+f,B)
for f in ("libsysv_wrappers.a","libSDL3_gfx_static.a"):shutil.copy(W+"/bs/build/"+f,B)
for d in ("audio","fonts"):
    if not os.path.exists(B+"/../"+d):shutil.copytree(W+"/bs/"+d,B+"/../"+d)
objs=[]
order=["main","util","audio","window","main_menu","brick","HUD","input","paddle","powerup","score","ball","ball_animation","collision","materials","pause","render","game","game_result","state_machine","bb_rt"]
for n in order:
    o=B+"/obj/"+n+".o";objs.append(o)
    r=subprocess.run(["nasm","-f","win64","-g","-F","cv8","-I"+W+"/wj/includes/","-I"+W+"/wj/src/","-DWIN32","-DBB_MODE="+mode,"-o",o,W+"/wj/src/"+n+".asm"],cwd=B,capture_output=True,text=True)
    if r.returncode:print(n,r.stderr[:1500]);sys.exit(1)
L=W+"/bsc/libs/"
r=subprocess.run(["gcc","-g","-static-libgcc","-o",B+"/BrickSmash.exe"]+objs+["libsysv_wrappers.a",L+"libSDL3_ttf.dll.a",L+"libSDL3_mixer.dll.a","libSDL3_gfx_static.a",L+"libSDL3.dll.a","-lkernel32","-luser32","-lgdi32","-lwinspool","-lshell32","-lole32","-loleaut32","-luuid","-lcomdlg32","-ladvapi32"],cwd=B,capture_output=True,text=True)
print(r.returncode,r.stderr[:2000])
