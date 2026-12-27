"""seite.html -> seite.h (gzip) und App-Symbol als PNG. Aufruf: python3 seite_packen.py ORDNER"""
import gzip,re,struct,sys,zlib
o=sys.argv[1]
def feld(n,b): return 'static const unsigned char %s[%d] = {%s};\n'%(n,len(b),','.join(map(str,b)))
N=180; z=bytearray()
for y in range(N):
    z.append(0)
    for x in range(N):
        d=((x-90)**2+(y-112)**2)**.5; w=y<112-abs(x-90)*.6   # Sendemast mit drei Wellen
        an=d<11 or (w and any(abs(d-r)<5 for r in(30,52,74))) or (abs(x-90)<4 and 112<y<158)
        z+=bytes((242,169,59) if an else (27,32,39))
c=lambda t,b: struct.pack('>I',len(b))+t+b+struct.pack('>I',zlib.crc32(t+b))
png=b'\x89PNG\r\n\x1a\n'+c(b'IHDR',struct.pack('>IIBBBBB',N,N,8,2,0,0,0))+c(b'IDAT',zlib.compress(bytes(z),9))+c(b'IEND',b'')
s=open(o+'/seite.html','rb').read()
ids=re.findall(rb'<[^>]*\sid="?([\w-]+)',s); doppelt={i.decode() for i in ids if ids.count(i)>1}
if doppelt: sys.exit('BAUFEHLER, doppelte id in seite.html: '+', '.join(sorted(doppelt)))
g=gzip.compress(s,9,mtime=0)
open(o+'/seite.h','w').write('/* erzeugt von seite_packen.py, nicht von Hand ändern */\n'+feld('seite_gz',g)+feld('icon_png',png))
print('Seite',len(s),'->',len(g),'Bytes, Symbol',len(png))
