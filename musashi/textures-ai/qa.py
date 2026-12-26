# compact review: only the new picture beside the old, small, 10 pairs a row: qa.py <first> <last>
import sys; from asm import *; import json
d=json.load(open('done.json')); seen=set(json.load(open('seen.json'))) if os.path.exists('seen.json') else set()
ids=[t for t in IDX if t in d and t not in seen and t not in REJECT and os.path.exists(O+t+'.png')]
for n in range(0,len(ids),60): contact(ids[n:n+60],f'qa{n//60}.png',cell=230,n=10)
json.dump(sorted(seen|set(ids)),open('seen.json','w')); print(len(ids),(len(ids)+59)//60)
