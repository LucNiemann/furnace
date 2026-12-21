# monta um driver x86 de 16 bits (nasm) e gera o .inc com os bytes e os rótulos hdr_* (cabeçalho que o exportador preenche)
# uso: python3 scripts/rg-nasminc.py src/engine/export/wsrdrv.asm wsrDriver "comentário"
import subprocess,tempfile,os,re,sys
src,name=sys.argv[1],sys.argv[2]
t=tempfile.mkdtemp()
r=subprocess.run(['nasm','-f','bin',src,'-o',t+'/a.bin','-l',t+'/a.lst'],capture_output=True,text=True)
if r.returncode: sys.stderr.write(r.stderr); sys.exit(1)
code=open(t+'/a.bin','rb').read()
labs={}
for l in open(t+'/a.lst'):
  m=re.match(r'\s*\d+\s+([0-9A-F]{8})\s+[0-9A-F]*\s+(hdr_\w+):',l)
  if m: labs[m.group(2)[4:].upper()]=int(m.group(1),16)
out=os.path.splitext(src)[0]+'.inc'
with open(out,'w') as f:
  f.write('// gerado por %s (nasm, scripts/rg-nasminc.py); não editar à mão\n'%os.path.basename(src))
  if len(sys.argv)>3: f.write('// '+sys.argv[3]+'\n')
  for k in sorted(labs): f.write('#define %s_%s 0x%04x\n'%(name.upper(),k,labs[k]))
  f.write('static const unsigned char %s[%d]={\n'%(name,len(code)))
  for i in range(0,len(code),16): f.write('  '+', '.join('0x%02x'%b for b in code[i:i+16])+',\n')
  f.write('};\n')
print(out,len(code),'bytes',labs)
