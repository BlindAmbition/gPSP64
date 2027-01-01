import sys, os, re, subprocess, bisect, numpy as np
ROOT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
nm=subprocess.run(['llvm-nm','-n',f'{ROOT}/build/player.elf'],capture_output=True,text=True).stdout
sym={m[2]:int(m[1],16)&0x7FFFFF for m in re.finditer(r'^([0-9a-f]+) \w (\S+)$',nm,re.M)}
R,S=sym['rom_translation_cache']>>5, sym['ram_translation_cache']>>5
tot=np.zeros((512,512))
for name in sys.argv[1:]:
    run=f'{ROOT}/build/cmp/{name}.run'
    prof=np.fromfile(run+'/prof.bin',dtype='<u4').reshape(4,-1); m=np.fromfile(run+'/marks.bin',dtype='<u8').reshape(-1,6)
    lo,hi=[int(np.nonzero(m[:,0]==k)[0][0]) for k in (1000,1001)]; frames=int((m[lo:hi,0]==1).sum())
    cnt=prof[1].reshape(-1,8).max(1)/frames
    hot=np.nonzero(cnt>=2)[0]
    A=np.zeros(512); B=np.zeros(512); C=np.zeros(512)        # program, ROM cache, RAM cache: runs per index (relative for B and C)
    def add(v,i,c): v[i]+=c
    for l in hot:
        c=min(cnt[l],3000)
        if l>=S and l<S+0x2000: add(C,(l-S)&511,c)
        elif l>=R and l<S: add(B,(l-R)&511,c)
        else: add(A,l&511,c)
    # conflict cost of putting B at r and C at s: sum over indexes of (sum - max)
    cost=np.zeros((512,512))
    idx=np.arange(512)
    CC=np.array([np.roll(C,s) for s in range(512)])
    for r in range(512):
        b=np.roll(B,r); t=A+b; mx=np.maximum(A,b)
        cost[r]=(t[None,:]+CC-np.maximum(mx[None,:],CC)).sum(1)
    r0,s0=R&511,S&511
    print(name,'now',round(cost[r0,s0]),'best',round(cost.min()),'at',np.unravel_index(cost.argmin(),cost.shape))
    tot+=cost/cost[r0,s0]
r0,s0=R&511,S&511
i=np.unravel_index(tot.argmin(),tot.shape); print('now at',(r0,s0),tot[r0,s0],'best together',i,tot[i])
flat=np.sort(tot.ravel()); print('median',np.median(tot))
# how good is it to move both together (r=s+k)?
for k in (0,64,96,128,160,192,224,256,320,384,448):
    d=[tot[r,(r+k)&511] for r in range(512)]; print('ram start = rom start +',k,': best',round(min(d),2),'at',int(np.argmin(d)))
