// TEMPORARY (ci_gate G2): how long each kind of timed wait takes on the runner.
#include <windows.h>
#include <timeapi.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
using namespace std::chrono;
static void run(const char*n,int kind,int ms){
  std::mutex m;std::condition_variable cv;HANDLE e=CreateEventW(nullptr,FALSE,FALSE,nullptr);
  HANDLE h=CreateWaitableTimerExW(nullptr,nullptr,0x2/*HIGH_RESOLUTION*/,TIMER_ALL_ACCESS);
  int c=0;double sum=0,mx=0;auto s=steady_clock::now();
  while(steady_clock::now()-s<seconds(2)){auto a=steady_clock::now();
    if(kind==0){std::unique_lock l(m);cv.wait_until(l,a+milliseconds(ms));}
    else if(kind==1)WaitForSingleObject(e,ms);
    else {LARGE_INTEGER d;d.QuadPart=-10000LL*ms;SetWaitableTimer(h,&d,0,nullptr,nullptr,FALSE);WaitForSingleObject(h,INFINITE);}
    double t=duration<double,std::milli>(steady_clock::now()-a).count();sum+=t;mx=std::max(mx,t);++c;}
  std::printf("   %-14s %2d ms -> avg %.1f max %.1f\n",n,ms,sum/c,mx);
}
int main(int argc,char**argv){
  std::string f=argc>1?argv[1]:"";
  if(f.find('o')!=std::string::npos){PROCESS_POWER_THROTTLING_STATE p{};p.Version=1;p.ControlMask=4|1;p.StateMask=0;
    std::printf("opt-out=%d ",SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&p,sizeof p));}
  if(f.find('a')!=std::string::npos)SetPriorityClass(GetCurrentProcess(),ABOVE_NORMAL_PRIORITY_CLASS);
  std::printf("flags=%s begin=%u\n",f.c_str(),f.find('n')!=std::string::npos?99:timeBeginPeriod(1));
  for(int ms:{1,10}){run("cv",0,ms);run("WaitForSingle",1,ms);run("hires timer",2,ms);}
}
