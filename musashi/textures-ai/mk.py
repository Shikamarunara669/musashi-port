import sys; from plan import *; import prep, os, glob
for f in glob.glob('/mnt/user-data/outputs/ai/jobs/*'): os.remove(f)
n=0
def go(name,ids,prompt,smooth,step=60):
    for k in range(0,len(ids),step): print(name,k//step,len(ids[k:k+step]),round(prep.batch(f'{name}{k//step:02d}',ids[k:k+step],prompt,size,smooth,5)/1e6,1),flush=True)
go('a',icon+char,PC,.35); go('b',env,PROMPT,0)
