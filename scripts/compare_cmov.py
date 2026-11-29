import re

def load(p):
    r, c = {}, None
    for l in open(p):
        m = re.match(r'(\S+):', l)
        if m:
            c = m.group(1)
            continue
        m = re.match(r'\s*(a\d_\w+)\s+([\d.]+)', l)
        if m and c:
            r[(c, m.group(1))] = float(m.group(2))
    return r

b = load('/tmp/audit_fixed_clang.txt')
f = load('/tmp/audit_cmov_clang.txt')
bg = load('/tmp/audit_fixed_gcc.txt')
fg = load('/tmp/audit_cmov_gcc.txt')
print('%-10s%-16s%10s%10s%9s%10s' % ('map', 'op', 'before', 'after', 'd_clang', 'd_gcc'))
for k in sorted(f):
    b0, f0 = b.get(k, 0), f[k]
    g0, g1 = bg.get(k, 0), fg.get(k, 0)
    dc = (f0 - b0) / b0 * 100 if b0 else 0
    dg = (g1 - g0) / g0 * 100 if g0 else 0
    if abs(dc) > 1 or abs(dg) > 1:
        print('%-10s%-16s%9.3fs%9.3fs%+8.1f%%%+9.1f%%' % (k[0], k[1], b0, f0, dc, dg))
