
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
typedef uint64_t (*Fn)(uint64_t, uint64_t);
extern uint64_t bench_b0(uint64_t,uint64_t),bench_b1(uint64_t,uint64_t),bench_b2(uint64_t,uint64_t),bench_b3(uint64_t,uint64_t),bench_b4(uint64_t,uint64_t),bench_b5(uint64_t,uint64_t);
extern uint64_t bench_w0(uint64_t,uint64_t),bench_w1(uint64_t,uint64_t),bench_w2(uint64_t,uint64_t),bench_w3(uint64_t,uint64_t),bench_w4(uint64_t,uint64_t),bench_w5(uint64_t,uint64_t);
extern uint64_t tf_ptr;
static uint8_t *ring, *guard; static size_t ring_size; static volatile long wraps;
static LONG CALLBACK veh(EXCEPTION_POINTERS *e){
  if(e->ExceptionRecord->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  uint8_t *f=(uint8_t*)e->ExceptionRecord->ExceptionInformation[1];
  if(f<guard||f>=guard+4096) return EXCEPTION_CONTINUE_SEARCH;
  DWORD64 *regs=&e->ContextRecord->Rax; /* Rax..R15 contiguous */
  for(int r=0;r<16;r++){ uint8_t *v=(uint8_t*)regs[r];
    if(v>=guard-16 && v<=guard){ size_t n=guard-v; memmove(ring,v,n); regs[r]=(DWORD64)ring; wraps++; return EXCEPTION_CONTINUE_EXECUTION; } }
  return EXCEPTION_CONTINUE_SEARCH;
}
static void set_ptr(uint8_t *p){ tf_ptr=(uint64_t)p; TlsSetValue(61,p); }
int main(int argc,char**argv){
  SetThreadAffinityMask(GetCurrentThread(),4); SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);
  DWORD got[64]; int n=0, ok61=0;
  for(;;){ DWORD i=TlsAlloc(); if(i==TLS_OUT_OF_INDEXES) break; got[n++]=i; if(i>=63) break; }
  for(int i=0;i<n;i++){ if(got[i]>=61&&got[i]<=63) ok61++; else TlsFree(got[i]); }
  if(ok61!=3){ printf("tls slots 61-63 nao obtidos\n"); return 1; }
  ring_size=(argc>1?atoi(argv[1]):64)<<20;
  HANDLE m=CreateFileMappingA(INVALID_HANDLE_VALUE,0,PAGE_READWRITE,0,(DWORD)(ring_size+4096),0);
  ring=MapViewOfFile(m,FILE_MAP_ALL_ACCESS,0,0,ring_size+4096); guard=ring+ring_size; DWORD old;
  if(!VirtualProtect(guard,4096,PAGE_NOACCESS,&old)){ printf("VirtualProtect falhou %lu\n",GetLastError()); return 1; }
  AddVectoredExceptionHandler(1,veh);
  Fn fs[12]={bench_b0,bench_b1,bench_b2,bench_b3,bench_b4,bench_b5,bench_w0,bench_w1,bench_w2,bench_w3,bench_w4,bench_w5};
  const char*nm[12]={"b0 base","b1 r13 reservado","b2 globais","b3 TLS (TEB)","b4 push+ptr global","b5 push+ptr TLS","w0 base","w1 r13/r14 reservados","w2 globais","w3 TLS (TEB)","w4 push+ptr global","w5 push+ptr TLS"};
  LARGE_INTEGER fq; QueryPerformanceFrequency(&fq); uint64_t it=300000;
  /* checagem: o ponteiro TLS e o ring */
  for(int k=0;k<12;k++){ double best=1e30; long w0=wraps;
    for(int rep=0;rep<9;rep++){ set_ptr(ring); LARGE_INTEGER a,b; QueryPerformanceCounter(&a);
      uint64_t r13=fs[k](it,(uint64_t)ring); QueryPerformanceCounter(&b); (void)r13;
      double ns=(double)(b.QuadPart-a.QuadPart)*1e9/fq.QuadPart/(it*256.0); if(ns<best) best=ns; }
    printf("%-24s %.3f ns/op  wraps=%ld\n",nm[k],best,wraps-w0); }
  /* verificacao do conteudo: b3 com ring pequeno */
  set_ptr(ring); bench_b3(1,0); uint32_t *q=(uint32_t*)ring; int bad=0; for(int i=0;i<256;i++) if(q[i]!=(uint32_t)i+1) bad++;
  uint8_t *p=TlsGetValue(61); printf("check b3: bad=%d avanco=%lld\n",bad,(long long)(p-ring));
  set_ptr(ring); bench_w3(1,0); int badw=0; for(int i=0;i<256;i++){ uint64_t *r=(uint64_t*)(ring+16*i); if((r[0]&((1ull<<56)-1))!=(uint64_t)0||1){} }
  return 0; }
