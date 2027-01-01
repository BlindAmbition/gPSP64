#include <mgba/flags.h>
#include <mgba/core/core.h>
#include <mgba/core/config.h>
#include <mgba/core/interface.h>
#include <mgba/core/log.h>
#include <mgba-util/vfs.h>
#include <mgba-util/audio-buffer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <time.h>
static void nolog(struct mLogger* l,int c,enum mLogLevel lv,const char* f,va_list a){}
static struct mLogger quiet={.log=nolog};
static mColor* buf; static unsigned W,H;
static void shot(const char*f){FILE*o=fopen(f,"wb");fprintf(o,"P6 %u %u 255\n",W,H);for(unsigned i=0;i<W*H;i++){uint32_t c=buf[i];unsigned char px[3]={c&0xff,(c>>8)&0xff,(c>>16)&0xff};fwrite(px,1,3,o);}fclose(o);}
/* mgba-shots ROM KEYS OUTPREFIX frame frame ...    KEYS: "from to mask [every]" lines, as in tests/compare.py
 * SAV=file in the environment: the save chip (written back at the end); otherwise ROM.sav
 * CLOCK=seconds since 1970, UTC: the time at power-on */
int main(int argc,char**argv){ mLogSetDefaultLogger(&quiet);
 struct mCore* core=mCoreFind(argv[1]); if(!core) return 1; core->init(core); mCoreInitConfig(core,NULL);
 mCoreConfigSetDefaultValue(&core->config,"idleOptimization","ignore");
 if(!mCoreLoadFile(core,argv[1])) return 1;
 core->currentVideoSize(core,&W,&H); buf=malloc(W*H*sizeof(mColor)); core->setVideoBuffer(core,buf,W);
 char sav[512]; if(getenv("SAV")) snprintf(sav,512,"%s",getenv("SAV")); else snprintf(sav,512,"%s.sav",argv[1]); struct VFile* sv=VFileOpen(sav,O_CREAT|O_RDWR); if(sv)core->loadSave(core,sv);
 if(getenv("CLOCK")){ setenv("TZ","UTC",1); tzset(); core->rtc.override=RTC_FAKE_EPOCH; core->rtc.value=atoll(getenv("CLOCK"))*1000; }
 core->reset(core);
 static int k[1024][4]; int nk=0; char line[200]; FILE*f=fopen(argv[2],"r");
 while(f&&nk<1024&&fgets(line,200,f)) if(sscanf(line,"%d %d %x %d",&k[nk][0],&k[nk][1],&k[nk][2],&k[nk][3])>=3) nk++;
 int last=atoi(argv[argc-1]);
 for(int n=0;n<=last;n++){ int m=0; for(int i=0;i<nk;i++) if(n>=k[i][0]&&n<k[i][1]&&(!k[i][3]||(n-k[i][0])%k[i][3]<4)) m|=k[i][2];
  core->setKeys(core,m); core->runFrame(core);
  struct mAudioBuffer* ab=core->getAudioBuffer(core); int16_t t[4096]; while(mAudioBufferRead(ab,t,2048)>0){}
  for(int a=4;a<argc;a++) if(atoi(argv[a])==n){char p[300];snprintf(p,300,"%s%05d.ppm",argv[3],n);shot(p);} }
 core->unloadROM(core); core->deinit(core); return 0; }
