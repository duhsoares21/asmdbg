
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <d3d11.h>
#include <dxgi1_2.h>
// cap <hwnd> <metodo: pw|pwfull|bitblt|dxgi> <segundos> <pid> <addr_hex_contador> <prefixo_saida> <K_frames_dump>
static LARGE_INTEGER fq;
static double now(){LARGE_INTEGER t;QueryPerformanceCounter(&t);return (double)t.QuadPart*1000.0/fq.QuadPart;}
static HANDLE hp;static uint64_t caddr;
static uint64_t rdc(){uint64_t v=0;if(caddr)ReadProcessMemory(hp,(void*)caddr,&v,8,NULL);return v;}
static HWND hw;static int W,H;static HDC wdc,mdc;static HBITMAP bmp;static uint8_t*pix;
static ID3D11Device*dev;static ID3D11DeviceContext*ctx;static IDXGIOutputDuplication*dup;static ID3D11Texture2D*stg;static int cx0,cy0,sw,sh;
static int init_gdi(){
  RECT r;GetClientRect(hw,&r);W=r.right;H=r.bottom;wdc=GetDC(hw);mdc=CreateCompatibleDC(wdc);
  BITMAPINFO bi={0};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=W;bi.bmiHeader.biHeight=-H;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
  bmp=CreateDIBSection(wdc,&bi,DIB_RGB_COLORS,(void**)&pix,NULL,0);SelectObject(mdc,bmp);return 1;}
static int init_dxgi(){
  RECT r;GetClientRect(hw,&r);W=r.right;H=r.bottom;POINT p={0,0};ClientToScreen(hw,&p);cx0=p.x;cy0=p.y;
  D3D_FEATURE_LEVEL fl;HRESULT hr=D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,0,NULL,0,D3D11_SDK_VERSION,&dev,&fl,&ctx);if(FAILED(hr)){printf("D3D11CreateDevice hr=%08lx\n",hr);return 0;}
  IDXGIDevice*dd;IDXGIAdapter*ad;IDXGIOutput*out;IDXGIOutput1*o1;
  hr=ID3D11Device_QueryInterface(dev,&IID_IDXGIDevice,(void**)&dd);hr=IDXGIDevice_GetAdapter(dd,&ad);
  // procura a saida que contem a janela
  HMONITOR hm=MonitorFromWindow(hw,MONITOR_DEFAULTTONEAREST);IDXGIOutput*sel=NULL;
  for(UINT i=0;IDXGIAdapter_EnumOutputs(ad,i,&out)==S_OK;i++){DXGI_OUTPUT_DESC d;IDXGIOutput_GetDesc(out,&d);if(d.Monitor==hm){sel=out;MONITORINFO mi={sizeof mi};GetMonitorInfo(hm,&mi);cx0-=mi.rcMonitor.left;cy0-=mi.rcMonitor.top;break;}}
  if(!sel){printf("sem saida\n");return 0;}
  hr=IDXGIOutput_QueryInterface(sel,&IID_IDXGIOutput1,(void**)&o1);if(FAILED(hr)){printf("QI Output1 %08lx\n",hr);return 0;}
  hr=IDXGIOutput1_DuplicateOutput(o1,(IUnknown*)dev,&dup);if(FAILED(hr)){printf("DuplicateOutput hr=%08lx\n",hr);return 0;}
  DXGI_OUTDUPL_DESC dd2;IDXGIOutputDuplication_GetDesc(dup,&dd2);
  D3D11_TEXTURE2D_DESC td={0};td.Width=dd2.ModeDesc.Width;td.Height=dd2.ModeDesc.Height;td.MipLevels=1;td.ArraySize=1;td.Format=dd2.ModeDesc.Format;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
  hr=ID3D11Device_CreateTexture2D(dev,&td,NULL,&stg);if(FAILED(hr)){printf("staging %08lx\n",hr);return 0;}
  pix=malloc((size_t)W*H*4);printf("dxgi desktop %ux%u fmt %d, janela em (%d,%d)\n",td.Width,td.Height,td.Format,cx0,cy0);return 1;}
// retorna 1 ok (pixels em pix), 0 falha, 2 sem novo frame (timeout)
static int grab(int m,int timeout){
  if(m==0)return PrintWindow(hw,mdc,PW_CLIENTONLY|2)?1:0;
  if(m==1)return PrintWindow(hw,mdc,PW_CLIENTONLY)?1:0;
  if(m==2)return BitBlt(mdc,0,0,W,H,wdc,0,0,SRCCOPY|CAPTUREBLT)?1:0;
  DXGI_OUTDUPL_FRAME_INFO fi;IDXGIResource*res=NULL;HRESULT hr=IDXGIOutputDuplication_AcquireNextFrame(dup,timeout,&fi,&res);
  if(hr==DXGI_ERROR_WAIT_TIMEOUT)return 2;if(FAILED(hr)){printf("Acquire %08lx\n",hr);return 0;}
  ID3D11Texture2D*tx;IDXGIResource_QueryInterface(res,&IID_ID3D11Texture2D,(void**)&tx);
  ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)stg,(ID3D11Resource*)tx);
  D3D11_MAPPED_SUBRESOURCE mp;hr=ID3D11DeviceContext_Map(ctx,(ID3D11Resource*)stg,0,D3D11_MAP_READ,0,&mp);
  if(SUCCEEDED(hr)){for(int y=0;y<H;y++)memcpy(pix+(size_t)y*W*4,(uint8_t*)mp.pData+(size_t)(y+cy0)*mp.RowPitch+(size_t)cx0*4,(size_t)W*4);ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource*)stg,0);}
  ID3D11Texture2D_Release(tx);IDXGIResource_Release(res);IDXGIOutputDuplication_ReleaseFrame(dup);return SUCCEEDED(hr)?1:0;}
int main(int c,char**v){
  SetProcessDPIAware();QueryPerformanceFrequency(&fq);
  hw=(HWND)(uintptr_t)strtoull(v[1],0,10);const char*mt=v[2];double secs=atof(v[3]);
  hp=OpenProcess(PROCESS_VM_READ,FALSE,atoi(v[4]));caddr=strtoull(v[5],0,16);const char*pre=v[6];int K=atoi(v[7]);double rate=c>8?atof(v[8]):0;
  int m=!strcmp(mt,"pwfull")?0:!strcmp(mt,"pw")?1:!strcmp(mt,"bitblt")?2:3;
  if(m<3)init_gdi();else if(!init_dxgi()){printf("RESULT method=%s init_fail\n",mt);return 2;}
  printf("janela cliente %dx%d\n",W,H);
  int n=0,fails=0,tmo=0;double t0=now(),tend=t0+secs*1000,sum=0,mx=0,mn=1e9;
  double*lat=malloc(sizeof(double)*400000);uint64_t*fb=malloc(8*400000),*fa=malloc(8*400000);double*tt=malloc(sizeof(double)*400000);
  while(now()<tend&&n<400000){
    if(rate>0){double slot=t0+n*1000.0/rate;while(now()<slot){Sleep(0);}}
    uint64_t f0=rdc();double a=now();int ok=grab(m,200);double b=now();uint64_t f1=rdc();
    if(ok==2){tmo++;continue;}if(!ok){fails++;if(fails>50)break;continue;}
    lat[n]=b-a;fb[n]=f0;fa[n]=f1;tt[n]=b;sum+=b-a;if(b-a>mx)mx=b-a;if(b-a<mn)mn=b-a;n++;}
  double el=now()-t0;
  // ordena p/ mediana
  double*s=malloc(sizeof(double)*(n+1));memcpy(s,lat,sizeof(double)*n);
  for(int i=1;i<n;i++){double x=s[i];int j=i-1;while(j>=0&&s[j]>x){s[j+1]=s[j];j--;}s[j+1]=x;if(i>20000)break;}
  printf("RESULT method=%s n=%d secs=%.2f ms_mean=%.3f ms_median=%.3f ms_min=%.3f ms_max=%.3f cap_per_s=%.1f fails=%d timeouts=%d\n",mt,n,el/1000,n?sum/n:0,n?s[n/2]:0,n?mn:0,mx,n*1000.0/el,fails,tmo);
  // CSV de sincronizacao
  char fn[512];sprintf(fn,"%s_sync.csv",pre);FILE*f=fopen(fn,"w");fprintf(f,"t_ms,lat_ms,f_before,f_after\n");for(int i=0;i<n&&i<5000;i++)fprintf(f,"%.3f,%.3f,%llu,%llu\n",tt[i]-t0,lat[i],(unsigned long long)fb[i],(unsigned long long)fa[i]);fclose(f);
  // dump de K frames consecutivos (fora da medicao)
  if(K>0){sprintf(fn,"%s_frames.raw",pre);f=fopen(fn,"wb");FILE*g=NULL;char fn2[512];sprintf(fn2,"%s_frames.txt",pre);g=fopen(fn2,"w");
    for(int i=0;i<K;i++){uint64_t f0=rdc();int ok=grab(m,500);uint64_t f1=rdc();if(ok==1){fwrite(pix,4,(size_t)W*H,f);fprintf(g,"%d %llu %llu\n",i,(unsigned long long)f0,(unsigned long long)f1);}else i--;if(m<3)Sleep(0);}
    fclose(f);fclose(g);}
  printf("DIM %d %d\n",W,H);return 0;}
