"""Run from the repository root with Python, pefile 2024.8.26 and unicorn 2.1.4.
Emulates WinMain from the bundled x64 EXE with simulated Win32 API responses.
"""
import pefile,struct
from unicorn import *
from unicorn.x86_const import *
pe=pefile.PE('SquareSwitch.exe')
base=pe.OPTIONAL_HEADER.ImageBase
assert pe.OPTIONAL_HEADER.Subsystem==2 and pe.FILE_HEADER.Machine==0x8664
resources={r.id:r for r in pe.DIRECTORY_ENTRY_RESOURCE.entries}
assert {3,14,16,24}<=set(resources)
assert b'Microsoft.Windows.Common-Controls' in pe.get_memory_mapped_image()
print('Windows GUI x64; manifest, icons and version OK')
pack=lambda x:struct.pack('<I',x&0xffffffff)
def line(s):return (s+'\0').encode('utf-16le')
def execute(width=1920,mode='normal',approve=True,hz=400,profile=None,second='right',shift=False,persist=False,stored=None):
    u=Uc(UC_ARCH_X86,UC_MODE_64)
    u.mem_map(base,0x100000)
    u.mem_write(base,pe.get_memory_mapped_image())
    u.mem_map(0x700000,0x100000)
    u.mem_map(0x900000,0x10000)
    u.reg_write(UC_X86_REG_RSP,0x7ffef8)
    w=u.mem_write
    def read(a,n=4):return int.from_bytes(u.mem_read(a,n),'little')
    def ws(a):
        n=0
        while n<2048 and read(a+n,2):n+=2
        return bytes(u.mem_read(a,n)).decode('utf-16le')
    imports={}
    for lib in pe.DIRECTORY_ENTRY_IMPORT:
        for item in lib.imports:
            addr=0x900000+16*len(imports)
            imports[addr]=item.name.decode()
            w(addr,b'\xc3')
            w(item.address,struct.pack('<Q',addr))
            if item.name==b'CreateMutexW': mutex=item.address
    entry=next(base+x.struct.BeginAddress for x in pe.DIRECTORY_ENTRY_EXCEPTION if any(base+i+6+struct.unpack('<i',pe.get_data(i+2,4))[0]==mutex for i in range(x.struct.BeginAddress,x.struct.EndAddress) if pe.get_data(i,2)==b'\xff\x15'))
    result={'stored':stored or width,'saves':0,'width':width,'hz':hz,'dialogs':0,'msg':0,'profile':profile,'set':[],'second':75}
    def handler(u,addr,size,user):
        f=imports[addr]
        a,b,c,d,sp=[u.reg_read(r) for r in [UC_X86_REG_RCX,UC_X86_REG_RDX,UC_X86_REG_R8,UC_X86_REG_R9,UC_X86_REG_RSP]]
        e,g,h=[read(sp+n,8) for n in [40,48,56]]
        ret=0
        if f=='CreateMutexW':ret=1
        elif f=='GetLastError':ret=183 if mode=='busy' else 0
        elif f=='GetAsyncKeyState':ret=0x8000 if shift else 0
        elif f=='GetModuleHandleW':ret=base
        elif f=='Sleep':pass
        elif f=='ExitProcess':
            result['rc']=a;u.emu_stop()
        elif f=='QueryDisplayConfig':
            assert a in (2,4) and bool(g)==(a==4)
            if a==4:w(g,pack(4))
            current=result['stored'] if a==4 else result['width']
            n=1 if second=='none' else 2
            w(b,pack(n));w(d,pack(2*n))
            for i in range(n):
                primary=(i==n-1)
                x=0 if primary or second=='clone' else (-1920 if second=='left' else current)
                rate=result['hz'] if primary else result['second']
                widthNow=current if primary else 1920
                w(c+72*i,struct.pack('<18I',123,0,i,2*i,1,123,0,i+2,2*i+1,10,1,1,rate,1,1,1,1,1))
                w(e+128*i,struct.pack('<7Iii',1,i,123,0,widthNow,1080,4,x,0))
                w(e+128*i+64,struct.pack('<4I',2,i+2,123,0))
                w(e+128*i+64+40,struct.pack('<II',1920,1080))
        elif f=='DisplayConfigGetDeviceInfo':
            if read(a)==1:
                assert read(a+16)==(0 if second=='none' else 1)
                w(a+20,line('DISPLAY1'))
            else:w(a+164,line('TEST-mock-monitor'))
        elif f=='EnumDisplaySettingsExW':
            assert ws(a)=='DISPLAY1'
            w(c+168,struct.pack('<5I',32,width,1080,0,hz));ret=1
        elif f=='ChangeDisplaySettingsExW':
            assert ws(a)=='DISPLAY1' and read(b+184)==hz
            assert d in [0,2]
            if mode in ('fail','scale','stretch'):ret=-2
            elif d==0:
                new=read(b+172)
                result['set'].append(('gdi',new))
                result['width']=new
                if mode=='drift':result['hz']=60
                if mode=='secondDrift':result['second']=60
        elif f=='SetDisplayConfig':
            flags=e&0xffffffff
            assert flags in (0x60,0xa0,0x2a0)
            idx=a-1
            new=read(d+idx*128+16)
            scale=read(b+idx*72+44)
            if second=='right':assert read(d+28)==new
            if second=='left':assert read(d+28)==2**32-1920
            if (mode in ('drift','secondDrift','fail') and new!=width) or (mode=='stretch' and scale==128):ret=1610
            elif flags==0x2a0:
                assert approve and (profile or result['dialogs'])
                result['saves']+=1
                if mode=='reject':ret=5
                else:
                    if mode!='ignored':result['stored']=new
                    result['width']=new
                    if mode=='saveDrift' and new!=width:result['hz']=60
            elif flags==0xa0:
                result['set'].append(('ccd',new)); result['width']=new;result['hz']=hz;result['second']=75
        elif f=='lstrcpynW':w(a,line(ws(b)));ret=a
        elif f=='RegGetValueW':
            assert ws(c)=='ConfirmedV2'
            if profile:w(g,profile);w(h,pack(len(profile)))
            else:ret=2
        elif f=='RegSetKeyValueW':result['profile']=bytes(u.mem_read(e,g&0xffffffff))
        elif f=='TaskDialogIndirect':
            result['dialogs']+=1
            assert '1080 × 1080' in ws(read(a+44,8)) and (read(a+20)&0x800)
            result['callback']=read(a+140,8)
            assert 'CS2' in ws(read(a+92,8))
            assert d
            w(d,pack(int(persist)))
            w(b,pack(1 if approve else 2))
        elif f=='wsprintfW':w(a,line(ws(b)))
        elif f=='MessageBoxW':result['msg']+=1;ret=1
        elif f=='SendMessageW':result['click']=(b,c)
        else:raise Exception(f)
        u.reg_write(UC_X86_REG_RAX,ret&0xffffffffffffffff)
    u.hook_add(UC_HOOK_CODE,handler,begin=0x900000,end=0x90ffff)
    u.emu_start(entry,0,count=1000000)
    assert 'rc' in result
    if result['dialogs']:
        u.reg_write(UC_X86_REG_RSP,0x7ffef8)
        w(0x7ffef8,struct.pack('<Q',0x7ffff0))
        u.reg_write(UC_X86_REG_RDX,4);u.reg_write(UC_X86_REG_R8,15000)
        u.emu_start(result['callback'],0x7ffff0,count=5000)
        assert result['click']==(1126,2)
    return result

def test(name,expected,**kwargs):
    r=execute(**kwargs)
    assert all(r[k]==v for k,v in expected.items()),(name,r)
    print('PASS',name,r['set'])
    return r
s=test('HD to square and timer',dict(width=1080,dialogs=1,rc=0))
assert s['profile']
test('one click after confirmation',dict(width=1080,dialogs=0),profile=s['profile'])
test('back to HD',dict(width=1920,dialogs=0),width=1080)
test('reconfirm if Hz changed',dict(width=1080,hz=420,dialogs=1),hz=420,profile=s['profile'])
test('manual reconfirmation',dict(width=1080,dialogs=1),profile=s['profile'],shift=True)
test('cancel or timeout',dict(width=1920,dialogs=1,profile=None),approve=False)
test('fallback on right',dict(width=1080,dialogs=1),mode='scale')
test('fallback on left',dict(width=1080,dialogs=1),mode='scale',second='left')
test('fallback full stretch',dict(width=1080,dialogs=1),mode='stretch')
test('no mode',dict(width=1920,msg=1,set=[]),mode='fail')
test('decline lower refresh',dict(width=1920,hz=400,msg=1),mode='drift')
test('protect second monitor',dict(width=1920,second=75,msg=1),mode='secondDrift')
test('unsupported current resolution',dict(width=1280,msg=1,set=[]),width=1280)
test('one monitor',dict(width=1080,dialogs=1),second='none')
test('cloned',dict(width=1920,msg=1,set=[]),second='clone')
test('duplicate process',dict(width=1920,msg=0,set=[]),mode='busy')

p=test('CS2 420 Hz save',dict(width=1080,stored=1080,saves=1,rc=0,hz=420,second=75),persist=True,hz=420)['profile']
test('CS2 restore after game exits',dict(width=1920,stored=1920,saves=1,dialogs=0,rc=0,hz=420),profile=p,width=1080,hz=420)
test('CS2 repeat toggle',dict(stored=1080,saves=1,dialogs=0),profile=p,hz=420)
test('no save until confirmed',dict(width=1920,stored=1920,saves=0),persist=True,approve=False)
test('opt out after shift',dict(width=1080,stored=1920,saves=0,dialogs=1),shift=True,profile=p,hz=420)
test('temporary as default',dict(width=1080,stored=1920,saves=0))
test('driver rejects database write',dict(width=1080,stored=1920,msg=1,rc=1),persist=True,mode='reject')
test('driver ignores database write',dict(width=1920,stored=1920,rc=1,msg=1),persist=True,mode='ignored')
test('save changed Hz, rollback',dict(hz=420,stored=1920,width=1920,rc=1,msg=1,saves=2),hz=420,persist=True,mode='saveDrift')
test('already stored',dict(saves=0,width=1080,stored=1080),stored=1080,persist=True)
test('GPU fallback 420 Hz',dict(width=1080,stored=1080,hz=420,second=75),mode='scale',hz=420,persist=True)
