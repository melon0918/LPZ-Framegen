"""(0019) gera overlay_k.h: o codigo do contador (overlay.bin), rsrc1/rsrc2 do cache do RADV e as palavras com o
s_movk_i32 0x8000 (parte alta do endereco, trocada na hora como no hipatch do pacote). O injetor usa isso para trocar o
contador dos pacotes lossless.pack ja gerados pelo novo, sem o jogador precisar gerar o pacote de novo."""
import struct, re, os, sys
H = os.path.dirname(os.path.abspath(__file__))
# (1440p) python mk_overlay_k.py overlay_1440 OVK1440 overlay_k_1440.h
SRC, PFX, OUT = (sys.argv[1:4] if len(sys.argv) > 3 else ('overlay', 'OVK', 'overlay_k.h'))
code = open(os.path.join(H, SRC + '.bin'), 'rb').read()
d = open(os.path.join(H, SRC + '.cache'), 'rb').read()
i = d.find(code[:32]); assert i > 0
w = lambda o: struct.unpack_from('<I', d, o + i - 1320)[0]
r1, r2 = w(0xcc), w(0xd0)
assert (r2 >> 1) & 31 == 6 and not (r2 & 1), hex(r2)          # user SGPRs: 0, 0, tabela + 3 push; sem scratch
dis = open(os.path.join(H, SRC + '.txt')).read().split('disasm:', 1)[1]
hi, idx = [], 0
for line in dis.splitlines():
    m = re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', line)
    if not m: continue
    if re.search(r's_movk_i32 s\d+, 0x8000\b', line): hi.append(idx)
    idx += len(m.group(1).split())
    if 's_endpgm' in line: break
assert idx * 4 == len(code), (idx * 4, len(code))
ws = struct.unpack('<%dI' % (len(code) // 4), code)
for j in hi: assert ws[j] & 0xffff == 0x8000
with open(os.path.join(H, OUT), 'w', newline='\n') as f:
    f.write('/* gerado por mk_overlay_k.py - nao editar (contador de FPS 0019, overlay.comp) */\n#pragma once\n#include <stdint.h>\n')
    f.write('#define %s_R1 %#x\n#define %s_R2 %#x\n' % (PFX, r1, PFX, r2))
    f.write('static const uint16_t %s_HI[] = {%s};\n' % (PFX, ', '.join(map(str, hi))))
    f.write('static const uint32_t %s_CODE[%d] = {\n' % (PFX, len(ws)) + ''.join('  ' + ', '.join('%#010x' % x for x in ws[k:k + 8]) + ',\n' for k in range(0, len(ws), 8)) + '};\n')
print(len(code), 'bytes', hex(r1), hex(r2), 'hi', hi)
