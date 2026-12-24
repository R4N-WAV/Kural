// Pitch analysis against reference tracks: the 1.0 detector and the 2.0 tracker side by side.
//   TrackerEval <list.txt> [input type 0-5] [v]
// list: one track per line, "samples.raw rate reference.csv id" (float32 mono; reference = time_s,f0_hz, 0 = unvoiced).
// Frames within two reference steps of a voicing edge are not scored. Build:
//   g++ -O3 -std=c++17 -ISource tools/qa/TrackerEval.cpp Source/DSP/PitchTracker.cpp Source/DSP/PitchDetector.cpp -o TrackerEval
#include "DSP/PitchDetector.h"
#include "DSP/PitchTracker.h"
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <string>
using namespace kural::dsp; using C=std::chrono::steady_clock;
struct Tot{double v=0,g=0,o=0,rv=0,fa=0,ru=0,t=0,n=0; std::vector<float> e;};
int main(int c,char**av){ FILE*l=fopen(av[1],"r"); int type=c>2?atoi(av[2]):0; bool verb=c>3; char raw[400],ref[400],id[200]; double fs; Tot T[2];
 while(fscanf(l,"%399s %lf %399s %199s",raw,&fs,ref,id)==4){ std::vector<float> x; {FILE*f=fopen(raw,"rb"); fseek(f,0,SEEK_END); x.resize(ftell(f)/4); rewind(f); if(fread(x.data(),4,x.size(),f)!=x.size())return 1; fclose(f);}
  std::vector<double> tt,ff; {FILE*f=fopen(ref,"r"); char b[200]; if(!fgets(b,200,f))return 1; double a,q; while(fgets(b,200,f)) if(sscanf(b,"%lf,%lf",&a,&q)==2){tt.push_back(a);ff.push_back(q>0?q:0);} fclose(f);}
  for(int k=0;k<2;++k){ std::vector<std::pair<double,float>> fr; auto t0=C::now();
   if(k==0){PitchDetector d; d.prepare(fs); d.process(x.data(),(int)x.size(),[&](const PitchFrame&f){fr.push_back({f.centreSample/fs,f.voicing==Voicing::voiced?f.f0Hz:0});});}
   else {PitchTracker d; d.setInputType((InputType)type); d.prepare(fs); for(float v:x) d.push(v,[&](const TrackFrame&f){fr.push_back({f.pitch.centreSample/fs,f.pitch.voicing==Voicing::voiced?f.pitch.f0Hz:0});});}
   auto&S=T[k]; Tot L; S.t+=std::chrono::duration<double>(C::now()-t0).count(); S.n+=x.size();
   size_t j=0; for(auto&p:fr){ while(j+1<tt.size()&&tt[j+1]<=p.first)++j; if(tt.empty()||std::abs(tt[j]-p.first)>.03)continue; double r=ff[j]; 
     bool edge= (j<2||j+2>=ff.size()||(ff[j-2]>0)!=(ff[j+2]>0)||(ff[j-1]>0)!=(ff[j]>0)); if(edge)continue;
     if(r>0){L.rv++; if(p.second>0){L.v++; double e=1200*std::log2(p.second/r); if(std::abs(e)>50){L.g++; if(std::abs(std::abs(e)-1200)<100)L.o++;} else L.e.push_back((float)std::abs(e));}} else {L.ru++; L.fa+=p.second>0;} }
   if(verb)printf("%-34s %d voiced %.1f gross %.2f oct %.2f fa %.1f\n",id,k,100*L.v/L.rv,100*L.g/std::max(1.,L.v),100*L.o/std::max(1.,L.v),100*L.fa/std::max(1.,L.ru));
   S.v+=L.v;S.g+=L.g;S.o+=L.o;S.rv+=L.rv;S.fa+=L.fa;S.ru+=L.ru;S.e.insert(S.e.end(),L.e.begin(),L.e.end()); } }
 for(int k=0;k<2;++k){auto&S=T[k]; std::nth_element(S.e.begin(),S.e.begin()+S.e.size()/2,S.e.end()); printf("%s voiced %.2f%% gross>50c %.3f%% octave %.3f%% false-voiced %.2f%% median %.2fc  correct-of-voiced %.2f%%  %.1f ns/sample\n",k?"tracker ":"detector",100*S.v/S.rv,100*S.g/S.v,100*S.o/S.v,100*S.fa/S.ru,S.e[S.e.size()/2],100*(S.v-S.g)/S.rv,1e9*S.t/S.n);} }
