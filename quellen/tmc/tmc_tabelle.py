"""Baut tmc.dat für radiod (tmc.h) aus den Tabellen der BASt (LCL 22.0, ECL 4.01, CC BY 4.0). Aufruf: python -I -X utf8 tmc_tabelle.py ZIEL"""
import csv,os,re,struct,sys,warnings
import openpyxl
warnings.simplefilter('ignore')
H=os.path.dirname(os.path.abspath(__file__))+'/bast/LCL22_deutsch/'
def dat(n):
    b=open(H+'LCL22.0.D_230515/%s.DAT'%n,'rb').read()
    try: t=b.decode('utf-8-sig')
    except UnicodeDecodeError: t=b.decode('latin1')
    r=list(csv.reader(t.splitlines(),delimiter=';')); return [dict(zip(r[0],z)) for z in r[1:]]
N={x['NID']:x['NAME'].strip() for x in dat('NAMES')}
P=dat('POINTS'); L={x['LCD']:x for x in dat('ROADS')+dat('SEGMENTS')}; A=dat('ADMINISTRATIVEAREA')+dat('OTHERAREAS'); O={x['LCD']:x for x in dat('POFFSETS')}
text=bytearray(b'\0'); wo={}
def T(s):
    s=re.sub(r'\s+',' ',s or '').strip()
    if not s: return 0
    if s not in wo: wo[s]=len(text); text.extend(s.encode()+b'\0')
    return wo[s]
nam=lambda x,*k:' – '.join(dict.fromkeys(N[x[i]] for i in k if x.get(i) and N.get(x[i])))
def strasse(x,tiefe=0):
    """A1, B75, L133, K12 … oder Straßenname. Stadtinterne Kürzel wie GHB313 sagen niemandem etwas."""
    if not x or tiefe>3: return ''
    n=(x.get('ROADNUMBER') or '').strip()
    if re.fullmatch(r'(A|B|L|K|S|St|E)\s?\d+\w?',n): return n
    return nam(x,'RNID') or strasse(L.get(x.get('SEG_LCD') or ''),tiefe+1) or strasse(L.get(x.get('ROA_LCD') or ''),tiefe+1) or nam(x,'N1ID','N2ID')
orte=bytearray(16*65536); zahl=[0]*4
def setz(x,art,s,n):
    c=int(x['LCD']); o=O.get(x['LCD']) or {}; zahl[art]+=1
    struct.pack_into('<IIHHB',orte,16*c,T(s),T(n),int(o.get('NEG_OFF_LCD') or 0),int(o.get('POS_OFF_LCD') or 0),art)
for x in P:
    r=L.get(x['ROA_LCD'] or '') or L.get(x['SEG_LCD'] or '')
    s=strasse(r) or nam(x,'RNID')
    if r and not re.match(r'(A|B|L|K|S|St|E)\s?\d',s) and nam(x,'RNID'): s=nam(x,'RNID')
    setz(x,1,s,nam(x,'N1ID') or nam(x,'RNID'))
for x in L.values(): setz(x,2,strasse(x),nam(x,'N1ID','N2ID'))
for x in A: setz(x,3,'',nam(x,'NID'))
w=openpyxl.load_workbook(H+'ECL_Event List_DE_4.01.xlsx',read_only=True)
# Aufhebungen: feste Liste, durchgesehen am 25.12.26 (Ausfälle, "zu erwarten", Tankstelle und Raststätte gehören NICHT dazu)
AUF={127,128,1589,141,333,334,396,395,2028,657,631,467,625,663,634,672,633,466,673,632,399,680,636,468,2029,854,800,801,1712,971,1771,2030,1070,1025,
 1127,1314,1214,1591,1493,1496,1585,1587,1588,2033,1648,1620,2034,2035,1711,1702,1769,1703,1770,1762,1763,1837,1857,1883,2038,1955,1911,1956,1957,2039,2040}
ev=bytearray(16*2048); ne=0
for r in w['Event List'].iter_rows(values_only=True):
    if not str(r[6]).isdigit(): continue
    c=int(r[6]); t0=r[3] or r[2]; n=0
    q=int(r[8]) if str(r[8]).isdigit() else 255
    rein=lambda s:re.sub(r'\s*\([^()]*\bQ\b[^()]*\)','',s) if s and s!=r[5] else s
    struct.pack_into('<IIIBBBB',ev,16*c,T(rein(t0)),T(r[4]),T(r[5]) if q<255 and '(Q)' in (r[5] or '') else 0,q,int(r[12] or 0),int(r[10] or 0),c in AUF); ne+=1
zu=bytearray(4*256); nz=0
for r in w['Supplementary Information List'].iter_rows(values_only=True):
    if str(r[3]).isdigit() and 0<int(r[3])<256: struct.pack_into('<I',zu,4*int(r[3]),T(r[2])); nz+=1
a=32; b=a+len(orte); c=b+len(ev); d=c+len(zu)
open(sys.argv[1],'wb').write(struct.pack('<8sIIIIII',b'RM50TMC1',a,b,c,d,d+len(text),0)+orte+ev+zu+text)
print('Punkte, Strecken, Gebiete',zahl[1:],'Ereignisse',ne,'Zusätze',nz,'Texte',len(text),'gesamt',d+len(text))
