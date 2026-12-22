#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <intrin.h>
extern void bench(unsigned long long);
int main(int argc,char**argv){
  unsigned long long it=2000000;
  bench(1000);
  LARGE_INTEGER f,a,b;QueryPerformanceFrequency(&f);
  double best=1e30;
  for(int r=0;r<7;r++){
    QueryPerformanceCounter(&a);unsigned long long t0=__rdtsc();bench(it);unsigned long long t1=__rdtsc();QueryPerformanceCounter(&b);
    double s=(double)(b.QuadPart-a.QuadPart)/f.QuadPart;
    double ns=s*1e9/(it*362.0);if(ns<best)best=ns;
  }
  printf("ns_por_BB_melhor_de_7 %.3f\n",best);
  return 0;}
