// Spike FX1: depurador nativo minimo (Windows Debug API) para medir custo de gravar o fluxo.
// uso: dbg <exe> <cwd> <modo> <blocks.txt> <segundos> <mainloop_hex> <state_hex> <data_hex>
// modos: loop  = 1 bp (inicio do laco) so contagem de frames
//        bb    = int3 em todo bloco; restaura/TF/rearma   (Tecnica B)
//        bb2   = idem + ReadProcessMemory 64 bytes por passagem (B2)
//        cov   = int3 em todo bloco removido no 1o hit (B3); mainloop persistente p/ contar frames
//        ss    = trap flag em cada instrucao (referencia pior caso); conta passos e frames
// imprime 1 linha por segundo: t hits frames state
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define MAXB 4096
static uint64_t blk[MAXB]; static unsigned char orig[MAXB]; static int nb;
static uint64_t hitc[MAXB];
static LARGE_INTEGER qf;
static double now(void){LARGE_INTEGER t;QueryPerformanceCounter(&t);return (double)t.QuadPart/qf.QuadPart;}

#define RING (1<<20)
static uint64_t ring[RING]; static unsigned char ring64[RING][64]; // buffer "gravacao"
static uint64_t ridx;static int noflush;
#define FIC(h,a,n) do{if(!noflush)FlushInstructionCache(h,a,n);}while(0)

int main(int argc,char**argv){
  if(argc<9){fprintf(stderr,"args\n");return 2;}
  const char*exe=argv[1],*cwd=argv[2],*mode=argv[3];double secs=atof(argv[5]);
  uint64_t loopA=strtoull(argv[6],0,16),stateA=strtoull(argv[7],0,16),dataA=strtoull(argv[8],0,16);
  QueryPerformanceFrequency(&qf);noflush=getenv("NOFLUSH")!=NULL;
  FILE*f=fopen(argv[4],"r");char l[64];
  while(f&&fgets(l,64,f)&&nb<MAXB){blk[nb++]=strtoull(l,0,16);}
  if(f)fclose(f);
  int m_loop=!strcmp(mode,"loop"),m_bb=!strcmp(mode,"bb"),m_bb2=!strcmp(mode,"bb2"),m_cov=!strcmp(mode,"cov"),m_ss=!strcmp(mode,"ss"),m_ss2=!strcmp(mode,"ss2");
  STARTUPINFOA si={sizeof si};PROCESS_INFORMATION pi;
  char cmd[1024];snprintf(cmd,sizeof cmd,"\"%s\"",exe);
  if(!CreateProcessA(NULL,cmd,NULL,NULL,FALSE,DEBUG_ONLY_THIS_PROCESS,NULL,cwd,&si,&pi)){fprintf(stderr,"CreateProcess %lu\n",GetLastError());return 1;}
  printf("pid %lu\n",pi.dwProcessId);fflush(stdout);
  uint64_t base=0,delta=0;HANDLE hp=pi.hProcess;
  HANDLE thr[64];DWORD tid[64];int nt=0;
  int armed=0;int stepping_from=-1; // indice do bp a rearmar apos single-step
  uint64_t rearmAddr=0;int rearmIdx=-1;
  uint64_t hits=0,frames=0;double t0=now(),tlast=t0;uint64_t lastHits=0,lastFrames=0;
  int ended=0;
  // por frame
  uint64_t cur_frame_hits=0;static uint32_t fh[1<<20];uint64_t nfh=0;
  unsigned char cc=0xCC;
  DEBUG_EVENT ev;
  int loopIdx=-1;
  while(!ended){
    if(!WaitForDebugEvent(&ev,200)){ // timeout so we can check time
      if(now()-t0>secs)break;continue;}
    DWORD cont=DBG_CONTINUE;
    switch(ev.dwDebugEventCode){
    case CREATE_PROCESS_DEBUG_EVENT:
      base=(uint64_t)ev.u.CreateProcessInfo.lpBaseOfImage;delta=base-0x140000000ULL;
      thr[nt]=ev.u.CreateProcessInfo.hThread;tid[nt]=ev.dwThreadId;nt++;
      {// arma
        DWORD op;VirtualProtectEx(hp,(void*)(0x140001000ULL+delta),0x10110,PAGE_EXECUTE_READWRITE,&op);
        for(int i=0;i<nb;i++){
          int want = m_bb||m_bb2||m_cov || ((m_loop||m_ss2)&&blk[i]==loopA);
          if(blk[i]==loopA)loopIdx=i;
          if(!want)continue; // orig still needed only for armed
          ReadProcessMemory(hp,(void*)(blk[i]+delta),&orig[i],1,NULL);
          WriteProcessMemory(hp,(void*)(blk[i]+delta),&cc,1,NULL);
        }
        FlushInstructionCache(hp,NULL,0);armed=1;
      }
      CloseHandle(ev.u.CreateProcessInfo.hFile);
      t0=now();tlast=t0;
      if(m_ss){ // TF na thread principal desde o inicio
        CONTEXT c;c.ContextFlags=CONTEXT_CONTROL;GetThreadContext(thr[0],&c);c.EFlags|=0x100;SetThreadContext(thr[0],&c);
      }
      break;
    case CREATE_THREAD_DEBUG_EVENT:
      if(nt<64){thr[nt]=ev.u.CreateThread.hThread;tid[nt]=ev.dwThreadId;nt++;}break;
    case EXIT_THREAD_DEBUG_EVENT: break;
    case LOAD_DLL_DEBUG_EVENT: if(ev.u.LoadDll.hFile)CloseHandle(ev.u.LoadDll.hFile);break;
    case EXIT_PROCESS_DEBUG_EVENT: ended=1;break;
    case EXCEPTION_DEBUG_EVENT:{
      DWORD code=ev.u.Exception.ExceptionRecord.ExceptionCode;
      uint64_t xa=(uint64_t)ev.u.Exception.ExceptionRecord.ExceptionAddress;
      HANDLE ht=NULL;for(int i=0;i<nt;i++)if(tid[i]==ev.dwThreadId)ht=thr[i];
      if(!ht)ht=OpenThread(THREAD_ALL_ACCESS,FALSE,ev.dwThreadId);
      if(code==EXCEPTION_BREAKPOINT && armed && xa>=0x140001000ULL+delta && xa<0x140012000ULL+delta){
        uint64_t a=xa-delta;int idx=-1;
        // busca binaria seria melhor; linear simples: tabela hash via bsearch nao necessaria p/ spike (nb~620) -> uso indice por bsearch
        int lo=0,hi=nb-1;while(lo<=hi){int mid=(lo+hi)/2;if(blk[mid]==a){idx=mid;break;}if(blk[mid]<a)lo=mid+1;else hi=mid-1;}
        if(idx<0){cont=DBG_EXCEPTION_NOT_HANDLED;break;}
        hits++;hitc[idx]++;
        if(a==loopA){frames++;if(nfh<(1<<20))fh[nfh++]=(uint32_t)cur_frame_hits;cur_frame_hits=0;}
        cur_frame_hits++;
        CONTEXT c;c.ContextFlags=CONTEXT_CONTROL;GetThreadContext(ht,&c);
        c.Rip=xa;
        if(m_bb||m_bb2){
          ring[ridx&(RING-1)]=a;
          if(m_bb2){ReadProcessMemory(hp,(void*)(dataA+delta),ring64[ridx&(RING-1)],64,NULL);}
          ridx++;
        }
        if(m_cov && a!=loopA){
          WriteProcessMemory(hp,(void*)xa,&orig[idx],1,NULL);FIC(hp,NULL,0);
          SetThreadContext(ht,&c); // so RIP-1, sem TF
        } else {
          WriteProcessMemory(hp,(void*)xa,&orig[idx],1,NULL);FIC(hp,(void*)xa,1);
          c.EFlags|=0x100;SetThreadContext(ht,&c);
          rearmAddr=xa;rearmIdx=idx;
        }
      } else if(code==EXCEPTION_SINGLE_STEP){
        if(rearmIdx>=0){
          WriteProcessMemory(hp,(void*)rearmAddr,&cc,1,NULL);FIC(hp,(void*)rearmAddr,1);
          rearmIdx=-1;
        }
        if(m_ss2&&frames>0){CONTEXT c;c.ContextFlags=CONTEXT_CONTROL;GetThreadContext(ht,&c);c.EFlags|=0x100;SetThreadContext(ht,&c);ridx++;}
        if(m_ss){
          CONTEXT c;c.ContextFlags=CONTEXT_CONTROL;GetThreadContext(ht,&c);
          hits++;
          if(c.Rip==loopA+delta){frames++;if(nfh<(1<<20))fh[nfh++]=(uint32_t)cur_frame_hits;cur_frame_hits=0;}
          cur_frame_hits++;
          c.EFlags|=0x100;SetThreadContext(ht,&c);
        }
      } else if(code==EXCEPTION_BREAKPOINT){ /* bp inicial do loader */ }
      else cont=DBG_EXCEPTION_NOT_HANDLED;
      if(ht && ht!=thr[0]){int known=0;for(int i=0;i<nt;i++)if(thr[i]==ht)known=1;if(!known)CloseHandle(ht);}
      break;}
    case OUTPUT_DEBUG_STRING_EVENT: case RIP_EVENT: case UNLOAD_DLL_DEBUG_EVENT: break;
    }
    ContinueDebugEvent(ev.dwProcessId,ev.dwThreadId,cont);
    double t=now();
    if(t-tlast>=1.0){
      DWORD st=0;ReadProcessMemory(hp,(void*)(stateA+delta),&st,4,NULL);
      printf("t %.2f hits %llu frames %llu state %lu dh %llu df %llu\n",t-t0,(unsigned long long)hits,(unsigned long long)frames,st,(unsigned long long)(hits-lastHits),(unsigned long long)(frames-lastFrames));fflush(stdout);
      tlast=t;lastHits=hits;lastFrames=frames;
    }
    if(t-t0>secs)break;
  }
  double tend=now();
  // estatisticas por frame
  uint64_t mn=~0ULL,mx=0,sum=0;uint64_t n=0;
  for(uint64_t i=1;i<nfh;i++){n++;sum+=fh[i];if(fh[i]<mn)mn=fh[i];if(fh[i]>mx)mx=fh[i];}
  int distinct=0;for(int i=0;i<nb;i++)if(hitc[i])distinct++;
  printf("FINAL secs %.3f hits %llu frames %llu distinct_blocks %d perframe_n %llu min %llu max %llu mean %.1f ring %llu\n",tend-t0,(unsigned long long)hits,(unsigned long long)frames,distinct,(unsigned long long)n,(unsigned long long)(n?mn:0),(unsigned long long)mx,n?(double)sum/n:0.0,(unsigned long long)ridx);
  if(getenv("DBG_FRAMES")){for(uint64_t i=1;i<nfh&&i<40;i++)printf("fh %u\n",fh[i]);}
  fflush(stdout);
  TerminateProcess(hp,0);
  return 0;
}
