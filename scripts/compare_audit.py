import re

def load(path):
    res = {}
    cur = None
    for line in open(path):
        m = re.match(r'==== (\S+)', line)
        if m:
            cur = m.group(1)
            continue
        m = re.match(r'\s*(a\d_\w+)\s+([\d.]+) s', line)
        if m and cur:
            res[(cur, m.group(1))] = float(m.group(2))
    return res

base_c = load('/tmp/audit_base_clang.txt')
fix_c = load('/tmp/audit_fixed_clang.txt')
fix_g = load('/tmp/audit_fixed_gcc.txt')
hdr = ('map', 'op', 'base_clang', 'fix_clang', 'speedup', 'fix_gcc', 'c/g')
print('%-10s%-16s%11s%11s%9s%10s%7s' % hdr)
for k in sorted(fix_c):
    if k in base_c and base_c[k] > 0:
        sp = base_c[k] / fix_c[k]
        g = fix_g.get(k, 0)
        cg = fix_c[k] / g if g else float('nan')
        print('%-10s%-16s%10.3fs%10.3fs%8.2fx%9.3fs%6.2fx' % (k[0], k[1], base_c[k], fix_c[k], sp, g, cg))
