/* rec ROM KEYS SAV FRAMES OUT.raw MASK  [REGS]: the sound of mGBA, 65536 Hz stereo, only the channels in MASK (1 2 4 8: square 1 and 2, wave, noise; 16 32: A and B).
 * REGS: the sound registers after every frame. SHOT=n: shot.ppm, the picture of frame n */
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
int main(int argc,char**argv){ mLogSetDefaultLogger(&quiet);
 struct mCore* core=mCoreFind(argv[1]); if(!core) return 1; core->init(core); mCoreInitConfig(core,NULL);
 mCoreConfigSetDefaultValue(&core->config,"idleOptimization","ignore");
 if(!mCoreLoadFile(core,argv[1])) return 1;
 core->currentVideoSize(core,&W,&H); buf=malloc(W*H*sizeof(mColor)); core->setVideoBuffer(core,buf,W);
 int mask=strtol(argv[6],0,0);
 if(argv[3][0]!='-'){ struct VFile* sv=VFileOpen(argv[3],O_RDONLY); if(!sv) return 2; static char t[131200]; ssize_t n=sv->read(sv,t,sizeof t); core->loadSave(core,VFileMemChunk(t,n)); }
 setenv("TZ","UTC",1); tzset(); core->rtc.override=RTC_FAKE_EPOCH; core->rtc.value=1766836800LL*1000;
 core->reset(core);
 for(int i=0;i<6;i++) core->enableAudioChannel(core,i,mask>>i&1);
 static int k[4096][4]; int nk=0; char line[200]; FILE*f=fopen(argv[2],"r");
 while(f&&nk<4096&&fgets(line,200,f)) if(sscanf(line,"%d %d %x %d",&k[nk][0],&k[nk][1],&k[nk][2],&k[nk][3])>=3) nk++;
 FILE*o=fopen(argv[5],"wb"); long total=0; int last=atoi(argv[4]);
 FILE*regs=argc>7?fopen(argv[7],"wb"):NULL;
 for(int n=0;n<last;n++){ int m=0; for(int i=0;i<nk;i++) if(n>=k[i][0]&&n<k[i][1]&&(!k[i][3]||(n-k[i][0])%k[i][3]<4)) m|=k[i][2];
  core->setKeys(core,m); core->runFrame(core);
  struct mAudioBuffer* ab=core->getAudioBuffer(core); int16_t t[8192]; size_t g; while((g=mAudioBufferRead(ab,t,2048))>0){ fwrite(t,4,g,o); total+=g; }
  if(regs){ unsigned char r[0x28]; for(int i=0;i<0x28;i++) r[i]=core->busRead8(core,0x04000060+i); fwrite(r,1,sizeof r,regs); }
  if(getenv("SHOT")&&atoi(getenv("SHOT"))==n){ FILE*p=fopen("shot.ppm","wb");fprintf(p,"P6 %u %u 255\n",W,H);for(unsigned i=0;i<W*H;i++){uint32_t c=buf[i];unsigned char px[3]={c&0xff,(c>>8)&0xff,(c>>16)&0xff};fwrite(px,1,3,p);}fclose(p);} }
 fclose(o); printf("%d frames, %ld samples, rate %u\n",last,total,core->audioSampleRate(core)); return 0; }
