import re

def load(path):
    res, cur = {}, None
    for line in open(path):
        m = re.match(r'(\S+):$', line)
        if m:
            cur = m.group(1)
            continue
        m = re.match(r'\s*(a\d_\w+)\s+([\d.]+) s', line)
        if m and cur:
            res[(cur, m.group(1))] = float(m.group(2))
    return res

bc = load('/tmp/audit_base_new_clang.txt')
fc = load('/tmp/audit_fixed_clang.txt')
bg = load('/tmp/audit_base_new_gcc.txt')
fg = load('/tmp/audit_fixed_gcc.txt')
print('%-10s%-16s%11s%11s%10s%10s%10s' % ('map', 'op', 'base_clang', 'fix_clang', 'd_clang', 'd_gcc', 'base_c/g'))
for k in sorted(fc):
    b, f, g0, g1 = bc.get(k, 0), fc[k], bg.get(k, 0), fg.get(k, 0)
    d = (b - f) / b * 100 if b else 0
    dg = (g0 - g1) / g0 * 100 if g0 else 0
    rc = g0 / b if b and g0 else 0
    print('%-10s%-16s%10.3fs%10.3fs%+9.1f%%%+9.1f%%%9.2fx' % (k[0], k[1], b, f, d, dg, rc))
