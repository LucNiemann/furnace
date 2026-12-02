# monta o driver SPC (spcdrv.asm em $0200 + spcdrv2.asm em $F808) e grava src/engine/export/spcdrv.inc
# uso: python3 scripts/rg-mkspcdrv.py   (na raiz do furnace)
import importlib.util,re
spec=importlib.util.spec_from_file_location('asm','scripts/rg-asmspc.py'); A=importlib.util.module_from_spec(spec); spec.loader.exec_module(A)
d='src/engine/export/'
s1=open(d+'spcdrv.asm').read(); s2=open(d+'spcdrv2.asm').read()
def consts(src):
  c={}
  for l in src.split('\n'):
    l=l.split(';')[0].strip(); m=re.match(r'^(\w+)\s*=\s*(.+)$',l)
    if m: c[m.group(1)]=int(m.group(2).replace('$','0x'),0)
  return c
c1=consts(s1)
l2={'LFOON':0xF808,'LFOOFF':0xF808,'LFO':0xF808}
for it in range(3):
  code1,lab1=A.assemble(s1,0x200,dict(l2))
  code2,lab2=A.assemble(s2,0xF808,dict(c1,GB=lab1['GB']))
  l2={k:lab2[k] for k in ('LFOON','LFOOFF','LFO')}
code1,lab1=A.assemble(s1,0x200,dict(l2))
assert len(code1)<=0x400-0x200-3, 'driver grande demais: %d'%len(code1)
out=['// gerado por scripts/rg-mkspcdrv.py a partir de spcdrv.asm ($0200) e spcdrv2.asm ($F808); não editar à mão',
     '// byte 4 = alvo do timer 0; estado dos 9 fluxos na página zero em $0030+n*20; vibrato das vozes em $0100+voz*8']
out.append('#define SPCDRV2_ORG 0xf808')
for name,code in (('spcDriver',code1),('spcDriver2',code2)):
  out.append('static const unsigned char %s[%d]={'%(name,len(code)))
  for i in range(0,len(code),16): out.append('  '+', '.join('0x%02x'%b for b in code[i:i+16])+',')
  out.append('};')
open(d+'spcdrv.inc','w').write('\n'.join(out)+'\n')
print('parte 1:',len(code1),'bytes; parte 2:',len(code2),'bytes')
