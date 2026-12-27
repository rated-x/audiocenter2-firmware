"""Hängt den 2048-Byte-Block an, an dem radiod eine Firmware erkennt (siehe firmware.h). Aufruf: image_kennung.py IMAGE FASSUNG"""
import hashlib,sys
b=open(sys.argv[1],'rb').read()
assert b[:4]==b'hsqs' and not b[-2048:].startswith(b'RM50-FIRMWARE-1\n'),'kein squashfs oder schon gekennzeichnet'
b+=bytes(-len(b)%2048)
a=('RM50-FIRMWARE-1\nmd5=%s\nfassung=%s\n'%(hashlib.md5(b).hexdigest(),sys.argv[2])).encode()
open(sys.argv[1],'wb').write(b+a.ljust(2048,b'\0')); print('Kennung angehängt:',a.decode().split('\n')[1:3],len(b)+2048,'Bytes')
