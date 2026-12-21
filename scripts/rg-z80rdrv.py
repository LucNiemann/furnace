# monta o driver Z80 de ROM/programa (Casio PV-1000 e Enterprise) de src/engine/export/z80rdrv.asm: as linhas
# marcadas ;@PV ou ;@EP só entram na máquina delas; gera z80rdrv_pv.inc e z80rdrv_ep.inc com o rg-z80inc.py
# uso: python3 scripts/rg-z80rdrv.py
import subprocess,os,re,sys
d=os.path.dirname(os.path.abspath(__file__))
ex=os.path.join(d,'../src/engine/export')
src=open(os.path.join(ex,'z80rdrv.asm')).read()
for m in ('PV','EP'):
  out=[]
  for l in src.split('\n'):
    t=re.search(r';@(PV|EP)\s*$',l)
    if t and t.group(1)!=m: continue
    out.append(l)
  tmp='/tmp/z80rdrv_%s.asm'%m.lower()
  open(tmp,'w').write('\n'.join(out))
  r=subprocess.run(['python3',os.path.join(d,'rg-z80inc.py'),tmp,'z80rDriver'+m.capitalize(),'gerado por z80rdrv.asm (scripts/rg-z80rdrv.py), máquina '+m],capture_output=True,text=True)
  if r.returncode: sys.stderr.write(r.stderr); sys.exit(1)
  os.replace('/tmp/z80rdrv_%s.inc'%m.lower(),os.path.join(ex,'z80rdrv_%s.inc'%m.lower()))
  print(r.stdout.strip())
