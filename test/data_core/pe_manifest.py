"""Read the executable's actual RT_MANIFEST resource without Windows tooling."""
import struct,xml.etree.ElementTree as ET
from pathlib import Path
NS='{urn:schemas-microsoft-com:asm.v1}'
def executable_manifest(path):
 data=Path(path).read_bytes()
 def u16(at):return struct.unpack_from('<H',data,at)[0]
 def u32(at):return struct.unpack_from('<I',data,at)[0]
 assert data[:2]==b'MZ'
 pe=u32(60);assert data[pe:pe+4]==b'PE\0\0'
 optional=pe+24;magic=u16(optional);assert magic in (0x10b,0x20b)
 directories=optional+(112 if magic==0x20b else 96)
 resource,size=struct.unpack_from('<II',data,directories+16);assert resource and size>=16
 sections=optional+u16(pe+20)
 def offset(rva,length):
  for i in range(u16(pe+6)):
   at=sections+i*40;_,base,raw_size,raw=struct.unpack_from('<IIII',data,at+8)
   if base<=rva and rva-base+length<=raw_size:
    result=raw+rva-base;assert result+length<=len(data);return result
  raise ValueError('resource RVA is not backed by file bytes')
 root=offset(resource,size)
 def entries(relative):
  assert 0<=relative and relative+16<=size
  count=u16(root+relative+12)+u16(root+relative+14);assert relative+16+8*count<=size
  return [struct.unpack_from('<II',data,root+relative+16+i*8) for i in range(count)]
 def directory(relative,key):
  found=[target for name,target in entries(relative) if name==key]
  assert len(found)==1 and found[0]&0x80000000
  return found[0]&0x7fffffff
 language=entries(directory(directory(0,24),1));assert len(language)==1
 _,leaf=language[0];assert not leaf&0x80000000 and leaf+16<=size
 rva,length=struct.unpack_from('<II',data,root+leaf);assert 0<length<=1024*1024
 at=offset(rva,length);return ET.fromstring(data[at:at+length])
def required_framework(path):
 manifest=executable_manifest(path)
 identities=manifest.findall(NS+'dependency/'+NS+'dependentAssembly/'+NS+'assemblyIdentity')
 versions=[e.attrib['version'] for e in identities if e.attrib.get('name')=='framework']
 assert len(versions)==1
 return versions[0]
def verify_framework(host,manifest):
 identity=ET.parse(manifest).getroot().find(NS+'assemblyIdentity')
 assert identity is not None and identity.attrib.get('name')=='framework'
 wanted=required_framework(host);actual=identity.attrib.get('version')
 if wanted!=actual:raise ValueError(f'host requires framework {wanted}, staged assembly declares {actual}')
 return actual
