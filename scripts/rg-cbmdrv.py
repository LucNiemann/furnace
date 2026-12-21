# monta o driver PRG (VIC-20, PET, Plus/4) de src/engine/export/cbmdrv.asm: as linhas marcadas ;@VIC, ;@PET ou ;@TED
# só entram na máquina delas; gera cbmdrv_vic.inc, cbmdrv_pet.inc e cbmdrv_ted.inc com o rg-asm6502.py
# uso: python3 scripts/rg-cbmdrv.py
import subprocess,os,re,sys
d=os.path.dirname(os.path.abspath(__file__))
src=open(os.path.join(d,'../src/engine/export/cbmdrv.asm')).read()
for m in ('VIC','PET','TED'):
  out=[]
  for l in src.split('\n'):
    t=re.search(r';@(VIC|PET|TED)\s*$',l)
    if t and t.group(1)!=m: continue
    out.append(l)
  tmp='/tmp/cbmdrv_%s.asm'%m.lower()
  open(tmp,'w').write('\n'.join(out))
  inc=os.path.join(d,'../src/engine/export/cbmdrv_%s.inc'%m.lower())
  r=subprocess.run(['python3',os.path.join(d,'rg-asm6502.py'),tmp,'cbmDriver'+m.capitalize(),'gerado por cbmdrv.asm (scripts/rg-cbmdrv.py), máquina '+m],capture_output=True,text=True)
  if r.returncode: sys.stderr.write(r.stderr); sys.exit(1)
  open(inc,'w').write(r.stdout.replace('CBMDRIVER'+m.upper()+'_','CBM'+m+'_'))
  print(inc,len(r.stdout))
