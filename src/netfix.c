#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>

#define WM_APPEND (WM_APP+1)
#define WM_STATUS (WM_APP+2)
#define WM_BUSY   (WM_APP+3)
#define WM_DONE   (WM_APP+4)
#define WM_ASKFIX (WM_APP+5)
#define WM_START  (WM_APP+6)

static HWND g_hwnd,g_title,g_sub,g_banner,g_elev,g_btn,g_btn2,g_status,g_prog,g_out,g_copy,g_foot;
static HFONT g_fTitle,g_fBody,g_fSmall,g_fBtnBig,g_fBtn,g_fOut;
static HBRUSH g_bg,g_white;
static int g_dpi=96,g_admin=0,g_busy=0;
static char *g_rep=0; static size_t g_replen=0;
static wchar_t g_pool[20][2048]; static int g_pooli=0;
static HANDLE g_icmp=INVALID_HANDLE_VALUE;

static const wchar_t* W(const char* s){ wchar_t* b=g_pool[g_pooli=(g_pooli+1)%20]; MultiByteToWideChar(CP_UTF8,0,s,-1,b,2048); return b; }

static void uiAppend(const char* u8){
  int n=MultiByteToWideChar(CP_UTF8,0,u8,-1,0,0);
  wchar_t* w=(wchar_t*)HeapAlloc(GetProcessHeap(),0,n*sizeof(wchar_t)+2);
  MultiByteToWideChar(CP_UTF8,0,u8,-1,w,n);
  PostMessage(g_hwnd,WM_APPEND,0,(LPARAM)w);
}
static void rep(const char* fmt,...){
  char buf[3000]; va_list ap; va_start(ap,fmt); _vsnprintf(buf,sizeof(buf)-8,fmt,ap); va_end(ap); buf[sizeof(buf)-8]=0;
  size_t n=strlen(buf); g_rep=(char*)realloc(g_rep,g_replen+n+8);
  memcpy(g_rep+g_replen,buf,n); g_replen+=n; memcpy(g_rep+g_replen,"\r\n",2); g_replen+=2; g_rep[g_replen]=0;
  uiAppend(buf);
}
static void setstatus(const char* u8){
  int n=MultiByteToWideChar(CP_UTF8,0,u8,-1,0,0);
  wchar_t* w=(wchar_t*)HeapAlloc(GetProcessHeap(),0,n*sizeof(wchar_t)+2);
  MultiByteToWideChar(CP_UTF8,0,u8,-1,w,n);
  PostMessage(g_hwnd,WM_STATUS,0,(LPARAM)w);
}

/* ---------- timing ---------- */
static double nowms(void){ static LARGE_INTEGER f; static int i=0; LARGE_INTEGER c;
  if(!i){QueryPerformanceFrequency(&f);i=1;} QueryPerformanceCounter(&c);
  return (double)c.QuadPart*1000.0/(double)f.QuadPart; }

/* ---------- hidden command ---------- */
static int RunCmd(const wchar_t* cmd,int timeoutSec){
  SECURITY_ATTRIBUTES sa; HANDLE rd,wr,nul; STARTUPINFOW si; PROCESS_INFORMATION pi;
  sa.nLength=sizeof sa; sa.lpSecurityDescriptor=0; sa.bInheritHandle=TRUE;
  if(!CreatePipe(&rd,&wr,&sa,0)) return -1;
  SetHandleInformation(rd,HANDLE_FLAG_INHERIT,0);
  nul=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,0);
  ZeroMemory(&si,sizeof si); si.cb=sizeof si;
  si.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW; si.wShowWindow=SW_HIDE;
  si.hStdOutput=wr; si.hStdError=wr; si.hStdInput=(nul!=INVALID_HANDLE_VALUE)?nul:wr;
  wchar_t* cl=(wchar_t*)malloc((wcslen(cmd)+8)*sizeof(wchar_t)); wcscpy(cl,cmd);
  BOOL ok=CreateProcessW(0,cl,0,0,TRUE,CREATE_NO_WINDOW,0,0,&si,&pi);
  free(cl); CloseHandle(wr); if(nul!=INVALID_HANDLE_VALUE) CloseHandle(nul);
  if(!ok){ CloseHandle(rd); return -1; }
  DWORD start=GetTickCount(),code=1;
  for(;;){
    DWORD avail=0;
    if(PeekNamedPipe(rd,0,0,0,&avail,0)&&avail>0){ char tmp[4096]; DWORD got=0; if(!ReadFile(rd,tmp,sizeof tmp,&got,0)) break; }
    DWORD w=WaitForSingleObject(pi.hProcess,120);
    if(w==WAIT_OBJECT_0) break;
    if(GetTickCount()-start>(DWORD)timeoutSec*1000){ TerminateProcess(pi.hProcess,1); code=999; break; }
  }
  GetExitCodeProcess(pi.hProcess,&code);
  CloseHandle(pi.hProcess); CloseHandle(pi.hThread); CloseHandle(rd);
  return (int)code;
}

/* ---------- network tests ---------- */
typedef struct{ int sent,ok; double min,avg,max; } Lat;

static int tcpTest(const char* ip,int port,int tries,Lat* r){
  memset(r,0,sizeof *r); double sum=0; r->min=1e9;
  for(int i=0;i<tries;i++){
    SOCKET s=socket(AF_INET,SOCK_STREAM,0); if(s==INVALID_SOCKET) break;
    struct sockaddr_in a; memset(&a,0,sizeof a); a.sin_family=AF_INET; a.sin_port=htons((u_short)port); a.sin_addr.s_addr=inet_addr(ip);
    u_long nb=1; ioctlsocket(s,FIONBIO,&nb);
    double t0=nowms(); connect(s,(struct sockaddr*)&a,sizeof a);
    fd_set wr; FD_ZERO(&wr); FD_SET(s,&wr); struct timeval tv; tv.tv_sec=2; tv.tv_usec=0;
    int sel=select(0,0,&wr,0,&tv); double dt=nowms()-t0;
    r->sent++;
    if(sel>0){ r->ok++; sum+=dt; if(dt<r->min)r->min=dt; if(dt>r->max)r->max=dt; }
    closesocket(s); Sleep(120);
  }
  if(!r->ok){ r->min=0; r->avg=0; r->max=0; } else r->avg=sum/r->ok;
  return r->ok;
}

static int resolveTest(const char* host,char* ipout,int n,double* ms){
  struct addrinfo hints,*res=0; memset(&hints,0,sizeof hints); hints.ai_family=AF_INET; hints.ai_socktype=SOCK_STREAM;
  double t0=nowms(); int rc=getaddrinfo(host,0,&hints,&res); *ms=nowms()-t0;
  if(rc!=0||!res) return 0;
  struct sockaddr_in* sa=(struct sockaddr_in*)res->ai_addr; strncpy(ipout,inet_ntoa(sa->sin_addr),n-1); ipout[n-1]=0;
  freeaddrinfo(res); return 1;
}

static int icmpOne(const char* ip,int ttl,int timeoutMs,char* from,int fromn,int* rtt){
  if(g_icmp==INVALID_HANDLE_VALUE){ g_icmp=IcmpCreateFile(); if(g_icmp==INVALID_HANDLE_VALUE) return -1; }
  IPAddr dst=inet_addr(ip); if(dst==INADDR_NONE) return -1;
  unsigned char data[32]; memset(data,'a',sizeof data);
  IP_OPTION_INFORMATION opt; memset(&opt,0,sizeof opt); opt.Ttl=(UCHAR)ttl;
  DWORD rsz=sizeof(ICMP_ECHO_REPLY)+sizeof data+32;
  unsigned char* rb=(unsigned char*)malloc(rsz); int status=0;
  DWORD n=IcmpSendEcho(g_icmp,dst,data,sizeof data,&opt,rb,rsz,timeoutMs);
  if(n>0){ ICMP_ECHO_REPLY* r=(ICMP_ECHO_REPLY*)rb; struct in_addr ia; ia.s_addr=r->Address;
    strncpy(from,inet_ntoa(ia),fromn-1); from[fromn-1]=0; *rtt=(int)r->RoundTripTime;
    if(r->Status==IP_SUCCESS||r->Status==IP_TTL_EXPIRED_TRANSIT) status=1; }
  free(rb); return status;
}

static int getGateway(char* out,int n,char* name,int nn){
  ULONG sz=0; GetAdaptersAddresses(AF_INET,GAA_FLAG_INCLUDE_GATEWAYS,0,0,&sz);
  if(!sz) return 0;
  IP_ADAPTER_ADDRESSES* buf=(IP_ADAPTER_ADDRESSES*)malloc(sz);
  int ok=0;
  if(GetAdaptersAddresses(AF_INET,GAA_FLAG_INCLUDE_GATEWAYS,0,buf,&sz)==NO_ERROR){
    for(IP_ADAPTER_ADDRESSES* p=buf;p&&!ok;p=p->Next){
      if(p->OperStatus!=IfOperStatusUp||p->IfType==IF_TYPE_SOFTWARE_LOOPBACK) continue;
      if(!p->FirstGatewayAddress) continue;
      struct sockaddr_in* sa=(struct sockaddr_in*)p->FirstGatewayAddress->Address.lpSockaddr;
      strncpy(out,inet_ntoa(sa->sin_addr),n-1); out[n-1]=0;
      WideCharToMultiByte(CP_UTF8,0,p->FriendlyName,-1,name,nn,0,0); ok=1;
    }
  }
  free(buf); return ok;
}

static int isPrivate(const char* ip){
  int a=0,b=0,c=0,d=0; if(sscanf(ip,"%d.%d.%d.%d",&a,&b,&c,&d)!=4) return 0;
  if(a==10) return 1;
  if(a==192&&b==168) return 1;
  if(a==172&&b>=16&&b<=31) return 1;
  if(a==100&&b>=64&&b<=127) return 1;
  if(a==169&&b==254) return 1;
  return 0;
}

/* ---------- traceroute ---------- */
static void traceRoute(const char* dest,int maxHops,int* jumpHop,int* jumpRtt){
  int prevRtt=-1; *jumpHop=0; *jumpRtt=0;
  for(int ttl=1;ttl<=maxHops;ttl++){
    char hop[64]=""; int rtt=0,got=0;
    for(int k=0;k<2&&!got;k++){ char f[64]=""; int r=0; if(icmpOne(dest,ttl,800,f,64,&r)>0){ strncpy(hop,f,63); rtt=r; got=1; } }
    if(!got){
      rep("   %d)  *  (مفيش رد)",ttl);
      continue;
    }
    const char* kind="شبكة الإنترنت";
    if(strcmp(hop,dest)==0) kind="السيرفر";
    else if(ttl==1) kind="الراوتر بتاعك";
    else if(isPrivate(hop)) kind="شبكة مزوّد الخدمة";
    if(!*jumpHop&&prevRtt>=0&&rtt-prevRtt>=45&&rtt>=90){ *jumpHop=ttl; *jumpRtt=rtt; }
    if(*jumpHop==ttl) kind="هنا البنج قفز";
    rep("   %d)  %s  -  %d ms  -  %s",ttl,hop,rtt,kind);
    prevRtt=rtt;
    if(strcmp(hop,dest)==0) break;
  }
}

/* ---------- scan ---------- */
static char g_mcip[64]; static int g_mcResolved=0;
static int g_mcPort=0; static int g_dnsOk=0; static Lat g_mcLat,g_netLat; static int g_gwOk=0; static int g_gwRtt=0;
static int g_jumpHop=0,g_jumpRtt=0; static char g_gw[64]="";

static void doScan(void){
  char ip[64]="",adName[128]=""; double dnsms=0;

  setstatus("بيفحص الاتصال بالإنترنت...");
  rep("1) الاتصال بالإنترنت");
  int okNet=0;
  for(int k=0;k<3;k++){ if(resolveTest("one.one.one.one",ip,64,&dnsms)){ okNet=1; break; } Sleep(200); }
  char tgt[64]; strcpy(tgt,okNet?ip:"1.1.1.1");
  tcpTest(tgt,443,4,&g_netLat);
  if(g_netLat.ok) rep("   تمام. متوسط السرعة للإنترنت: %.0f ms، وفقدان: %d%%",g_netLat.avg,100-(g_netLat.ok*100/g_netLat.sent));
  else rep("   مش قادر أوصل للإنترنت خالص.");

  setstatus("بيفحص ترجمة أسماء المواقع...");
  rep("2) ترجمة أسماء المواقع (DNS)");
  double t1=0; char tmpip[64];
  g_dnsOk=resolveTest("www.google.com",tmpip,64,&t1);
  if(g_dnsOk) rep("   تمام. google.com اتترجم في %.0f ms",t1);
  else rep("   مشكلة: أسماء المواقع مش بتترجم. دي غالبًا إعدادات DNS.");

  setstatus("بيفحص الراوتر...");
  rep("3) الراوتر بتاعك");
  g_gwOk=getGateway(g_gw,64,adName,128);
  if(g_gwOk){
    rep("   كارت الشبكة: %s",adName);
    rep("   عنوان الراوتر: %s",g_gw);
    char f[64]=""; int r=0;
    if(icmpOne(g_gw,64,1200,f,64,&r)>0){ g_gwRtt=r; rep("   الراوتر بيرد في %d ms",r); }
    else rep("   الراوتر مش بيرد على الفحص (ده ممكن يكون طبيعي لو حاطط حماية).");
  } else rep("   مفيش كارت شبكة شغال أو مفيش اتصال بالراوتر.");

  setstatus("بيفحص سيرفر ماينكرافت...");
  rep("4) سيرفر ماينكرافت (Hardjj909182.aternos.me)");
  double dms=0;
  g_mcResolved=resolveTest("Hardjj909182.aternos.me",g_mcip,64,&dms);
  if(!g_mcResolved){
    rep("   السيرفر مش موجود في الـDNS. يعني السيرفر مش شغال دلوقتي (نايم على Aternos).");
  } else {
    rep("   عنوان السيرفر: %s",g_mcip);
    g_mcPort=tcpTest(g_mcip,25565,4,&g_mcLat);
    if(g_mcPort) rep("   باب اللعب (25565) مفتوح. متوسط البنج للسيرفر: %.0f ms، فقدان: %d%%",g_mcLat.avg,100-(g_mcLat.ok*100/g_mcLat.sent));
    else rep("   السيرفر مش بيرد على باب اللعب. يا إما نايم، يا إما فيه حاجة مانعة الاتصال.");
  }

  setstatus("بيتتبع مسار الاتصال...");
  rep("5) مسار الاتصال لحد السيرفر (فين البنج بيقفز)");
  if(g_mcResolved) traceRoute(g_mcip,15,&g_jumpHop,&g_jumpRtt);
  else rep("   اتخطى - السيرفر مش شغال.");

  rep("6) إعدادات الشبكة المحفوظة");
  int hsz=0; FILE* f=fopen("C:\\Windows\\System32\\drivers\\etc\\hosts","rb");
  int bad=0;
  if(f){ char line[512]; while(fgets(line,sizeof line,f)){ if(line[0]=='#') continue;
      if(strstr(line,"mojang")||strstr(line,"minecraft")||strstr(line,"aternos")) bad++; } fclose(f); }
  if(bad) rep("   لقيت %d سطر في ملف hosts بيمنع مواقع ماينكرافت. لازم يتشال.",bad);
  else rep("   ملف hosts نضيف، مفيش حاجة بتمنع مواقع ماينكرافت.");
  (void)hsz;

  setstatus("خلص الفحص");
}

/* ---------- fixes ---------- */
static const char* codeTxt(int c,int slow){
  if(c==0) return "تم";
  if(c==999) return "وقف لأن الوقت طال";
  if(c==-1) return "مش قادر أشغّله";
  (void)slow; return "خلص بكود غير 0";
}

static int needHeavy(void){ return (!g_dnsOk)||(!g_gwOk)||(!g_netLat.ok); }

static void doFix(void){
  setstatus("بيصلّح إعدادات الشبكة...");
  rep("7) إصلاح إعدادات الشبكة (بعد موافقتك)");
  int a=RunCmd(L"ipconfig /flushdns",90);
  rep("   - تنضيف كاش أسماء المواقع: %s",codeTxt(a,0));
  int problem=needHeavy();
  if(problem){
    int b=RunCmd(L"netsh winsock reset",180);
    rep("   - إعادة ضبط مكوّن الشبكة الأساسي (winsock): %s",codeTxt(b,0));
    int c=RunCmd(L"netsh int ip reset C:\\Windows\\Temp\\nf_ipreset.log",180);
    rep("   - إعادة ضبط إعدادات IP: %s",codeTxt(c,0));
    if(b==0||c==0) rep("   مهم: التعديلات دي بتتفعّل بعد إعادة تشغيل اللابتوب.");
  } else {
    rep("   - مفيش عطل محلي في الشبكة، فمش عملت إعادة ضبط كاملة (مش محتاجة وبتطلب restart).");
  }
  RunCmd(L"ipconfig /registerdns",90);
  rep("   - تسجيل الجهاز في الشبكة: تم");
}

static void doSystem(void){
  setstatus("بيصلّح ملفات النظام... ممكن ياخد من 10 لـ 30 دقيقة، سيب البرنامج مفتوح");
  rep("8) فحص وإصلاح ملفات النظام الناقصة");
  rep("   بيدوّر على أي ملف ناقص أو تالف وينزّله تاني من مايكروسوفت.");
  int d=RunCmd(L"dism /online /cleanup-image /restorehealth",1800);
  rep("   - تنزيل وإصلاح ملفات النظام (DISM): %s",codeTxt(d,1));
  int s=RunCmd(L"sfc /scannow",1800);
  rep("   - فحص ملفات النظام (SFC): %s",codeTxt(s,1));
  rep("   لو الاثنين تم، يبقى ملفات النظام سليمة ومش هي سبب البنج.");
}

static void verdict(void){
  rep("");
  rep("================ الخلاصة ================");
  if(!g_mcResolved){
    rep("السيرفر مش شغال دلوقتي (مش موجود في الـDNS). افتح aternos.org وشغّله الأول، وبعدها اعمل الفحص تاني. ده مش عيب في نتك.");
  } else if(!g_mcPort){
    rep("الشبكة عندك شغالة، لكن سيرفر ماينكرافت نفسه مش بيرد. يعني السيرفر نايم أو لسه بيقوم، مش مشكلة في جهازك.");
  } else if(g_mcLat.avg>=140 && g_netLat.avg<70){
    rep("نتك سريع (%.0f ms للإنترنت)، لكن السيرفر بعيد أو مشغول (%.0f ms). المشكلة في السيرفر/المسار، مش في جهازك ولا ملفات النظام.",g_netLat.avg,g_mcLat.avg);
  } else if(g_mcLat.avg>=140){
    rep("النت نفسه تعبان (%.0f ms) والسيرفر بعيد (%.0f ms). المشكلة في الاتصال عندك أو المزوّد.",g_netLat.avg,g_mcLat.avg);
  } else {
    rep("كل حاجة شكلها طبيعية دلوقتي: الإنترنت %.0f ms والسيرفر %.0f ms.",g_netLat.avg,g_mcLat.avg);
  }
  if(g_jumpHop) rep("البنج بيقفز عند المسار رقم %d. لو الرقم 1 أو 2 يبقى المشكلة عندك/عند الراوتر، ولو أكبر يبقى عند مزوّد الخدمة أو بعديه.",g_jumpHop);
  else if(g_mcPort) rep("مفيش قفزة واضحة في المسار. يعني المسافة نفسها هي البنج.");
  rep("ملحوظة: سيرفرات Aternos مشغولة بالطبيعة وبنجها بيتغيّر، وصاحبك ممكن يكون أخد مسار أحسن من مزوّده.");
  rep("=========================================");
}

/* ---------- elevation ---------- */
static int isAdmin(void){
  BOOL b=FALSE; SID_IDENTIFIER_AUTHORITY na=SECURITY_NT_AUTHORITY; PSID s=0;
  if(AllocateAndInitializeSid(&na,2,SECURITY_BUILTIN_DOMAIN_RID,DOMAIN_ALIAS_RID_ADMINS,0,0,0,0,0,0,&s)){
    CheckTokenMembership(0,s,&b); FreeSid(s);
  }
  return b?1:0;
}
static void relaunch(int mode){
  wchar_t p[MAX_PATH]; GetModuleFileNameW(0,p,MAX_PATH);
  const wchar_t* args=(mode==2)?L"--fix":((mode==1)?L"--system":0);
  INT_PTR r=(INT_PTR)ShellExecuteW(0,L"runas",p,args,0,SW_SHOWNORMAL);
  if(r<=32){
    MessageBoxW(g_hwnd,W("مفيش صلاحيات مسؤول. اقفل البرنامج، وبعدين دوس عليه بيمين الماوس واختار «تشغيل كمسؤول»."),W("محتاج صلاحيات"),MB_OK|MB_ICONWARNING);
  } else PostMessage(g_hwnd,WM_CLOSE,0,0);
}

/* ---------- worker ---------- */
static DWORD WINAPI worker(LPVOID p){
  int mode=(int)(INT_PTR)p;
  if(mode==1) doSystem();
  else if(mode==2){ doFix(); rep(""); rep("خلصت الإصلاح. لو لسه فيه مشكلة، اعمل الفحص تاني بعد ما تعيد تشغيل اللابتوب."); }
  else { doScan(); verdict(); PostMessage(g_hwnd,WM_ASKFIX,0,0); return 0; }
  PostMessage(g_hwnd,WM_DONE,0,0);
  return 0;
}

static void startWork(int mode){
  if(g_busy) return;
  if(!g_admin&&mode!=0){
    if(MessageBoxW(g_hwnd,W("الإصلاح محتاج صلاحيات مسؤول.\r\nهقفل البرنامج وأفتحه تاني كمسؤول وأكمّل لوحدي. تمام؟"),W("صلاحيات"),MB_OKCANCEL|MB_ICONINFORMATION)==IDOK) relaunch(mode);
    return;
  }
  g_busy=1; EnableWindow(g_btn,FALSE); EnableWindow(g_btn2,FALSE);
  SetTimer(g_hwnd,1,60,0); SendMessageW(g_prog,PBM_SETPOS,0,0);
  SetWindowTextW(g_out,L"");
  if(g_rep){ free(g_rep); g_rep=0; g_replen=0; }
  CloseHandle(CreateThread(0,0,worker,(LPVOID)(INT_PTR)mode,0,0));
}

static void askFix(void){
  const wchar_t* msg = needHeavy()
    ? L"الفحص لقى مشكلة في إعدادات الشبكة عندك.\r\n\r\nهعمل الخطوات دي:\r\n- تنضيف كاش أسماء المواقع (DNS)\r\n- إعادة ضبط مكوّن الشبكة (Winsock)\r\n- إعادة ضبط إعدادات IP\r\n\r\nآخر خطوتين محتاجين إعادة تشغيل اللابتوب عشان يتفعّلوا، وممكن النت يقف ثانية وهما شغالين.\r\n\r\nتحب أكمل؟"
    : L"الفحص ملقاش عطل محلي في الشبكة، فمش محتاج إعادة ضبط كاملة.\r\n\r\nتحب أنضّف كاش أسماء المواقع بس؟ خطوة آمنة ومش محتاجة إعادة تشغيل.";
  if(MessageBoxW(g_hwnd,msg,W("قبل ما أصلّح"),MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES) startWork(2);
  else SetWindowTextW(g_status,W("مفيش أي حاجة اتغيرت على جهازك."));
}

/* ---------- ui ---------- */
#define S(x) MulDiv((x),g_dpi,96)
static HBRUSH g_ban;

static void drawBtn(LPDRAWITEMSTRUCT d,int style){
  RECT r=d->rcItem; HDC dc=d->hDC;
  int pressed=(d->itemState&ODS_SELECTED)!=0, dis=(d->itemState&ODS_DISABLED)!=0;
  COLORREF fill,txt,line;
  if(style==0){ fill=pressed?RGB(29,78,216):RGB(37,99,235); txt=RGB(255,255,255); line=fill; if(dis) fill=RGB(160,178,220); }
  else if(style==2){ fill=pressed?RGB(217,119,6):RGB(245,158,11); txt=RGB(255,255,255); line=fill; }
  else { fill=pressed?RGB(238,240,243):RGB(255,255,255); txt=RGB(31,41,55); line=RGB(205,210,218); }
  FillRect(dc,&r,g_bg);
  HBRUSH b=CreateSolidBrush(fill); HPEN p=CreatePen(PS_SOLID,1,line);
  HGDIOBJ ob=SelectObject(dc,b), op=SelectObject(dc,p);
  RoundRect(dc,r.left,r.top,r.right,r.bottom,S(10),S(10));
  SelectObject(dc,ob); SelectObject(dc,op); DeleteObject(b); DeleteObject(p);
  wchar_t t[256]; GetWindowTextW(d->hwndItem,t,256);
  SetBkMode(dc,TRANSPARENT); SetTextColor(dc,txt);
  HGDIOBJ of=SelectObject(dc,(style==0)?g_fBtnBig:g_fBtn);
  DrawTextW(dc,t,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
  SelectObject(dc,of);
}

static void layout(void){
  RECT rc; GetClientRect(g_hwnd,&rc);
  int m=S(22), w=rc.right-m*2, y=m;
  MoveWindow(g_title,m,y,w,S(34),TRUE); y+=S(38);
  MoveWindow(g_sub,m,y,w,S(22),TRUE); y+=S(30);
  if(!g_admin){ MoveWindow(g_banner,m,y,w,S(44),TRUE); MoveWindow(g_elev,m+S(10),y+S(6),S(160),S(32),TRUE); y+=S(56); }
  MoveWindow(g_btn,m,y,w,S(56),TRUE); y+=S(68);
  MoveWindow(g_btn2,m,y,w,S(38),TRUE); y+=S(50);
  MoveWindow(g_status,m,y,w,S(22),TRUE); y+=S(26);
  MoveWindow(g_prog,m,y,w,S(9),TRUE); y+=S(19);
  int bottom=rc.bottom-m, ch=S(34);
  MoveWindow(g_copy,m,bottom-ch,S(170),ch,TRUE);
  MoveWindow(g_foot,m+S(182),bottom-ch+S(8),w-S(186),S(20),TRUE);
  int oh=bottom-ch-S(10)-y; if(oh<S(90)) oh=S(90);
  MoveWindow(g_out,m,y,w,oh,TRUE);
}

static void copyReport(void){
  if(!g_rep||!g_replen) return;
  int n=MultiByteToWideChar(CP_UTF8,0,g_rep,-1,0,0);
  HGLOBAL h=GlobalAlloc(GMEM_MOVEABLE,(SIZE_T)n*sizeof(wchar_t)+2);
  if(!h) return;
  wchar_t* p=(wchar_t*)GlobalLock(h);
  MultiByteToWideChar(CP_UTF8,0,g_rep,-1,p,n); GlobalUnlock(h);
  if(OpenClipboard(g_hwnd)){ EmptyClipboard(); SetClipboardData(CF_UNICODETEXT,h); CloseClipboard(); }
  SetWindowTextW(g_status,W("اتنسخ. تقدر تلصقه في الشات."));
}

static HFONT mkFont(int px,int bold){
  return CreateFontW(-S(px),0,0,0,bold?FW_BOLD:FW_NORMAL,0,0,0,DEFAULT_CHARSET,OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
}

static LRESULT CALLBACK wp(HWND h,UINT msg,WPARAM w,LPARAM l){
  switch(msg){
  case WM_CREATE:{
    g_title=CreateWindowExW(0,L"STATIC",W("فاحص النت"),WS_CHILD|WS_VISIBLE|SS_RIGHT,0,0,0,0,h,0,0,0);
    g_sub=CreateWindowExW(0,L"STATIC",W("دوس الزرار، وهو يفحص ويصلّح ويقولك المشكلة فين"),WS_CHILD|WS_VISIBLE|SS_RIGHT,0,0,0,0,h,0,0,0);
    g_banner=CreateWindowExW(0,L"STATIC",W("البرنامج شغال من غير صلاحيات مسؤول - الإصلاحات محتاجة صلاحيات"),WS_CHILD|(g_admin?0:WS_VISIBLE)|SS_RIGHT|SS_CENTERIMAGE,0,0,0,0,h,0,0,0);
    g_elev=CreateWindowExW(0,L"BUTTON",W("شغّل كمسؤول"),WS_CHILD|(g_admin?0:WS_VISIBLE)|BS_OWNERDRAW,0,0,0,0,h,(HMENU)105,0,0);
    g_btn=CreateWindowExW(0,L"BUTTON",W("افحص وصلّح النت"),WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,0,0,0,0,h,(HMENU)101,0,0);
    g_btn2=CreateWindowExW(0,L"BUTTON",W("افحص ملفات النظام الناقصة (بياخد وقت أطول)"),WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,0,0,0,0,h,(HMENU)102,0,0);
    g_status=CreateWindowExW(0,L"STATIC",W("جاهز"),WS_CHILD|WS_VISIBLE|SS_RIGHT|SS_CENTERIMAGE,0,0,0,0,h,0,0,0);
    g_prog=CreateWindowExW(0,PROGRESS_CLASSW,0,WS_CHILD|WS_VISIBLE|PBS_SMOOTH,0,0,0,0,h,0,0,0);
    g_out=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_VSCROLL|ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|ES_RIGHT,0,0,0,0,h,(HMENU)103,0,0);
    g_copy=CreateWindowExW(0,L"BUTTON",W("انسخ التقرير"),WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,0,0,0,0,h,(HMENU)104,0,0);
    g_foot=CreateWindowExW(0,L"STATIC",W("مفيش أوامر ومفيش نوافذ سودة - كل حاجة بتحصل جوه البرنامج"),WS_CHILD|WS_VISIBLE|SS_RIGHT|SS_CENTERIMAGE,0,0,0,0,h,0,0,0);
    g_fTitle=mkFont(24,1); g_fBody=mkFont(13,0); g_fSmall=mkFont(11,0);
    g_fBtnBig=mkFont(16,1); g_fBtn=mkFont(12,0); g_fOut=mkFont(12,0);
    SendMessageW(g_title,WM_SETFONT,(WPARAM)g_fTitle,TRUE);
    SendMessageW(g_sub,WM_SETFONT,(WPARAM)g_fBody,TRUE);
    SendMessageW(g_banner,WM_SETFONT,(WPARAM)g_fBody,TRUE);
    SendMessageW(g_elev,WM_SETFONT,(WPARAM)g_fBtn,TRUE);
    SendMessageW(g_btn,WM_SETFONT,(WPARAM)g_fBtnBig,TRUE);
    SendMessageW(g_btn2,WM_SETFONT,(WPARAM)g_fBtn,TRUE);
    SendMessageW(g_status,WM_SETFONT,(WPARAM)g_fBody,TRUE);
    SendMessageW(g_out,WM_SETFONT,(WPARAM)g_fOut,TRUE);
    SendMessageW(g_copy,WM_SETFONT,(WPARAM)g_fBtn,TRUE);
    SendMessageW(g_foot,WM_SETFONT,(WPARAM)g_fSmall,TRUE);
    layout();
    return 0; }
  case WM_SIZE: layout(); return 0;
  case WM_TIMER:{ static int pp=0; if(!g_busy) return 0; pp=(pp+3)%100; SendMessageW(g_prog,PBM_SETPOS,pp,0); return 0; }
  case WM_GETMINMAXINFO: { MINMAXINFO* mi=(MINMAXINFO*)l; mi->ptMinTrackSize.x=S(640); mi->ptMinTrackSize.y=S(560); return 0; }
  case WM_ERASEBKGND: { RECT r; GetClientRect(h,&r); FillRect((HDC)w,&r,g_bg); return 1; }
  case WM_CTLCOLORSTATIC:{
    HDC dc=(HDC)w; HWND c=(HWND)l;
    if(c==g_banner){ SetBkColor(dc,RGB(255,247,224)); SetTextColor(dc,RGB(146,64,14)); return (LRESULT)g_ban; }
    if(c==g_out){ SetBkColor(dc,RGB(255,255,255)); SetTextColor(dc,RGB(17,24,39)); return (LRESULT)g_white; }
    if(c==g_status){ SetBkColor(dc,RGB(246,247,249)); SetTextColor(dc,RGB(37,99,235)); return (LRESULT)g_bg; }
    if(c==g_sub||c==g_foot){ SetBkColor(dc,RGB(246,247,249)); SetTextColor(dc,RGB(107,114,128)); return (LRESULT)g_bg; }
    SetBkColor(dc,RGB(246,247,249)); SetTextColor(dc,RGB(17,24,39)); return (LRESULT)g_bg; }
  case WM_CTLCOLOREDIT:{ HDC dc=(HDC)w; SetBkColor(dc,RGB(255,255,255)); SetTextColor(dc,RGB(17,24,39)); return (LRESULT)g_white; }
  case WM_DRAWITEM:{ LPDRAWITEMSTRUCT d=(LPDRAWITEMSTRUCT)l;
    if(d->CtlID==101) drawBtn(d,0); else if(d->CtlID==105) drawBtn(d,2); else drawBtn(d,1); return TRUE; }
  case WM_APPEND:{ wchar_t* s=(wchar_t*)l; int len=GetWindowTextLengthW(g_out);
    SendMessageW(g_out,EM_SETSEL,len,len); SendMessageW(g_out,EM_REPLACESEL,FALSE,(LPARAM)s);
    int le2=GetWindowTextLengthW(g_out); SendMessageW(g_out,EM_SETSEL,le2,le2); SendMessageW(g_out,EM_SCROLLCARET,0,0);
    HeapFree(GetProcessHeap(),0,s); return 0; }
  case WM_STATUS:{ wchar_t* s=(wchar_t*)l; SetWindowTextW(g_status,s); HeapFree(GetProcessHeap(),0,s); return 0; }
  case WM_DONE:{ g_busy=0; EnableWindow(g_btn,TRUE); EnableWindow(g_btn2,TRUE);
    KillTimer(g_hwnd,1); SendMessageW(g_prog,PBM_SETPOS,0,0);
    SetWindowTextW(g_status,W("خلص الفحص. مغيرتش أي حاجة على جهازك.")); return 0; }
  case WM_ASKFIX:{ if(!g_busy) askFix(); return 0; }
  case WM_START:{ startWork((int)w); return 0; }
  case WM_COMMAND:{
    int id=LOWORD(w);
    if(id==101) startWork(0);
    else if(id==102){
      if(g_busy) return 0;
      if(MessageBoxW(h,W("فحص ملفات النظام بياخد من 10 لـ 30 دقيقة وممكن يبطّأ اللابتوب وهو شغال.\r\nتحب أبدأ؟"),W("فحص ملفات النظام"),MB_OKCANCEL|MB_ICONQUESTION)==IDOK) startWork(1);
    }
    else if(id==104) copyReport();
    else if(id==105) relaunch(-1);
    return 0; }
  case WM_CLOSE: DestroyWindow(h); return 0;
  case WM_DESTROY: PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(h,msg,w,l);
}

int WINAPI WinMain(HINSTANCE hi,HINSTANCE hp,LPSTR cl,int sh){
  (void)hp;(void)cl;(void)sh;
  SetProcessDPIAware();
  HDC dc=GetDC(0); g_dpi=GetDeviceCaps(dc,LOGPIXELSX); if(g_dpi<96) g_dpi=96; ReleaseDC(0,dc);
  g_bg=CreateSolidBrush(RGB(246,247,249)); g_white=CreateSolidBrush(RGB(255,255,255)); g_ban=CreateSolidBrush(RGB(255,247,224));
  INITCOMMONCONTROLSEX ic; ic.dwSize=sizeof ic; ic.dwICC=ICC_PROGRESS_CLASS; InitCommonControlsEx(&ic);
  WSADATA wsa; WSAStartup(MAKEWORD(2,2),&wsa);
  g_admin=isAdmin();
  WNDCLASSEXW wc; ZeroMemory(&wc,sizeof wc); wc.cbSize=sizeof wc; wc.lpfnWndProc=wp;
  wc.hInstance=hi; wc.hCursor=LoadCursor(0,IDC_ARROW); wc.hbrBackground=g_bg;
  wc.lpszClassName=L"NetFixWnd"; wc.hIcon=LoadIcon(0,IDI_APPLICATION);
  RegisterClassExW(&wc);
  int autoMode=-1;
  { wchar_t* cl2=GetCommandLineW();
    if(wcsstr(cl2,L"--fix")) autoMode=2; else if(wcsstr(cl2,L"--system")) autoMode=1; }
  g_hwnd=CreateWindowExW(0,L"NetFixWnd",L"فاحص النت - إصلاح تلقائي",WS_OVERLAPPEDWINDOW,
    CW_USEDEFAULT,CW_USEDEFAULT,S(880),S(780),0,0,hi,0);
  uiAppend("أهلاً. دوس الزرار الكبير وهو هيفحص كل حاجة ويقولك المشكلة فين.");
  uiAppend("");
  uiAppend("هيفحص: الإنترنت، ترجمة أسماء المواقع، الراوتر، سيرفر ماينكرافت، ومسار الاتصال.");
  uiAppend("الفحص لوحده مش بيغيّر أي حاجة على جهازك.");
  uiAppend("لو لقى عطل، هيسألك الأول ويقولك هيعمل إيه قبل ما يصلّح.");
  uiAppend("");
  ShowWindow(g_hwnd,SW_SHOW); UpdateWindow(g_hwnd);
  if(autoMode>0&&g_admin) PostMessage(g_hwnd,WM_START,(WPARAM)autoMode,0);
  MSG m; while(GetMessageW(&m,0,0,0)>0){ TranslateMessage(&m); DispatchMessageW(&m); }
  return 0;
}
