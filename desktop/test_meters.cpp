#include "Meters.h"
#include <cstdio>
using namespace mdaw; using namespace mdaw::meters;
static int fails=0;
#define CK(c,m) do{ if(!(c)){printf("FAIL %s\n",m);fails++;} }while(0)
int main(){
  const int N=48000*6; std::vector<float> l(N),r(N);
  for(int i=0;i<N;i++){ float s=0.5f*std::sin(2*PI*440.0*i/48000.0); l[i]=s; r[i]=s; }
  Analyzer an; for(int o=0;o<N;o+=480) an.push(&l[o],&r[o],480);
  Spectrum sp; float a[FFT_N],b[FFT_N]; an.copy(a,b,FFT_N); sp.attack=1; for(int k=0;k<3;k++) sp.process(a,b);
  printf("loud %.1f Hz %.1f dB\n",sp.loudHz,sp.loudDb); CK(std::fabs(sp.loudHz-440)<3,"loud freq"); int c; CK(std::string(noteName(sp.loudHz,&c))=="A","note A");
  sp.channel=4; sp.process(a,b); CK(sp.loudDb<-60,"side empty for mono");
  printf("corr %.2f rmsL %.1f tp %.1f\n",an.corr.load(),an.rmsL.load(),an.truePeakDb.load()); CK(an.corr.load()>0.99f,"corr 1"); CK(std::fabs(an.rmsL.load()+9.03f)<0.3f,"rms");
  float bal,wid; balanceWidth(a,b,4096,&bal,&wid); CK(std::fabs(bal)<0.01f&&wid<0.01f,"bal/width");
  float hz=0; std::vector<float> ol(256),orr(256); float dur=scopeWindow(l.data()+N-8192,r.data()+N-8192,8192,48000.f,256,1024,3.f,true,ol.data(),orr.data(),&hz);
  printf("pitch %.1f dur %.4f\n",hz,dur); CK(std::fabs(hz-440)<2,"pitch"); CK(std::fabs(dur-3/440.0)<2e-4,"3 periods");
  // slope: white-ish noise vs pink-ish slope
  std::vector<float> xs(300),ys(300); std::vector<uint8_t> bd(300); vectorPoints(l.data(),r.data(),300,1,xs.data(),ys.data(),bd.data()); CK(std::fabs(xs[10])<1e-5f,"mono => x=0");
  // out-of-phase
  std::vector<float> r2(N); for(int i=0;i<N;i++) r2[i]=-l[i]; Analyzer an2; for(int o=0;o<N;o+=480) an2.push(&l[o],&r2[o],480); CK(an2.corr.load()<-0.99f,"corr -1");
  // target
  std::vector<float> tg(NB); targetFromPcm(l.data(),N,48000.f,4.5f,tg.data()); int pk=0; for(int i=0;i<NB;i++) if(tg[i]>tg[pk]) pk=i; float f=bandFreq((pk+0.5f)/NB); printf("target peak band %.0f Hz\n",f); CK(std::fabs(f-440)<40,"target peak");
  // wave columns
  CK(an.wcol.load()>=500,"wave cols"); auto cl=an.cols[(an.wcol.load()-1)&(Analyzer::WCOLS-1)]; CK(cl.mx>0.4f&&cl.mn<-0.4f,"col minmax"); CK(cl.mid>cl.lo&&cl.mid>cl.hi,"440Hz in mid band");
  // capture + wav
  static float buf[48000*2*3]; Analyzer an3; an3.cap.store(buf); an3.capLen.store(48000*3); for(int o=0;o<N;o+=480) an3.push(&l[o],&l[o],480);
  int n=saveCapture(an3,"/tmp/work/cap.wav",2.f,48000); printf("saved %d\n",n); CK(n==96000,"cap frames"); FILE*fp=fopen("/tmp/work/cap.wav","rb"); fseek(fp,0,SEEK_END); CK(ftell(fp)==44+96000*8,"wav size"); fclose(fp);
  // LRA of constant tone ~0
  CK(loudnessRange(an)<0.5f,"LRA const");
  printf(fails?"FAILED\n":"ALL OK\n"); return fails;
}
