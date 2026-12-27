# which version of the second round is used; the others of failed.json keep the present picture
import json,shutil,os
IDX=open('index.txt').read().split()
USE={62:'11',121:'01',142:'00',561:'00',883:'01',937:'01',995:'01',169:'10',304:'00',551:'01',682:'10',769:'10',904:'10',909:'00',910:'01',972:'01',1023:'01',971:'01',1026:'10',1042:'10',1045:'10',1034:'01',1035:'00',1246:'00'}
os.makedirs('pk/more',exist_ok=True)
for k,v in USE.items(): shutil.copy(f'redo/{IDX[k]}_r0{v}.png',f'pk/more/{IDX[k]}.png')
f=json.load(open('failed.json'))
for t,v in f.items(): v['state']='painted again, version '+USE[v['no']] if v['no'] in USE else 'present version kept: better than the four new ones'
json.dump(f,open('failed.json','w'),indent=1); print(len(USE),len(f)-len(USE))
