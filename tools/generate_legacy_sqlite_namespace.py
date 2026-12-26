"""Keep the legacy client's SQLite C ABI private when core is linked too.
Generated from SQLITE_API declarations, so both the amalgamation and every
legacy consumer use the same names. No binary rewriting or duplicate-symbol
suppression; core's pinned static library remains byte-for-byte unchanged.
"""
import hashlib,re
from pathlib import Path


def generate(header, output):
    header, output = Path(header), Path(output)
    amalgamation=header.with_suffix('.c')
    source=header.read_text()+'\n'+amalgamation.read_text()
    plain=re.sub(r'/\*.*?\*/','',source,flags=re.S)
    symbols=set()
    for declaration in re.findall(r'^\s*SQLITE_API\b[^;]*;',plain,re.M):
        functions=re.findall(r'\b(sqlite3_\w+)\s*\(',declaration)
        if functions:
            symbols.add(functions[0])
        else:
            variables=re.findall(r'\b(sqlite3_\w+)\b',declaration)
            if variables:symbols.add(variables[-1])
    required={'sqlite3_open_v2','sqlite3_close','sqlite3_prepare_v2','sqlite3_version','sqlite3_temp_directory'}
    if not required<=symbols or len(symbols)<200:
        raise ValueError('incomplete SQLite public API namespace')
    text='// Generated from legacy sqlite3.h + sqlite3.c SHA-256 '+hashlib.sha256(header.read_bytes()+amalgamation.read_bytes()).hexdigest()+'\n'
    text+='#ifndef PHI_LEGACY_SQLITE_NAMESPACE_H_\n#define PHI_LEGACY_SQLITE_NAMESPACE_H_\n'
    text+=''.join(f'#define {s} phi_legacy_{s}\n' for s in sorted(symbols))
    text+='#endif\n'
    output.parent.mkdir(parents=True,exist_ok=True)
    if not output.exists() or output.read_text()!=text:output.write_text(text)
    return symbols
