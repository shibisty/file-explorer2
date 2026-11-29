# Генератор webview2_min.h из привязок crate webview2-com-sys (windows-rs):
# точный порядок методов в таблицах виртуальных функций, IID, перечисления, структуры.
import re, sys
src = open(sys.argv[1], encoding='utf-8').read()
out = sys.argv[2]

def rtype(t):
    t = t.strip()
    if t.startswith('*mut '):  return rtype(t[5:]) + '*'
    if t.startswith('*const '): return 'const ' + rtype(t[7:]) + '*'
    m = {'core::ffi::c_void':'void','i8':'int8_t','u8':'uint8_t','i16':'int16_t','u16':'uint16_t','i32':'int32_t','u32':'uint32_t',
         'i64':'int64_t','u64':'uint64_t','f32':'float','f64':'double','usize':'size_t','isize':'ptrdiff_t',
         'windows_core::PCWSTR':'LPCWSTR','windows_core::PWSTR':'LPWSTR','windows_core::BOOL':'BOOL','windows_core::HRESULT':'HRESULT',
         'windows_core::GUID':'GUID'}
    if t in m: return m[t]
    if t.startswith('core::mem::ManuallyDrop<'):
        return rtype(t[len('core::mem::ManuallyDrop<'):-1])
    if t.startswith('core::option::Option<'):
        return 'void*'
    last = t.split('::')[-1]
    if last in ('IStream','IDataObject','IUnknown'): return last + '*' if False else last
    return last

# IID
iids = {}
for m in re.finditer(r'define_interface!\(\s*(\w+),\s*\w+,\s*0x([0-9a-f_]+)\s*\)', src):
    iids[m.group(1)] = m.group(2).replace('_','')

# таблицы
vtbls = {}
order = []
for m in re.finditer(r'pub struct (\w+)_Vtbl \{(.*?)\n\}', src, re.S):
    name, body = m.group(1), m.group(2)
    base = re.search(r'pub base__:\s*([\w:]+)_Vtbl', body).group(1).split('::')[-1]
    methods = []
    for f in re.finditer(r'pub (\w+):\s*unsafe extern "system" fn\((.*?)\)\s*->\s*windows_core::HRESULT', body, re.S):
        params = [p.strip() for p in re.split(r',(?![^<]*>)', f.group(2)) if p.strip()]
        methods.append((f.group(1), params[1:]))  # первый — this
    vtbls[name] = (base, methods)
    order.append(name)

# перечисления (newtype i32) и константы
enums = re.findall(r'pub struct (\w+)\(pub (i32|u32|i64)\);', src)
consts = re.findall(r'pub const (\w+):\s*(\w+)\s*=\s*\w+\((-?\d+)(i32|u32|i64)\);', src)

# структуры repr(C)
structs = []
for m in re.finditer(r'#\[repr\(C\)\][^\n]*\n(?:#\[[^\n]*\n)*pub struct (\w+) \{(.*?)\n\}', src, re.S):
    name, body = m.group(1), m.group(2)
    if name.endswith('_Vtbl'): continue
    fields = re.findall(r'pub (\w+):\s*([^,]+),', body)
    structs.append((name, fields))

lines = ['// Сгенерировано tools/gen_webview2.py из crate webview2-com-sys (WebView2 SDK).',
         '// Только то, что нужно для вызова COM-интерфейсов WebView2 из C++ (MinGW и MSVC).',
         '#pragma once', '#include <windows.h>', '#include <objidl.h>', '#include <oaidl.h>', '#include <cstdint>', '',
         'namespace wv2 {', '']
for n, t in enums:
    lines.append(f'typedef {rtype(t)} {n};')
lines.append('')
for n, t, v, _ in consts:
    lines.append(f'constexpr {t} {n} = {v};')
lines.append('')
for n, fields in structs:
    lines.append(f'struct {n} {{')
    for fn, ft in fields:
        lines.append(f'    {rtype(ft)} {fn};')
    lines.append('};')
lines.append('')
# предварительные объявления
for n in order:
    lines.append(f'struct {n};')
lines.append('')
emitted = set()
def emit(n):
    if n in emitted or n not in vtbls: return
    base, methods = vtbls[n]
    if base != 'IUnknown': emit(base)
    emitted.add(n)
    lines.append(f'struct {n} : public {base} {{')
    for mn, params in methods:
        ps = ', '.join(f'{rtype(p)} a{i}' for i, p in enumerate(params))
        lines.append(f'    virtual HRESULT STDMETHODCALLTYPE {mn}({ps}) = 0;')
    lines.append('};')
    g = iids.get(n)
    if g:
        lines.append(f'static const IID IID_{n} = {{0x{g[0:8]}, 0x{g[8:12]}, 0x{g[12:16]}, {{' +
                     ', '.join('0x' + g[16+2*i:18+2*i] for i in range(8)) + '}};')
    lines.append('')
for n in order:
    emit(n)
lines.append('} // namespace wv2')
open(out, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
print('interfaces', len(emitted), 'enums', len(enums), 'consts', len(consts), 'structs', len(structs))
