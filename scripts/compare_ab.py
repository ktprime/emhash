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
            k = (c, m.group(1))
            v = float(m.group(2))
            if k not in r or v < r[k]:
                r[k] = v
    return r

old = {}
new = {}
for r in (1, 2, 3):
    for k, v in load(f'/tmp/ab_old_{r}.txt').items():
        old[k] = min(old.get(k, 9e9), v)
    for k, v in load(f'/tmp/ab_new_{r}.txt').items():
        new[k] = min(new.get(k, 9e9), v)

print('%-10s%-16s%10s%10s%9s' % ('map', 'op', 'old_min', 'new_min', 'delta'))
n_up = n_dn = n_eq = 0
for k in sorted(new):
    b0, f0 = old.get(k, 0), new[k]
    d = (f0 - b0) / b0 * 100 if b0 else 0
    flag = ''
    if d > 3:
        flag = 'SLOWER'; n_up += 1
    elif d < -3:
        flag = 'faster'; n_dn += 1
    else:
        n_eq += 1
    if flag:
        print('%-10s%-16s%9.3fs%9.3fs%+8.1f%% %s' % (k[0], k[1], b0, f0, d, flag))
print('summary: faster=%d slower=%d equal=%d' % (n_dn, n_up, n_eq))
